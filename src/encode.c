#include "encode.h"

#include <assert.h>
#include <zstd.h>

static void encode(void *context) {
    EncodeView *v = context;
    v->bytes = 0;
    if (v->header >= v->capacity)
        return;
    size_t size = stream_write(v->sender, v->view, v->slot, v->accepted, v->sample,
                               v->raw + v->prefix, STREAM_BYTES);
    if (!size)
        return;
    size += v->prefix;
    size_t n = ZSTD_compress(v->packet + v->header, v->capacity - v->header, v->raw, size,
                             stream_compression(size));
    if (!ZSTD_isError(n))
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
