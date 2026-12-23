#include "messages.h"
#include "binary.h"
#include "frame.h"
#include "work.h"

#include <string.h>

enum { HEADER = 3 };

bool messages_topic(MessageSpan name) {
    return name.size && name.size <= MESSAGE_TOPIC && name.data && !memchr(name.data, 0, name.size);
}

static bool valid(MessageEvent event) {
    return messages_topic(event.topic) && event.payload.size <= MESSAGE_PAYLOAD &&
           (!event.payload.size || event.payload.data);
}

static bool fits(size_t count, size_t size, MessageEvent event) {
    return count < MESSAGE_COUNT &&
           size <= MESSAGE_BYTES - HEADER - event.topic.size - event.payload.size;
}

static size_t write_event(uint8_t *p, MessageEvent event) {
    p[0] = event.topic.size;
    frame_put(p + 1, event.payload.size, 2);
    memcpy(p + HEADER, event.topic.data, event.topic.size);
    if (event.payload.size)
        memcpy(p + HEADER + event.topic.size, event.payload.data, event.payload.size);
    return HEADER + event.topic.size + event.payload.size;
}

static void push(Messages *out, MessageEvent event) {
    out->size += write_event(out->data + out->size, event);
    ++out->count;
}

bool messages_push(Messages *out, MessageEvent event) {
    if (!valid(event) || !fits(out->count, out->size, event))
        return false;
    push(out, event);
    return true;
}

bool messages_broadcast(Messages out[], size_t count, unsigned recipients, MessageEvent event) {
    if (!valid(event))
        return false;
    // Preflight the entire mask before writing. Each slot can occur only once.
    WorkSet remaining = recipients;
    while (remaining) {
        unsigned i = work_pop(&remaining);
        if (i >= count || !fits(out[i].count, out[i].size, event))
            return false;
    }
    if (!recipients)
        return true;
    // Frame once in the first destination and copy that record to the rest.
    remaining = recipients;
    Messages *first = &out[work_pop(&remaining)];
    size_t start = first->size;
    push(first, event);
    size_t bytes = first->size - start;
    while (remaining) {
        Messages *batch = &out[work_pop(&remaining)];
        memcpy(batch->data + batch->size, first->data + start, bytes);
        batch->size += bytes;
        ++batch->count;
    }
    return true;
}

bool messages_push_local(MessageQueue *out, MessageEvent event) {
    if (!valid(event) || !fits(out->count, out->size, event))
        return false;
    out->size += write_event(out->data + out->size, event);
    ++out->count;
    return true;
}

bool messages_next(MessageSpan *input, MessageEvent *event) {
    if (!input->data || input->size < HEADER)
        return false;
    size_t topic = input->data[0], payload = frame_get(input->data + 1, 2);
    size_t size = HEADER + topic + payload;
    if (size > input->size)
        return false;
    const uint8_t *p = input->data + HEADER;
    MessageEvent item = {{p, topic}, {p + topic, payload}};
    if (!valid(item))
        return false;
    *event = item;
    input->data += size;
    input->size -= size;
    return true;
}

int messages_count(MessageSpan input, MessageFormat format) {
    if (input.size > MESSAGE_BACKLOG_BYTES)
        return -1;
    int count = 0;
    MessageEvent event;
    while (input.size)
        if (++count > MESSAGE_BACKLOG || !messages_next(&input, &event) ||
            (format == MESSAGE_BINARY && !binary_valid(event.payload)))
            return -1;
    return count;
}

int messages_batch_count(MessageSpan batch, MessageFormat format) {
    if (batch.size > MESSAGE_BYTES)
        return -1;
    int count = messages_count(batch, format);
    return count > MESSAGE_COUNT ? -1 : count;
}

static bool append(MessageQueue *queue, MessageSpan batch, size_t count) {
    if (queue->count > MESSAGE_BACKLOG - count || queue->size > MESSAGE_BACKLOG_BYTES - batch.size)
        return false;
    if (batch.size)
        memcpy(queue->data + queue->size, batch.data, batch.size);
    queue->count += count;
    queue->size += batch.size;
    return true;
}

bool messages_append(MessageQueue *queue, MessageSpan batch, MessageFormat format) {
    int count = messages_batch_count(batch, format);
    return count >= 0 && append(queue, batch, count);
}

bool messages_collect(MessageQueue *queue, const Messages *batch) {
    return batch->count <= MESSAGE_COUNT && batch->size <= MESSAGE_BYTES &&
           append(queue, (MessageSpan){batch->data, batch->size}, batch->count);
}
