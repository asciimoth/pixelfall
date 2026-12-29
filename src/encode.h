#ifndef PIXELFALL_ENCODE_H
#define PIXELFALL_ENCODE_H

#include "stream.h"

// Encode one view including any game prefix into a separate packet buffer.
// Provide at least max(size, STREAM_BYTES) raw bytes. Only the unused tail
// is modified. Return the packet length, or zero on failure.
size_t encode_packet(uint8_t *raw, size_t size, uint8_t *packet, size_t capacity);
// Required decode buffer bytes, including scratch. Check against the protocol
// maximum before allocating. Zero for an invalid envelope.
size_t encode_space(const uint8_t *packet, size_t size);
// Decode into a distinct buffer. Return bytes written, or zero on failure.
size_t encode_read(uint8_t *raw, size_t capacity, const uint8_t *packet, size_t size);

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
// STREAM_BYTES raw bytes and capacity packet bytes. Encode the prefix with
// the delta, preserving the packet header. Zero output bytes means failure
// and the caller must drop that sender. All jobs finish before return.
void encode_views(Workers *workers, EncodeView views[], size_t count);

#endif
