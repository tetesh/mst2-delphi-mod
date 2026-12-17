#ifndef CP111_MEDIA_DIAGNOSTIC_FORMAT_H
#define CP111_MEDIA_DIAGNOSTIC_FORMAT_H

/* A bounded, sealed text snapshot. QNX shared memory cannot rename files;
 * readers must reject an incomplete in-place publication. The CRC protects
 * the bytes before the final crc32=xxxxxxxx newline, not its authenticity. */
#define CP111_MEDIA_DIAGNOSTIC_HEADER "CP111_MEDIA_DIAG_1\n"
#define CP111_MEDIA_DIAGNOSTIC_PATH "/dev/shmem/cp111-media-diagnostic.txt"
#define CP111_MEDIA_DIAGNOSTIC_LIMIT 16384u
#define CP111_MEDIA_DIAGNOSTIC_CRC_PREFIX "crc32="
#define CP111_MEDIA_DIAGNOSTIC_CRC_BYTES 15u

#endif
