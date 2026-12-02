#ifndef TS_REBASE_H
#define TS_REBASE_H
struct ts_rebase_result { unsigned long long shift90,first90,previous_max90,frame90;unsigned pcr_count,pts_count,dts_count; };
/* Exactly one resume of a finite TS clip. Validate fully before any mutation.
 * submitted is the byte prefix actually accepted by the first episode.
 * elapsed is wall ms since its original pump start; no clock wrap is accepted. */
int ts_rebase_clip(unsigned char *clip,unsigned size,unsigned submitted,unsigned elapsed,struct ts_rebase_result *result);
#endif
