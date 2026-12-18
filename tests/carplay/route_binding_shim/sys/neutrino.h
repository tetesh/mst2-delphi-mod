#ifndef TEST_QNX_NEUTRINO_H
#define TEST_QNX_NEUTRINO_H
#include <stdint.h>
#include <time.h>
struct _server_info { int nd, flags, pid, scoid, chid; };
enum { _NTO_COF_DEAD = 1, _NTO_TIMEOUT_SEND = 2, _NTO_TIMEOUT_REPLY = 4 };
int TimerTimeout(clockid_t clock, int flags, void *event, const uint64_t *ns, void *old);
int ConnectServerInfo(int pid, int handle, struct _server_info *info);
#endif
