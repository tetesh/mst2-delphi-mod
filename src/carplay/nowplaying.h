#ifndef CP_NOWPLAYING_H
#define CP_NOWPLAYING_H

/* Start once before session_open. Stop once after the stock callbacks have
 * quiesced. Session calls do not read PPS or artwork on the callback thread. */
int cp_nowplaying_start(void);
void cp_nowplaying_session_open(const void *session);
void cp_nowplaying_session_close(const void *session);
void cp_nowplaying_stop(void);

#endif
