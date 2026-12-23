#ifndef PIXELFALL_MESSAGES_H
#define PIXELFALL_MESSAGES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    MESSAGE_TOPIC = UINT8_MAX,
    MESSAGE_HEADER = 3,
    MESSAGE_BYTES = 8192,
    MESSAGE_PAYLOAD = MESSAGE_BYTES - MESSAGE_HEADER - 1, // One-byte topic.
    MESSAGE_BACKLOG_BYTES = UINT16_MAX
};

// Borrow immutable bytes until the source buffer is reused.
typedef struct {
    const uint8_t *data;
    size_t size;
} MessageSpan;

// Map workers exchange arbitrary bytes. Peer messages carry one encoded value.
typedef enum { MESSAGE_RAW, MESSAGE_BINARY } MessageFormat;

typedef struct {
    MessageSpan topic, payload;
} MessageEvent;

// One sender's output per destination per tick, client view or worker batch.
// A backlog combines multiple such batches without changing event order.
typedef struct {
    size_t count, size;
    uint8_t data[MESSAGE_BYTES];
} Messages;

typedef struct {
    size_t count, size;
    uint8_t data[MESSAGE_BACKLOG_BYTES];
} MessageQueue;

// Lexicographic byte order for two valid spans.
static inline int messages_compare(MessageSpan a, MessageSpan b) {
    size_t size = a.size < b.size ? a.size : b.size;
    int order = size ? memcmp(a.data, b.data, size) : 0;
    return order ? order : (a.size > b.size) - (a.size < b.size);
}
// A nonempty name of at most MESSAGE_TOPIC bytes without NUL.
bool messages_topic(MessageSpan name);
// Copy the event or leave out intact on invalid input or insufficient space.
bool messages_push(Messages *out, MessageEvent event);
// Bit i selects out[i]. Invalid events, bits outside count or a full
// destination return false and leave every batch unchanged.
bool messages_broadcast(Messages out[], size_t count, unsigned recipients, MessageEvent event);
// Queue host-local input directly in the recording queue. False leaves it unchanged.
bool messages_push_local(MessageQueue *out, MessageEvent event);
// Consume one complete event. False on empty or malformed input.
bool messages_next(MessageSpan *input, MessageEvent *event);
// Validate a whole backlog. Return the event count, or -1 for invalid data.
int messages_count(MessageSpan input, MessageFormat format);
// Apply one sender's byte capacity. Return the count or -1.
int messages_batch_count(MessageSpan batch, MessageFormat format);
// Validate and append a single sender batch. False leaves the queue intact.
bool messages_append(MessageQueue *queue, MessageSpan batch, MessageFormat format);
// Append a locally built sender batch without reparsing it. Never use for
// network or replay input. False on overflow, leaving the queue intact.
bool messages_collect(MessageQueue *queue, const Messages *batch);

#endif
