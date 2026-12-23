#include "messages.h"

#include <assert.h>
#include <string.h>

static void byte_limits(void) {
    Messages batch = {0};
    MessageQueue queue = {0};
    uint8_t payload[MESSAGE_PAYLOAD] = {0};
    MessageEvent event = {{(const uint8_t *)"t", 1}, {payload, MESSAGE_PAYLOAD}};
    assert(messages_push(&batch, event) && batch.size == MESSAGE_BYTES);
    assert(messages_push_local(&queue, event) && queue.size == MESSAGE_BYTES);
    batch = (Messages){0};
    queue = (MessageQueue){0};
    event.payload.size = MESSAGE_BYTES / 2;
    assert(messages_push(&batch, event));
    assert(messages_push_local(&queue, event));
    // Two headers and two one-byte topics use eight bytes.
    event.payload.size = MESSAGE_BYTES / 2 - 8;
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
    enum { EVENTS = MESSAGE_BYTES / 5, BATCHES = MESSAGE_BACKLOG_BYTES / (5 * EVENTS) };
    for (int i = 2; i < EVENTS; ++i)
        assert(messages_broadcast(out, 3, 5, event));
    assert(!messages_broadcast(out, 3, 5, event));
    assert(!out[1].count && !out[1].size);
    assert(out[0].size == 5 * (EVENTS - 1));
    assert(out[0].count == EVENTS - 1 && out[2].count == EVENTS);
    for (int i = 0; i < BATCHES; ++i)
        assert(messages_collect(&queue, &out[2]));
    assert(!messages_collect(&queue, &out[0]));
    assert(queue.count == EVENTS * BATCHES && queue.size == queue.count * 5);
    assert(messages_count((MessageSpan){queue.data, queue.size}, MESSAGE_BINARY) ==
           EVENTS * BATCHES);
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
    event = (MessageEvent){{large, MESSAGE_TOPIC},
                           {large, MESSAGE_BYTES - MESSAGE_HEADER - MESSAGE_TOPIC}};
    batch = (Messages){0};
    ++event.payload.size;
    assert(!messages_push(&batch, event));
    --event.payload.size;
    assert(messages_push(&batch, event) && batch.size == MESSAGE_BYTES);
    span = (MessageSpan){batch.data, batch.size};
    assert(messages_batch_count(span, MESSAGE_RAW) == 1);
    batch.data[MESSAGE_HEADER] = 0;
    assert(!messages_append(&queue, span, MESSAGE_RAW) && queue.size == sizeof data);
    batch = (Messages){0};
    event.payload = (MessageSpan){0};
    event.topic.size++;
    assert(!messages_push(&batch, event));
    event.topic.size = 0;
    assert(!messages_push(&batch, event));
    event.topic.size = 1;
    large[0] = 0;
    assert(!messages_push(&batch, event));
    large[0] = 't';
    queue = (MessageQueue){0};
    for (int i = 0; i < MESSAGE_BYTES / 4; ++i)
        assert(messages_push_local(&queue, event));
    assert(!messages_push_local(&queue, event));
    assert(queue.count == MESSAGE_BYTES / 4 && queue.size == MESSAGE_BYTES);
    assert(messages_batch_count((MessageSpan){queue.data, queue.size}, MESSAGE_RAW) ==
           MESSAGE_BYTES / 4);
}
