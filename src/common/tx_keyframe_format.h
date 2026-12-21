#ifndef AA_TX_KEYFRAME_FORMAT_H
#define AA_TX_KEYFRAME_FORMAT_H

/* TSF1 little-endian wire record. The rest of the metadata is serialized in
 * tx_keyframe.h and verified by tools/unpack_tx_keyframe.py. */
#define TX_KEYFRAME_AA_NAME "tx-first-aa.bin"
#define TX_KEYFRAME_CARPLAY_NAME "tx-first-carplay.bin"
#define TX_KEYFRAME_MAGIC "TSF1"
#define TX_KEYFRAME_END "TFE1"

enum {
    TX_KEYFRAME_HEADER = 120, TX_KEYFRAME_TRAILER = 4,
    TX_KEYFRAME_TOTAL_AT = 4, TX_KEYFRAME_BOOT_AT = 8, TX_KEYFRAME_EPOCH_AT = 20,
    TX_KEYFRAME_SOURCE_AT = 24, TX_KEYFRAME_TS_BYTES_AT = 68, TX_KEYFRAME_FIRST_RETURN_AT = 96
};

#endif
