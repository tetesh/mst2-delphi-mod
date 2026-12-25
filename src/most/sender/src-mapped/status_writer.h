#ifndef AA_STATUS_WRITER_H
#define AA_STATUS_WRITER_H
#include <stddef.h>
#include <stdint.h>
/* Diagnostic snapshots only. No command, lease, ownership or cleanup receipt
 * may use this lossy mailbox. Storage remains valid until process exit. */
enum { STATUS_WRITER_BYTES = 2048, STATUS_WRITER_PATH = 256, STATUS_WRITER_SLOTS = 24, STATUS_WRITER_BLOB_BYTES = 300000 };
int status_writer_start(void);
int status_writer_offer(const char *path, const void *bytes, size_t size);
int status_writer_append(const char *path, const void *bytes, size_t size, size_t maximum);
int status_writer_blob(const char *path, const void *bytes, size_t size, const char *previous, const char *first);
int status_writer_copy(const char *source, const char *destination, size_t maximum);
int status_writer_first(const char *path, const void *bytes, size_t size);
int status_writer_rotate(const char *path, const char *previous, size_t maximum);
/* An uncertain close latches its errno and rejects further work for this process. */
int status_writer_error(void);
uint32_t status_writer_dropped(void);
void status_writer_stop(void);
#endif
