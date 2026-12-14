/* Reuse the deterministic transport double and the actual engine, ring,
 * packetizer and sender. Only VE service and driver scheduling are modeled.
 * Optional trace format: AU count, AU block counts, gap count, TX gaps in ms, optional VE sample count and durations in ms. */
#define main transport_main
#include "test_transport.c"
#undef main

static unsigned blocks[1024] = {5,4,16,3,4,5,6,16,2,6,3,6};
static unsigned gaps[1024] = {8};
static unsigned service[1024] = {26};
static unsigned nb = 12, ng = 1, ns = 1;

static void load_trace(const char *path)
{
    FILE *f = fopen(path,"r");
    assert(f && fscanf(f,"%u",&nb) == 1 && nb && nb <= 1024);
    for (unsigned i=0; i<nb; ++i)
        assert(fscanf(f,"%u",&blocks[i])==1 && blocks[i] && blocks[i]<=44);
    assert(fscanf(f,"%u",&ng)==1 && ng && ng <= 1024);
    for (unsigned i=0; i<ng; ++i)
        assert(fscanf(f,"%u",&gaps[i])==1 && gaps[i] && gaps[i]<1000);
    if (fscanf(f,"%u",&ns) == 1) {
        assert(ns && ns <= 1024);
        for (unsigned i=0; i<ns; ++i)
            assert(fscanf(f,"%u",&service[i])==1 && service[i] && service[i]<50);
    }
    assert(!fclose(f));
}

static int replay(unsigned profile, unsigned period)
{
    size_t input_size = aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD);
    size_t output_size = aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD);
    struct aa_ring *in = allocate_aligned(64,input_size), *out = allocate_aligned(64,output_size);
    assert(in && out);
    assert(!aa_ring_init(in,input_size,boot,42,AA_RING_INPUT_SLOTS,AA_RING_INPUT_PAYLOAD,1000));
    assert(!aa_ring_init(out,output_size,boot,43,AA_RING_OUTPUT_SLOTS,AA_RING_OUTPUT_PAYLOAD,1000));
    struct r16_engine *e = calloc(1,sizeof(*e));
    assert(e && !r16_engine_init(e,in,out,boot,42,r14_tables,r16_slate_au,sizeof(r16_slate_au),1000*MS));
    struct r18_transcode *w;
    assert(!r18_transcode_create(&w,"/worker"));
    e->transcoder = w;
    expect(out,R16_SOURCE_SLATE,0);
    assert(aa_ring_begin(in,1,1000)==AA_RING_OK);
    run(e,1000*MS);
    struct aa_perm_stream stream = {.generation=R16_ENGINE_GENERATION,.owner=43};
    struct deadline_tx tx = {.result=1};
    const struct aa_perm_stream_io io = {
        .permit=tx_permit,.tx=tx_deadline,.context=&tx,.current_ms=tx_ms,.current_ns=tx_ns
    };
    unsigned tx_at=1000, tx_index=0, issued=0, skipped=0, oldest=0, max_depth=0, end=0;
    unsigned slots=0, peak_work=0, work=0, due=0, queued[1024]={0}, min_margin=~0u;
    unsigned ts[1024]={0}, expired=0, eligible_at=1000, outstanding=0;
    unsigned peak_remaining=0, peak_known=0, started=0, busy=0, blocked44=0;
    for (unsigned now=1000;now<33000;++now) {
        if (now==due) {
            w->encoded=1;
            w->au.generation=1;
            w->au.captured_ns=(started-15u)*MS;
            w->au.scheduled_ns=started*MS;
            w->au.size=outstanding*6072u-500u;
            w->au.idr=1;
            memcpy(w->au.data,max_au,w->au.size);
            w->au.data[w->au.size-1]=0x80;
            run(e, now*MS);
            assert(!e->first_fail_stage && !w->encoded && e->published_phone==issued);
            due=0;
            outstanding=0;
        }
        if (now<31000 && now==eligible_at) {
            eligible_at+=period;
            run(e,now*MS);
            /* Profile zero keeps raw input slots fixed. Profiles one and
             * two force the same encoded large-AU sequence, so skipping
             * one admission cannot selectively remove all large frames.
             * Profile six also feeds recorded costs by encoded order. */
            unsigned n=blocks[(profile==6 ? issued : slots)%nb];
            if (profile==1) n=(issued%2) ? 18u : 20u;
            if (profile==2) n=(issued%12)==7 ? 44u : 5u;
            if (profile==3) n=4u;
            if (profile==4) n=44u;
            if (profile==5) n=(now<16000) ? 20u : 4u;
            ++slots;
            if (w->output_room) {
                assert(!outstanding);
                unsigned known=work-stream.offset/AA_PERM_BLOCK_BYTES;
                if (known>peak_known) peak_known=known;
                if (known+n>peak_remaining) peak_remaining=known+n;
                started=now;
                unsigned service_ms=(profile==0 || profile==6) ? service[issued%ns] : 26u;
                busy+=service_ms;
                due=now+service_ms;
                queued[issued++]=n;
                outstanding=n;
                work+=n;
                if (work>peak_work) peak_work=work;
                if (issued-oldest>max_depth) max_depth=issued-oldest;
            } else {
                if (n==44 && work-stream.offset/AA_PERM_BLOCK_BYTES > 17)
                    ++blocked44;
                ++skipped;
            }
        }
        if (now==tx_at) {
            tx_at+=(profile==0 || profile==6) ? gaps[tx_index++%ng] : profile==3 ? 8u : 13u;
            enum aa_perm_stream_result step=step_deadline(&stream,in,out,&io,now);
            if (step==AA_PERM_STREAM_EXPIRED) { ++expired; break; }
            assert(step==AA_PERM_STREAM_WAIT || step==AA_PERM_STREAM_PROGRESS);
            if (stream.aa_frames>oldest) {
                assert(stream.aa_frames==oldest+1 && work>=queued[oldest]);
                unsigned lead=(unsigned)((stream.tx_pts90-stream.last_pcr27/300u)/90u);
                assert(lead>=40 && lead<2000);
                if (lead-40u<min_margin) min_margin=lead-40u;
                work-=queued[oldest];
                ts[oldest++]=now;
            }
        }
        if (now<31000) end=oldest;
    }
    printf("profile=%u slot_ms=%u paths=%u admitted=%u skipped=%u delivered=%u within=%u max_depth=%u peak_whole=%u min_margin_ms=%u expired=%u peak_known=%u peak_remaining=%u ve_busy_ms=%u blocked44=%u\n",
           profile,period,slots,issued,skipped,oldest,end,max_depth,peak_work,min_margin,expired,peak_known,peak_remaining,busy,blocked44);
    printf("times");
    for (unsigned i=0;i<oldest;++i) printf(" %u",ts[i]);
    puts("");
    fflush(stdout);
    assert(expired || (oldest==issued && !stream.discarded && !tx.discontinuities));
    r18_transcode_close(w);
    free(e); free(in); free(out);
    return expired || (profile==0 && skipped && max_depth<=3) || max_depth>16 ||
           peak_known>17 || peak_remaining>61 || (profile==4 && !blocked44);
}
/* A count-only cap must not reject small pictures whose complete transport
 * budget still fits. Exercise the real engine and ring, then demonstrate that
 * the unchanged time guard still blocks the next maximum-size picture. */
static void check_small_picture_admission(void)
{
    size_t input_size=aa_ring_size(AA_RING_INPUT_SLOTS,AA_RING_INPUT_PAYLOAD);
    size_t output_size=aa_ring_size(AA_RING_OUTPUT_SLOTS,AA_RING_OUTPUT_PAYLOAD);
    struct aa_ring *in=allocate_aligned(64,input_size), *out=allocate_aligned(64,output_size);
    assert(in && out);
    assert(!aa_ring_init(in,input_size,boot,42,AA_RING_INPUT_SLOTS,AA_RING_INPUT_PAYLOAD,1000));
    assert(!aa_ring_init(out,output_size,boot,43,AA_RING_OUTPUT_SLOTS,AA_RING_OUTPUT_PAYLOAD,1000));
    struct r16_engine *e=calloc(1,sizeof(*e));
    assert(e && !r16_engine_init(e,in,out,boot,42,r14_tables,r16_slate_au,sizeof(r16_slate_au),1000*MS));
    struct r18_transcode *w;
    assert(!r18_transcode_create(&w,"/worker"));
    e->transcoder=w;
    expect(out,R16_SOURCE_SLATE,0);
    assert(aa_ring_begin(in,1,1000)==AA_RING_OK);
    for (unsigned i=0;i<9;++i) {
        unsigned now=1000+i*50u;
        run(e,now*MS);
        assert(w->output_room); /* The seventh through ninth used to be rejected. */
        w->encoded=1;
        w->au.generation=1;
        w->au.captured_ns=(now-15u)*MS;
        w->au.scheduled_ns=now*MS;
        w->au.size=2u*6072u-500u;
        w->au.idr=1;
        memcpy(w->au.data,max_au,w->au.size);
        w->au.data[w->au.size-1]=0x80;
        run(e,now*MS);
        assert(!w->encoded && e->published_phone==i+1u && !e->first_fail_stage);
    }
    struct aa_ring_snapshot snapshot;
    assert(aa_ring_snapshot(out,&snapshot)==AA_RING_OK && snapshot.available==9);
    run(e,1450*MS);
    assert(!w->output_room); /* 18 known blocks + 44 reserved exceeds 61. */
    struct aa_ring_record head;
    assert(aa_ring_peek(out,&head)==AA_RING_OK);
    assert(aa_ring_output_advance(out,&head,1,2)==AA_RING_OK);
    run(e,1452*MS);
    assert(w->output_room); /* Actual committed block leaves 17 + 44 == 61. */
    r18_transcode_close(w);
    free(e);free(in);free(out);
    puts("PASS nine small pictures, unchanged time guard and committed head progress");
}

int main(int argc,char **argv)
{
    if (argc>1) load_trace(argv[1]);
    size_t n=sizeof(r16_slate_au);
    memcpy(max_au,r16_slate_au,n);
    const uint8_t filler[]={0,0,1,0x0c};
    memcpy(max_au+n,filler,sizeof filler);
    memset(max_au+n+sizeof filler,0xff,sizeof(max_au)-n-sizeof filler);
    check_small_picture_admission();
    int rc=0;
    for (unsigned p=0;p<7;++p)
        rc|=replay(p,50);
    rc|=replay(0,60);
    rc|=replay(6,60);
    return rc;
}
