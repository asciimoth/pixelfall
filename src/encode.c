#include "encode.h"

#include <assert.h>
#include <string.h>
#include <zstd.h>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

// A view is mostly zero after XOR. Separate skip and run lengths from literals
// so repeated materials compress together even when their positions change.
// Grow the two sequences towards each other. The unused tail of the raw
// buffer holds the entire trial, including on concurrent worker threads.
enum { DIRECT, SPARSE, SPARSE_ZSTD };
enum { LENGTH = 3, TRIAL_LIMIT = 512 * 1024, SMALL = 64 };
_Static_assert(2 * TRIAL_LIMIT <= STREAM_BYTES, "trial fits in scratch");
_Static_assert(TRIAL_LIMIT < (1 << (8 * LENGTH)), "sparse length fits");

static WorkSet nonzero(const uint8_t *data) {
    WorkSet bits = 0;
#if defined(__SSE2__)
    for (int i = 0; i < 64; i += 16) {
        __m128i bytes = _mm_loadu_si128((const __m128i *)(data + i));
        unsigned zero = _mm_movemask_epi8(_mm_cmpeq_epi8(bytes, _mm_setzero_si128()));
        bits |= (uint64_t)(zero ^ 0xffffu) << i;
    }
#else
    for (int i = 0; i < 64; ++i)
        if (data[i])
            work_add(&bits, i);
#endif
    return bits;
}

static size_t pack_sparse(const uint8_t *raw, size_t size, uint8_t *out) {
    size_t front = LENGTH, back = size, previous = 0;
    for (size_t start = 0; start < size; start += 64) {
        WorkSet bits = 0;
        if (size - start >= 64)
            bits = nonzero(raw + start);
        else
            for (unsigned i = 0; i < size - start; ++i)
                if (raw[start + i])
                    work_add(&bits, i);
        while (bits) {
            size_t index = start + work_pop(&bits);
            size_t skip = index - previous;
            previous = index + 1;
            if (!skip && front > LENGTH && out[front - 1] < 255) {
                if (front + 1 >= back)
                    return 0;
                ++out[front - 1];
            } else {
                // 255 skips a long stretch without consuming a run.
                while (skip >= 255) {
                    if (front >= back)
                        return 0;
                    out[front++] = 255;
                    skip -= 255;
                }
                if (front + 3 >= back)
                    return 0;
                out[front++] = skip;
                out[front++] = 1;
            }
            out[--back] = raw[index];
        }
    }
    frame_put(out, size, LENGTH);
    memmove(out + front, out + back, size - back);
    return front + size - back;
}

static size_t sparse_size(const uint8_t *data, size_t n) {
    if (n < LENGTH)
        return 0;
    size_t size = frame_get(data, LENGTH);
    return size >= STREAM_HEADER && size > n && size <= TRIAL_LIMIT ? size : 0;
}

static size_t unpack_sparse(uint8_t *raw, const uint8_t *data, size_t n) {
    size_t size = sparse_size(data, n);
    if (!size)
        return 0;
    memset(raw, 0, size);
    size_t pos = 0, front = LENGTH;
    while (front < n) {
        unsigned skip = data[front++];
        if (skip >= size - pos || front == n)
            return 0;
        pos += skip;
        if (skip != 255) {
            unsigned run = data[front++];
            if (!run || run > n - front || run > size - pos)
                return 0;
            while (run--) {
                if (!data[--n])
                    return 0;
                raw[pos++] = data[n];
            }
        }
    }
    return size;
}

size_t encode_packet(uint8_t *raw, size_t size, uint8_t *packet, size_t capacity) {
    if (size < STREAM_HEADER || capacity <= 1)
        return 0;
    // Large terrain refreshes have dense planes. Avoid a second scan on
    // the most expensive ticks and compress those updates directly.
    size_t packed = size <= TRIAL_LIMIT ? pack_sparse(raw, size, raw + size) : 0;
    const uint8_t *src = packed ? raw + size : raw;
    size_t length = packed ? packed : size;
    if (!packed || packed > SMALL) {
        size_t n = ZSTD_compress(packet + 1, capacity - 1, src, length, STREAM_COMPRESSION);
        if (!ZSTD_isError(n) && (!packed || n < packed)) {
            packet[0] = packed ? SPARSE_ZSTD : DIRECT;
            return n + 1;
        }
    }
    if (!packed || packed > capacity - 1)
        return 0;
    packet[0] = SPARSE;
    memcpy(packet + 1, src, packed);
    return packed + 1;
}

size_t encode_space(const uint8_t *packet, size_t size) {
    if (size <= 1 || packet[0] > SPARSE_ZSTD)
        return 0;
    if (*packet == SPARSE)
        return sparse_size(packet + 1, size - 1);
    // Check the entire frame before the caller grows its receive buffer.
    // ZSTD_decompress would also accept multiple concatenated frames.
    if (ZSTD_findFrameCompressedSize(packet + 1, size - 1) != size - 1)
        return 0;
    uint64_t expected = ZSTD_getFrameContentSize(packet + 1, size - 1);
    if (expected == ZSTD_CONTENTSIZE_UNKNOWN || expected == ZSTD_CONTENTSIZE_ERROR ||
        expected > SIZE_MAX)
        return 0;
    if (*packet == DIRECT)
        return expected >= STREAM_HEADER ? expected : 0;
    // The expanded length is inside the compressed payload. Leave room
    // for the largest possible output followed by the packed bytes.
    return expected >= LENGTH && expected < TRIAL_LIMIT ? TRIAL_LIMIT + expected : 0;
}

size_t encode_read(uint8_t *raw, size_t capacity, const uint8_t *packet, size_t size) {
    size_t space = encode_space(packet, size);
    if (!space || space > capacity)
        return 0;
    const uint8_t *data = packet + 1;
    size_t n = size - 1;
    if (*packet == SPARSE)
        return unpack_sparse(raw, data, n);
    if (*packet == DIRECT)
        return ZSTD_decompress(raw, space, data, n) == space ? space : 0;
    uint8_t *scratch = raw + TRIAL_LIMIT;
    size_t packed = space - TRIAL_LIMIT;
    if (ZSTD_decompress(scratch, packed, data, n) != packed)
        return 0;
    return unpack_sparse(raw, scratch, packed);
}

static void encode(void *context) {
    EncodeView *v = context;
    v->bytes = 0;
    if (v->header >= v->capacity)
        return;
    size_t size = stream_write(v->sender, v->view, v->slot, v->accepted, v->sample,
                               v->raw + v->prefix, STREAM_BYTES);
    if (!size)
        return;
    size_t n =
        encode_packet(v->raw, size + v->prefix, v->packet + v->header, v->capacity - v->header);
    if (n)
        v->bytes = n + v->header;
}

void encode_views(Workers *workers, EncodeView views[], size_t count) {
    assert(count < PLAYERS);
    WorkerJob jobs[PLAYERS - 1];
    for (size_t i = 1; i < count; ++i)
        workers_submit(workers, &jobs[i], encode, &views[i]);
    if (count)
        encode(&views[0]);
    for (size_t i = 1; i < count; ++i)
        workers_wait(&jobs[i]);
}
