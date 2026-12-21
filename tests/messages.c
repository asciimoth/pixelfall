#include "messages.h"

#include <assert.h>
#include <string.h>

static void byte_limits(void) {
    Messages batch = {0};
    MessageQueue queue = {0};
    uint8_t payload[MESSAGE_PAYLOAD] = {0};
    MessageEvent event = {{(const uint8_t *)"t", 1}, {payload, MESSAGE_PAYLOAD}};
    assert(messages_push(&batch, event));
    // Two headers and two one-byte topics use eight bytes.
    event.payload.size = MESSAGE_BYTES - MESSAGE_PAYLOAD - 8;
    size_t first = batch.size;
    assert(messages_push(&batch, event) && batch.size == MESSAGE_BYTES);
    MessageSpan full = {batch.data, batch.size};
    assert(messages_batch_count(full) == 2);
    for (int i = 0; i < 7; ++i)
        assert(messages_append(&queue, full));
    assert(!messages_append(&queue, full) && queue.size == 7 * MESSAGE_BYTES);
    // The 16-bit backlog length can hold one byte less than eight full batches.
    batch.size = first;
    batch.count = 1;
    --event.payload.size;
    assert(messages_push(&batch, event));
    assert(messages_append(&queue, (MessageSpan){batch.data, batch.size}));
    assert(queue.size == MESSAGE_BACKLOG_BYTES && queue.count == 16);
    MessageSpan all = {queue.data, queue.size};
    assert(messages_count(all) == 16 && messages_batch_count(all) == -1);
    assert(!messages_append(&queue, (MessageSpan){batch.data, first}));
}

int main(void) {
    byte_limits();
    Messages batch = {0};
    MessageQueue queue = {0};
    const uint8_t data[] = {1, 3, 0, 't', 'x', 0, 'z'};
    MessageEvent event = {{data + 3, 1}, {data + 4, 3}};
    assert(messages_push(&batch, event));
    assert(batch.size == sizeof data && !memcmp(batch.data, data, sizeof data));
    for (size_t i = 1; i < sizeof data; ++i)
        assert(!messages_append(&queue, (MessageSpan){data, i}));
    assert(!queue.size && !queue.count);
    assert(messages_append(&queue, (MessageSpan){data, sizeof data}));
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
    assert(!messages_append(&queue, span) && queue.size == sizeof data);
    batch.data[batch.size - 1] = 't';
    queue.size = queue.count = 0;
    for (int i = 0; i < MESSAGE_BACKLOG / MESSAGE_COUNT; ++i)
        assert(messages_append(&queue, span));
    assert(!messages_append(&queue, span) && queue.count == MESSAGE_BACKLOG);
    assert(messages_count((MessageSpan){queue.data, queue.size}) == MESSAGE_BACKLOG);
    // The event limit applies independently of byte capacity.
    uint8_t small[(MESSAGE_BACKLOG + 1) * 4];
    for (int i = 0; i <= MESSAGE_BACKLOG; ++i)
        memcpy(small + 4 * i, "\1\0\0t", 4);
    span = (MessageSpan){small, (MESSAGE_COUNT + 1) * 4};
    assert(messages_count(span) == MESSAGE_COUNT + 1 && messages_batch_count(span) == -1);
    assert(messages_count((MessageSpan){small, sizeof small}) == -1);
}
