#include "version_request.h"
#include <string.h>

int aa17_version_request(unsigned channel, unsigned char *data, size_t size, unsigned minor)
{
    static const unsigned char stock[] = {0, 1, 0, 1, 0, 3};
    if (minor != AA17_VERSION_MINOR || channel || !data || size != sizeof(stock) || memcmp(data, stock, size))
        return 0;
    data[5] = AA17_VERSION_MINOR;
    return 1;
}

unsigned aa17_response_minor(unsigned requested, const unsigned char *data, size_t size,
                            int native_accepted)
{
    /* The pinned Controller removes the message ID. The six-byte header
     * ends with the big-endian MATCH status and may be followed by WireConfig. */
    static const unsigned char modern[] = {0, 1, 0, 7, 0, 0};
    return requested == AA17_VERSION_MINOR && native_accepted && data && size >= sizeof(modern) &&
           !memcmp(data, modern, sizeof(modern)) ? AA17_VERSION_MINOR : 0u;
}
