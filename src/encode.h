#ifndef PIXELFALL_ENCODE_H
#define PIXELFALL_ENCODE_H

#include "stream.h"

typedef struct {
    StreamSender *sender;
    const Snapshot *view;
    int slot;
    uint32_t accepted, sample;
    uint8_t *raw, *packet;
    size_t prefix, header, capacity;
    size_t bytes;
} EncodeView;

// Encode up to PLAYERS - 1 views. Each borrows a distinct sender, prefix +
// STREAM_BYTES raw bytes and capacity packet bytes. Compress the prefix with
// the delta, preserving the packet header. Zero output bytes means failure
// and the caller must drop that sender. All jobs finish before return.
void encode_views(Workers *workers, EncodeView views[], size_t count);

#endif
