#ifndef NAVSD_EARLY_H
#define NAVSD_EARLY_H
/* Marker states are results of bounded, exact reads; MISSING means ENOENT only. */
enum early_marker { EARLY_MISSING=0, EARLY_VALID=1, EARLY_BAD=2 };
enum early_action { EARLY_NEW=0, EARLY_SKIP=1, EARLY_RECOVER=2, EARLY_UNRESOLVED=3 };
int early_policy(enum early_marker attempt,enum early_marker prepared,enum early_marker safe);
int probe_main(int,char **,void *,void *);
#endif
