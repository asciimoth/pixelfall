#ifndef PIXELFALL_REPLICA_H
#define PIXELFALL_REPLICA_H

#include "messages.h"

// One bounded view can carry every topic. Allocate storage only as values arrive.
enum { REPLICA_BYTES = 24 * 1024 * 1024 };

typedef struct ReplicaEntry ReplicaEntry;
typedef struct ReplicaPage ReplicaPage;
typedef enum { REPLICA_ERROR, REPLICA_UNCHANGED, REPLICA_CHANGED } ReplicaChange;

// Zero-initialize. Snapshots share sorted pages and immutable entries with
// pending writes and per-connection baselines on the main thread.
typedef struct {
    ReplicaPage *single, **pages; // Use single until the directory grows.
    size_t page_count, capacity;  // Capacity counts heap slots only.
    size_t count, size;           // Live topics and full snapshot bytes.
} Replica;

void replica_close(Replica *store);
// Replace dst with a snapshot of src. False leaves dst intact.
bool replica_copy(Replica *dst, const Replica *src);
// Borrow until mutation. A missing topic returns an empty span.
MessageSpan replica_get(const Replica *store, MessageSpan topic);
// Borrow an immutable entry until mutation. NULL denotes a missing topic.
// A held reference keeps the entry and its value alive across snapshot changes.
ReplicaEntry *replica_lookup(const Replica *store, MessageSpan topic);
MessageSpan replica_value(const ReplicaEntry *entry);
// Replace a reference initialized to NULL. Pass NULL as entry to release it.
void replica_hold(ReplicaEntry **held, ReplicaEntry *entry);
// Set an encoded value or delete with an empty span. Compare against base (NULL
// for an in-place edit). Only REPLICA_CHANGED replaces dst with the edited snapshot.
// Invalid spans, a full store or allocation failure return REPLICA_ERROR.
ReplicaChange replica_set(Replica *dst, const Replica *base, MessageSpan topic, MessageSpan value);
// Hash the canonical records in topic order.
uint64_t replica_digest(const Replica *store);
// Write changes since base, or the whole store for NULL. Return SIZE_MAX
// if capacity is insufficient. A full snapshot occupies exactly store->size.
size_t replica_write(const Replica *store, const Replica *base, uint8_t *data, size_t capacity);
// Validate and merge a delta or full snapshot (NULL base). The destination
// must be empty and distinct from base. On failure both remain unchanged.
bool replica_read(Replica *dst, const Replica *base, MessageSpan input);

#endif
