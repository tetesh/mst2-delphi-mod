#ifndef CP111_TEST_RECEIVER_POLL_H
#define CP111_TEST_RECEIVER_POLL_H

/* Parse libc declarations before redirecting the test call. Fortified poll
 * wrappers may otherwise retain an assembly alias to the real libc symbol. */
#include <poll.h>

int receiver_test_poll(struct pollfd *fds, nfds_t count, int timeout);
#define poll receiver_test_poll

#endif
