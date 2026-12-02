#ifndef R27_NAV_ROUTE_H
#define R27_NAV_ROUTE_H
#include <stddef.h>

enum aa17_nav_action { AA17_NAV_STOCK, AA17_NAV_OBSERVE, AA17_NAV_CONSUME };
enum aa17_nav_action aa17_nav_action(int modern, unsigned kind,
                                    const unsigned char *body, size_t size);

#endif
