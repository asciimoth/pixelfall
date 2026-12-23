#include "messages.h"

#include <assert.h>
#include <string.h>

static void byte_limits(void) {
    Messages batch = {0};
    MessageQueue queue = {0};
    uint8_t payload[MESSAGE_PAYLOAD] = {0};
    MessageEvent event = {{(const uint8_t *)"t", 1}, {payload, MESSAGE_PAYLOAD}};
    assert(messages_push(&batch, event));
    assert(messages_push_local(&queue, event));
    // Two headers and two one-byte topics use eight bytes.
    event.payload.size = MESSAGE_BYTES - MESSAGE_PAYLOAD - 8;
    size_t first = batch.size;
    assert(messages_push(&batch, event) && batch.size == MESSAGE_BYTES);
    assert(messages_push_local(&queue, event) && queue.size == MESSAGE_BYTES);
    assert(!messages_push_local(&queue, (MessageEvent){.topic = event.topic}));
    assert(queue.count == 2 && queue.size == batch.size &&
           !memcmp(queue.data, batch.data, batch.size));
    queue.count = queue.size = 0;
    MessageSpan full = {batch.data, batch.size};
    assert(messages_batch_count(full, MESSAGE_RAW) == 2);
    for (int i = 0; i < 7; ++i)
        assert(messages_append(&queue, full, MESSAGE_RAW));
    assert(!messages_append(&queue, full, MESSAGE_RAW) && queue.size == 7 * MESSAGE_BYTES);
    assert(!messages_collect(&queue, &batch) && queue.size == 7 * MESSAGE_BYTES);
    // The 16-bit backlog length can hold one byte less than eight full batches.
    batch.size = first;
    batch.count = 1;
    --event.payload.size;
    assert(messages_push(&batch, event));
    assert(messages_collect(&queue, &batch));
    assert(queue.size == MESSAGE_BACKLOG_BYTES && queue.count == 16);
    MessageSpan all = {queue.data, queue.size};
    assert(messages_count(all, MESSAGE_RAW) == 16 && messages_batch_count(all, MESSAGE_RAW) == -1);
    assert(!messages_append(&queue, (MessageSpan){batch.data, first}, MESSAGE_RAW));
}

static void payloads(void) {
    MessageQueue queue = {0};
    uint8_t data[] = {1, 1, 0, 'x', 0xf6, 1, 1, 0, 'y', 0xff};
    MessageSpan batch = {data, sizeof data};
    assert(messages_batch_count(batch, MESSAGE_RAW) == 2);
    assert(!messages_append(&queue, batch, MESSAGE_BINARY));
    assert(!queue.count && !queue.size);
    data[9] = 0xf4;
    assert(messages_append(&queue, batch, MESSAGE_BINARY));
    assert(queue.count == 2 && queue.size == sizeof data);
    // A raw empty string is valid only for map messages.
    batch.size = 4;
    data[1] = 0;
    assert(messages_count(batch, MESSAGE_RAW) == 1);
    assert(messages_count(batch, MESSAGE_BINARY) == -1);
}

static void broadcast(void) {
    Messages out[3] = {0};
    MessageQueue queue = {0};
    MessageEvent event = {{(const uint8_t *)"t", 1}, {(const uint8_t *)"\1", 1}};
    assert(messages_broadcast(out, 3, 0, event));
    assert(!messages_broadcast(out, 3, 0, (MessageEvent){0}));
    assert(!messages_broadcast(out, 3, 9, event));
    assert(!out[0].size && !out[0].count);
    assert(messages_push(&out[2], (MessageEvent){event.topic, {(const uint8_t *)"\2", 1}}));
    assert(messages_broadcast(out, 3, 5, event));
    assert(out[0].count == 1 && out[2].count == 2 && out[0].size == 5 && out[2].size == 10);
    assert(out[2].data[4] == 2 && out[2].data[9] == 1);
    assert(!memcmp(out[0].data, out[2].data + out[0].size, out[0].size));
    for (int i = 2; i < MESSAGE_COUNT; ++i)
        assert(messages_broadcast(out, 3, 5, event));
    assert(!messages_broadcast(out, 3, 5, event));
    assert(!out[1].count && !out[1].size);
    assert(out[0].size == 5 * (MESSAGE_COUNT - 1));
    assert(out[0].count == MESSAGE_COUNT - 1 && out[2].count == MESSAGE_COUNT);
    for (int i = 0; i < MESSAGE_BACKLOG / MESSAGE_COUNT; ++i)
        assert(messages_collect(&queue, &out[2]));
    assert(!messages_collect(&queue, &out[0]));
    assert(queue.count == MESSAGE_BACKLOG && queue.size == MESSAGE_BACKLOG * 5);
    assert(messages_count((MessageSpan){queue.data, queue.size}, MESSAGE_BINARY) ==
           MESSAGE_BACKLOG);
}

int main(void) {
    byte_limits();
    payloads();
    broadcast();
    Messages batch = {0};
    MessageQueue queue = {0};
    const uint8_t data[] = {1, 3, 0, 't', 'x', 0, 'z'};
    MessageEvent event = {{data + 3, 1}, {data + 4, 3}};
    assert(messages_push(&batch, event));
    assert(batch.size == sizeof data && !memcmp(batch.data, data, sizeof data));
    for (size_t i = 1; i < sizeof data; ++i)
        assert(!messages_append(&queue, (MessageSpan){data, i}, MESSAGE_RAW));
    assert(!queue.size && !queue.count);
    assert(messages_append(&queue, (MessageSpan){data, sizeof data}, MESSAGE_RAW));
    MessageSpan span = {queue.data, queue.size};
    assert(messages_next(&span, &event) && !span.size);
    assert(event.topic.size == 1 && event.topic.data[0] == 't');
    assert(event.payload.size == 3 && !memcmp(event.payload.data, "x\0z", 3));
    assert(!messages_next(&span, &event));

    uint8_t large[MESSAGE_PAYLOAD + 1];
    memset(large, 'a', sizeof large);
    event = (MessageEvent){{large, MESSAGE_TOPIC}, {large, MESSAGE_PAYLOAD}};
    assert(messages_push(&batch, event));
    assert(!messages_push(&batch, event));
    event.payload.size++;
    assert(!messages_push(&batch, event));
    event.payload = (MessageSpan){0};
    event.topic.size++;
    assert(!messages_push(&batch, event));
    event.topic.size = 0;
    assert(!messages_push(&batch, event));
    event.topic.size = 1;
    large[0] = 0;
    assert(!messages_push(&batch, event));
    large[0] = 't';
    assert(batch.count == 2);
    for (int i = 2; i < MESSAGE_COUNT; ++i)
        assert(messages_push(&batch, event));
    assert(!messages_push(&batch, event));
    span = (MessageSpan){batch.data, batch.size};
    batch.data[batch.size - 1] = 0;
    assert(!messages_append(&queue, span, MESSAGE_RAW) && queue.size == sizeof data);
    batch.data[batch.size - 1] = 't';
    queue.size = queue.count = 0;
    for (int i = 0; i < MESSAGE_BACKLOG / MESSAGE_COUNT; ++i)
        assert(messages_append(&queue, span, MESSAGE_RAW));
    assert(!messages_append(&queue, span, MESSAGE_RAW) && queue.count == MESSAGE_BACKLOG);
    assert(messages_count((MessageSpan){queue.data, queue.size}, MESSAGE_RAW) == MESSAGE_BACKLOG);
    // The event limit applies independently of byte capacity.
    queue.size = queue.count = 0;
    for (int i = 0; i < MESSAGE_COUNT; ++i)
        assert(messages_push_local(&queue, event));
    assert(!messages_push_local(&queue, event));
    assert(queue.count == MESSAGE_COUNT && queue.size == MESSAGE_COUNT * 4);
    uint8_t small[(MESSAGE_BACKLOG + 1) * 4];
    for (int i = 0; i <= MESSAGE_BACKLOG; ++i)
        memcpy(small + 4 * i, "\1\0\0t", 4);
    span = (MessageSpan){small, (MESSAGE_COUNT + 1) * 4};
    assert(messages_count(span, MESSAGE_RAW) == MESSAGE_COUNT + 1 &&
           messages_batch_count(span, MESSAGE_RAW) == -1);
    assert(messages_count((MessageSpan){small, sizeof small}, MESSAGE_RAW) == -1);
}
