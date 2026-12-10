#ifndef AA_PRIMARY_SPEED_CAPTURE_H
#define AA_PRIMARY_SPEED_CAPTURE_H

/* Initialize forwarding even when sampling is not admitted for this process. */
int aa_primary_speed_start(int enable);
void aa_primary_speed_counters(unsigned *samples, unsigned *limits, unsigned *expired);

#endif
