#include "messages.h"
#include "frame.h"

#include <string.h>

enum { HEADER = 3 };

bool messages_valid(MessageEvent event) {
    return event.topic.size && event.topic.size <= MESSAGE_TOPIC && event.topic.data &&
           !memchr(event.topic.data, 0, event.topic.size) &&
           event.payload.size <= MESSAGE_PAYLOAD && (!event.payload.size || event.payload.data);
}

bool messages_fits(const Messages *out, MessageEvent event) {
    return messages_valid(event) && out->count < MESSAGE_COUNT &&
           out->size <= MESSAGE_BYTES - HEADER - event.topic.size - event.payload.size;
}

bool messages_push(Messages *out, MessageEvent event) {
    if (!messages_fits(out, event))
        return false;
    uint8_t *p = out->data + out->size;
    p[0] = event.topic.size;
    frame_put(p + 1, event.payload.size, 2);
    memcpy(p + HEADER, event.topic.data, event.topic.size);
    if (event.payload.size)
        memcpy(p + HEADER + event.topic.size, event.payload.data, event.payload.size);
    out->size += HEADER + event.topic.size + event.payload.size;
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
    if (!messages_valid(item))
        return false;
    *event = item;
    input->data += size;
    input->size -= size;
    return true;
}

int messages_count(MessageSpan input) {
    if (input.size > MESSAGE_BACKLOG_BYTES)
        return -1;
    int count = 0;
    MessageEvent event;
    while (input.size)
        if (++count > MESSAGE_BACKLOG || !messages_next(&input, &event))
            return -1;
    return count;
}

int messages_batch_count(MessageSpan batch) {
    if (batch.size > MESSAGE_BYTES)
        return -1;
    int count = messages_count(batch);
    return count > MESSAGE_COUNT ? -1 : count;
}

bool messages_append(MessageQueue *queue, MessageSpan batch) {
    int count = messages_batch_count(batch);
    if (count < 0 || queue->count > (size_t)(MESSAGE_BACKLOG - count) ||
        queue->size > MESSAGE_BACKLOG_BYTES - batch.size)
        return false;
    if (batch.size)
        memcpy(queue->data + queue->size, batch.data, batch.size);
    queue->count += count;
    queue->size += batch.size;
    return true;
}
