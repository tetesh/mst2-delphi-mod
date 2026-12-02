#include "batch_runner.h"

unsigned long long br_profile_nonce(unsigned long long base,
                                    enum tp_kind kind) {
    /* unique per kind, never equal to the raw base, bit63 kept clear */
    unsigned long long n = base ^ (0x9e3779b97f4a7c15ull * (kind + 1));
    return n & 0x7fffffffffffffffull;
}

int batch_run(const struct batch_deps *d, struct batch_report *r,
              unsigned long long base_nonce) {
    r->n_run = 0;
    r->admitted_idx = -1;
    r->aborted = 0;
    for (unsigned i = 0; i < tp_count(); i++) {
        enum tp_kind k = tp_at(i);
        const struct trial_profile *p = tp_get(k);
        if (!p) continue;                    /* OMITTED is never run */
        if (r->n_run >= 8) { r->aborted = 1; return -1; }
        r->outcomes[r->n_run] = k;
        int rc = d->run_once(k, p->id,
                             br_profile_nonce(base_nonce, k), d->ctx);
        r->n_run++;
        if (rc < 0) {                        /* internal session error */
            d->verify_released(d->ctx);      /* best-effort, still abort */
            r->aborted = 1;
            return -1;
        }
        if (d->verify_released(d->ctx)) {    /* unresolved ownership */
            r->aborted = 1;                  /* admission never credited */
            return -1;
        }
        if (d->admitted(d->ctx)) {           /* clean admitted cycle */
            r->admitted_idx = (int)i;
            return 1;
        }
    }
    return 0;
}
