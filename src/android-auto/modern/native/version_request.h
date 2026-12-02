#ifndef R27_VERSION_REQUEST_H
#define R27_VERSION_REQUEST_H
#include <stddef.h>

#define AA17_VERSION_MINOR 7u
int aa17_version_request(unsigned channel, unsigned char *data, size_t size, unsigned minor);
unsigned aa17_response_minor(unsigned requested, const unsigned char *data, size_t size,
                            int native_accepted);

#endif
