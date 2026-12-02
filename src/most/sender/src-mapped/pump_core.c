#include "pump_core.h"

#define PACE_SLICE_MS 50u
#define PACE_GIVEUP 2000u
#define PAUSE_MS 8000u
#define PACE_JITTER_MS 5u

struct frame_pace {
    unsigned long scan, first_off, off, next_off;
    unsigned long long first_pts, pts, next_pts;
    unsigned pid;
};

/* Inspect packet-local video PTS without modifying transport bytes.
 * A zero result means this packet is not a usable video PES start. */
static int packet_pts(const unsigned char *t, unsigned wanted_pid,
                      unsigned *video_pid, unsigned long long *pts) {
    if (t[0] != 0x47 || (t[1] & 0xc0u) != 0x40u || (t[3] & 0xd0u) != 0x10u)
        return 0;
    unsigned pid = ((t[1] & 31u) << 8) | t[2];
    if (wanted_pid != 0xffffu && wanted_pid != pid) return 0;
    unsigned payload = (t[3] & 32u) ? 5u + t[4] : 4u;
    if (payload > 188u - 14u) return 0;
    const unsigned char *h = t + payload;
    unsigned flags = h[7] >> 6;
    if (h[0] || h[1] || h[2] != 1u || (h[3] & 0xf0u) != 0xe0u ||
        (h[6] & 0xc0u) != 0x80u || (flags != 2u && flags != 3u) ||
        h[8] < 5u || h[8] > 188u - payload - 9u)
        return 0;
    const unsigned char *q = h + 9;
    if ((q[0] >> 4) != flags || !(q[0] & q[2] & q[4] & 1u)) return -1;
    *pts = ((unsigned long long)(q[0] & 14u) << 29) |
           ((unsigned long long)q[1] << 22) |
           ((unsigned long long)(q[2] & 254u) << 14) |
           ((unsigned long long)q[3] << 7) | (q[4] >> 1);
    *video_pid = pid;
    return 1;
}

/* The staged clip has one video PES start per frame and a timestamp-free
 * terminal PES. Keep the accepted driver block boundaries. */
static int next_frame(struct frame_pace *p, const unsigned char *data,
                      unsigned long sz, unsigned block) {
    p->next_off = 0;
    for (; p->scan < sz; p->scan += 188u) {
        unsigned pid;
        int found = packet_pts(data + p->scan, p->pid, &pid, &p->next_pts);
        if (found < 0) return 0;
        if (!found) continue;
        p->next_off = p->scan - p->scan % block;
        p->scan += 188u;
        if (p->pid != 0xffffu && (p->next_off <= p->off || p->next_pts <= p->pts))
            return 0;
        p->pid = pid;
        return 1;
    }
    return 1;
}

static int start_frames(struct frame_pace *p, const unsigned char *data,
                        unsigned long sz, unsigned block) {
    p->scan = 0;
    p->pid = 0xffffu;
    if (!next_frame(p, data, sz, block) || p->pid == 0xffffu) return 0;
    p->first_pts = p->pts = p->next_pts;
    p->first_off = p->off = p->next_off;
    return next_frame(p, data, sz, block) && p->next_off != 0;
}

static unsigned long long bytes_ms(unsigned long off, const pump_cfg_t *cfg) {
    return (unsigned long long)off * 1000ull / cfg->bytes_per_sec;
}

static int frame_due(struct frame_pace *p, const unsigned char *data,
                     unsigned long sz, unsigned long off, const pump_cfg_t *cfg,
                     unsigned long long *due) {
    if (off < p->first_off) {
        *due = bytes_ms(off, cfg);
        return 1;
    }
    if (p->next_off && off >= p->next_off) {
        p->off = p->next_off;
        p->pts = p->next_pts;
        if (!next_frame(p, data, sz, cfg->max_block)) return 0;
    }
    const unsigned long long anchor = bytes_ms(p->first_off, cfg);
    if (p->next_off) {
        /* Interpolate intermediate blocks at equal fractions of the PTS
         * step; for the pinned clip this is 20/20 or 13/13/14 ms. */
        const unsigned steps = (p->next_off - p->off) / cfg->max_block;
        const unsigned step = (off - p->off) / cfg->max_block;
        *due = anchor + ((p->pts - p->first_pts) * steps +
                         (p->next_pts - p->pts) * step) / (90ull * steps);
    } else {
        *due = anchor + (p->pts - p->first_pts) / 90ull + bytes_ms(off - p->off, cfg);
    }
    return 1;
}

/* armed: 0=terminal, 1=GO, 2=session-valid pause. The adapter may return
 * pause only after validating the exact session nonce and restart-safe meta.
 * A resume starts the clip at byte zero with a new pacing epoch. Global wall
 * time and accepted-byte counters remain monotonic across that epoch. */
static void run(const unsigned char *data, unsigned long sz,
                const pump_io_t *io, const pump_cfg_t *cfg,
                pump_result_t *res,pump_restart_fn restart,void *context,int frames) {
    res->sent = res->busy = res->blocks = res->elapsed_ms = 0;
    res->reason = PUMP_DONE_FULL;
    if (!data || !sz || sz % 188u || !io || !io->tx || !io->now_ms ||
        !io->msleep || !cfg || !cfg->bytes_per_sec || !cfg->deadline_ms ||
        cfg->max_block < 188u || cfg->max_block > 6392u || cfg->max_block % 188u) {
        res->reason = PUMP_DONE_TXERR; return;
    }
    const unsigned start = io->now_ms(io->ctx);
    unsigned epoch = start, last_prog = start, last_clock = start;
    unsigned pause_at = 0, paused = 0, resumes = 0, pause_iters = 0;
    unsigned busy_streak = 0, waits = 0;
    unsigned long off = 0;
    unsigned long long due = 0, shift = 0;
    struct frame_pace pace;
    if (frames && !start_frames(&pace, data, sz, cfg->max_block)) {
        res->reason = PUMP_DONE_TXERR; return;
    }
    for (;;) {
        unsigned now = io->now_ms(io->ctx);
        if (now < last_clock || now - start >= cfg->deadline_ms) {
            res->reason = PUMP_DONE_DEADLINE; break;
        }
        last_clock = now;
        int control = io->armed ? io->armed(io->ctx) : 1;
        if (control != 1 && control != 2) { res->reason = PUMP_DONE_DISARM; break; }
        if (control == 2) {
            if (!paused) {
                if (resumes) { res->reason = PUMP_DONE_DISARM; break; }
                paused = 1; pause_at = now; pause_iters = 0;
            }
            if (now - pause_at >= PAUSE_MS || ++pause_iters > PAUSE_MS / PACE_SLICE_MS + 1u) {
                res->reason = PUMP_DONE_DISARM; break;
            }
            io->msleep(PACE_SLICE_MS, io->ctx);
            continue;
        }
        if (paused) {
            if (now - pause_at >= PAUSE_MS) { res->reason = PUMP_DONE_DISARM; break; }
            if(restart && !restart(now-start,(unsigned)off,context)){res->reason=PUMP_DONE_TXERR;break;}
            paused = 0; resumes++; off = 0; epoch = now; busy_streak = waits = 0;
            due = shift = 0;
            if (frames && !start_frames(&pace, data, sz, cfg->max_block)) {
                res->reason = PUMP_DONE_TXERR; break;
            }
            continue; /* callback work cannot bypass clock/control/deadline recheck */
        }
        if (!frames) due = bytes_ms(off, cfg);
        if ((unsigned long long)(now - epoch) < due + shift) {
            if (waits < PACE_GIVEUP) {
                unsigned long long lead = due + shift - (now - epoch);
                io->msleep(lead < PACE_SLICE_MS ? (unsigned)lead : PACE_SLICE_MS, io->ctx);
                waits++;
                continue;
            }
            if (frames) { res->reason = PUMP_DONE_DEADLINE; break; }
        }
        waits = 0;
        if(off>=sz)break;
        unsigned n = (unsigned)(sz - off);
        if (n > cfg->max_block) n = cfg->max_block;
        /* No new submission after an observed pause. Recheck at the final
         * boundary too; an in-flight driver call cannot be recalled. */
        if (io->armed) {
            control = io->armed(io->ctx);
            if (control == 2) continue;
            if (control != 1) { res->reason = PUMP_DONE_DISARM; break; }
        }
        if (frames) {
            /* Sample after the final permission check, immediately before
             * submission. Rebase after a late wakeup/control read, rather
             * than emitting the accumulated overdue blocks at once. Small
             * timer jitter may recover, by at most PACE_JITTER_MS per block. */
            unsigned before = io->now_ms(io->ctx);
            if (before < now || before - start >= cfg->deadline_ms) {
                res->reason = PUMP_DONE_DEADLINE; break;
            }
            now = last_clock = before;
            unsigned long long since_epoch = now - epoch;
            if (since_epoch > due + shift + PACE_JITTER_MS)
                shift = since_epoch - due;
        }
        int rc = io->tx(data + off, (unsigned short)n, io->ctx);
        if (rc == 1) {
            unsigned after = frames ? io->now_ms(io->ctx) : now;
            off += n; res->sent += n; res->blocks++; busy_streak = 0;
            if (frames) {
                unsigned long long previous = due;
                if (after < now) { res->reason = PUMP_DONE_DEADLINE; break; }
                last_clock = after;
                if (!frame_due(&pace, data, sz, off, cfg, &due)) {
                    res->reason = PUMP_DONE_TXERR; break;
                }
                /* A driver stall can itself consume the next slot. Begin
                 * the next spacing at return, not in the stalled call. */
                if (after - now > PACE_JITTER_MS &&
                    (unsigned long long)(after - now) + PACE_JITTER_MS >= due - previous)
                    shift = after - epoch - previous;
            }
        }
        else if (rc == 0) {
            res->busy++; io->msleep(cfg->busy_sleep_ms, io->ctx);
            if (++busy_streak >= cfg->busy_max) { res->reason = PUMP_DONE_BUSY; break; }
        } else { res->reason = PUMP_DONE_TXERR; break; }
        if (now - last_prog >= 1000u) {
            last_prog = now;
            if (io->progress) io->progress(res->sent, res->busy, res->blocks, io->ctx);
        }
    }
    res->elapsed_ms = io->now_ms(io->ctx) - start;
    if (io->progress) io->progress(res->sent, res->busy, res->blocks, io->ctx);
}

void pump_run_frames_controlled(const unsigned char *data,unsigned long sz,
                                const pump_io_t *io,const pump_cfg_t *cfg,
                                pump_result_t *res,pump_restart_fn restart,void *context) {
    run(data,sz,io,cfg,res,restart,context,1);
}

void pump_run_controlled(const unsigned char *data,unsigned long sz,
                         const pump_io_t *io,const pump_cfg_t *cfg,
                         pump_result_t *res,pump_restart_fn restart,void *context) {
    run(data,sz,io,cfg,res,restart,context,0);
}

void pump_run(const unsigned char *data,unsigned long sz,const pump_io_t *io,
              const pump_cfg_t *cfg,pump_result_t *res){
    pump_run_controlled(data,sz,io,cfg,res,0,0);
}

#define LIVE_POLL_MS 10u
#define LIVE_MONITOR_MS 20u
#define LIVE_STALL_MS 2000u
#define LIVE_CLOCK_ITERATIONS 250u
#define LIVE_PTS_MASK ((1ull << 33) - 1ull)

struct live_slot {
    unsigned has_pts;
    unsigned long long pts;
};

struct live_queue {
    struct live_slot slots[PUMP_LIVE_BLOCKS];
    unsigned head, count, partial, ended;
    unsigned pid;
    unsigned anchor_block;
    unsigned long long last_input_pts, anchor_pts, anchor_due;
};

static unsigned long long live_delta(unsigned long long next, unsigned long long prev) {
    return (next - prev) & LIVE_PTS_MASK;
}

static int live_parse(struct live_queue *q, struct live_slot *slot,
                      const unsigned char *block) {
    slot->has_pts = 0;
    for (unsigned i = 0; i < PUMP_LIVE_BLOCK_BYTES; i += 188u) {
        unsigned pid;
        unsigned long long pts;
        if (block[i] != 0x47) return 0;
        int found = packet_pts(block + i, q->pid, &pid, &pts);
        if (found < 0) return 0;
        if (found) {
            unsigned long long gap = live_delta(pts, q->last_input_pts);
            /* One video PES start per block, increasing modulo the PTS clock.
             * More than one second between anchors is outside this profile. */
            if (slot->has_pts || (q->pid != 0xffffu && (!gap || gap > 90000ull))) return 0;
            q->pid = pid;
            q->last_input_pts = slot->pts = pts;
            slot->has_pts = 1;
        }
    }
    return 1;
}

/* Return 1 with a schedule, 0 if one more anchor is needed, or -1 if
 * the producer cannot supply a complete initial timeline. */
static int live_due(const struct live_queue *q, unsigned block,
                    unsigned bps, unsigned long long *due) {
    if (!q->count) return 0;
    const unsigned long long byte_tick = PUMP_LIVE_BLOCK_BYTES * 90000ull;
    if (q->anchor_block == ~0u) {
        if (q->pid == 0xffffu) return q->ended ? -1 : 0;
        *due = byte_tick * block / bps;
        return 1;
    }
    unsigned distance = block - q->anchor_block;
    for (unsigned i = 0; i < q->count; i++) {
        const struct live_slot *next = &q->slots[(q->head + i) % PUMP_LIVE_BLOCKS];
        if (!next->has_pts) continue;
        *due = q->anchor_due + live_delta(next->pts, q->anchor_pts) * distance /
                              (distance + i);
        return 1;
    }
    if (!q->ended) return 0;
    *due = q->anchor_due + byte_tick * distance / bps;
    return 1;
}

static unsigned live_reason(int rc) {
    return rc == PUMP_SOURCE_CHANGE ? PUMP_DONE_SOURCE_CHANGE : PUMP_DONE_SOURCE_ERROR;
}

void pump_run_live(const pump_source_t *source, const pump_io_t *io,
                   const pump_cfg_t *cfg, unsigned char *workspace,
                   pump_result_t *res) {
    *res = (pump_result_t){.reason = PUMP_DONE_TXERR};
    if (!source || !source->read || !source->current || !workspace ||
        !io || !io->tx || !io->now_ms || !io->msleep || !io->armed ||
        !cfg || cfg->max_block != PUMP_LIVE_BLOCK_BYTES || !cfg->bytes_per_sec ||
        !cfg->deadline_ms || !cfg->busy_sleep_ms || !cfg->busy_max)
        return;

    struct live_queue q = {.pid = 0xffffu, .anchor_block = ~0u};
    unsigned start = io->now_ms(io->ctx);
    unsigned last_clock = start, last_data = start, last_tx = start, last_due = 0;
    unsigned last_progress = start, busy_streak = 0, frozen_checks = 0;
    unsigned last_check = start;
    int checked = 0;
    for (;;) {
        unsigned now = io->now_ms(io->ctx);
        if (now < last_clock || now - start >= cfg->deadline_ms ||
            (now == last_clock && ++frozen_checks > LIVE_CLOCK_ITERATIONS)) {
            res->reason = PUMP_DONE_DEADLINE; break;
        }
        if (now != last_clock) frozen_checks = 0;
        last_clock = now;
        int finished = q.ended && !q.count;
        unsigned long long due = 0;
        int ready = live_due(&q, res->blocks, cfg->bytes_per_sec, &due);
        int invalid = ready < 0 || (!ready && q.count == PUMP_LIVE_BLOCKS);
        unsigned due_ms = ready > 0 ? (unsigned)(due / 90ull) : 0;
        unsigned delay = ready > 0 ? due_ms - last_due : 0;
        if (ready <= 0 || now - last_tx < delay) {
            /* Validate initially, when polling a starved source and at most
             * one monitor interval apart while parsing or pacing. Cached
             * decisions here never authorize a submission. */
            int poll = !checked || now - last_check >= LIVE_MONITOR_MS || finished || invalid;
            if (poll) {
                int source_state = source->current(source->ctx);
                if (io->armed(io->ctx) != 1) { res->reason = PUMP_DONE_DISARM; break; }
                if (source_state != 1) { res->reason = live_reason(source_state); break; }
                /* Time spent inside a fresh check is not idle time. Measure
                 * the monitor interval from its completion, as for TX. */
                last_check = io->now_ms(io->ctx);
                if (last_check < now || last_check - start >= cfg->deadline_ms) {
                    res->reason = PUMP_DONE_DEADLINE; break;
                }
                last_clock = last_check;
                checked = 1;
            }
            if (finished) {
                res->reason = res->blocks ? PUMP_DONE_FULL : PUMP_DONE_SOURCE_ERROR;
                break;
            }
            if (invalid) { res->reason = PUMP_DONE_SOURCE_ERROR; break; }
            if (ready) {
                /* Recheck the clock after file I/O before choosing a sleep. */
                if (poll) continue;
                unsigned remaining = delay - (now - last_tx);
                unsigned until_monitor = LIVE_MONITOR_MS - (now - last_check);
                io->msleep(remaining < until_monitor ? remaining : until_monitor, io->ctx);
                continue;
            }

            unsigned tail = (q.head + q.count) % PUMP_LIVE_BLOCKS;
            unsigned char *block = workspace + tail * PUMP_LIVE_BLOCK_BYTES;
            unsigned room = PUMP_LIVE_BLOCK_BYTES - q.partial;
            int n = source->read(source->ctx, block + q.partial, room);
            if (n > 0 && (unsigned)n <= room) {
                last_data = now;
                q.partial += (unsigned)n;
                if (q.partial == PUMP_LIVE_BLOCK_BYTES) {
                    if (!live_parse(&q, &q.slots[tail], block)) {
                        res->reason = PUMP_DONE_SOURCE_ERROR; break;
                    }
                    q.partial = 0;
                    q.count++;
                }
            } else if (n == PUMP_SOURCE_END && !q.partial) {
                q.ended = 1;
            } else if (n != PUMP_SOURCE_WAIT) {
                res->reason = live_reason(n); break;
            } else if (now - last_data >= LIVE_STALL_MS) {
                res->reason = PUMP_DONE_SOURCE_STALL; break;
            } else {
                checked = 0; /* Refresh committed bytes and permission on wake. */
                io->msleep(LIVE_POLL_MS, io->ctx);
            }
            continue;
        }

        /* Always check the journal and then the exact admission before TX.
         * A cached idle check can neither submit nor retry a block. */
        int source_state = source->current(source->ctx);
        if (io->armed(io->ctx) != 1) { res->reason = PUMP_DONE_DISARM; break; }
        if (source_state != 1) { res->reason = live_reason(source_state); break; }
        unsigned before = io->now_ms(io->ctx);
        if (before < now || before - start >= cfg->deadline_ms) {
            res->reason = PUMP_DONE_DEADLINE; break;
        }
        checked = 1;
        last_check = before;
        int rc = io->tx(workspace + q.head * PUMP_LIVE_BLOCK_BYTES, PUMP_LIVE_BLOCK_BYTES, io->ctx);
        if (rc == 1) {
            unsigned after = io->now_ms(io->ctx);
            const struct live_slot *slot = &q.slots[q.head];
            if (slot->has_pts) {
                q.anchor_block = res->blocks;
                q.anchor_pts = slot->pts;
                q.anchor_due = due;
            }
            q.head = (q.head + 1u) % PUMP_LIVE_BLOCKS;
            q.count--;
            res->blocks++;
            res->sent += PUMP_LIVE_BLOCK_BYTES;
            busy_streak = 0;
            if (after < before) { res->reason = PUMP_DONE_DEADLINE; break; }
            last_clock = after;
            last_due = due_ms;
            /* Pace from the accepted submission. A long driver call is
             * itself a stall, so leave the next interval after its return. */
            last_tx = after - before > PACE_JITTER_MS ? after : before;
        } else if (rc == 0) {
            res->busy++;
            if (++busy_streak >= cfg->busy_max) { res->reason = PUMP_DONE_BUSY; break; }
            io->msleep(cfg->busy_sleep_ms, io->ctx);
        } else {
            res->reason = PUMP_DONE_TXERR; break;
        }
        if (now - last_progress >= 1000u) {
            last_progress = now;
            if (io->progress) io->progress(res->sent, res->busy, res->blocks, io->ctx);
        }
    }
    unsigned end = io->now_ms(io->ctx);
    res->elapsed_ms = end >= start ? end - start : 0;
    if (io->progress) io->progress(res->sent, res->busy, res->blocks, io->ctx);
}
