#include "replica.h"
#include "binary.h"
#include "checkpoint.h"
#include "frame.h"

#include <stdlib.h>
#include <string.h>

enum { HEADER = 5 };

typedef struct ReplicaEntry {
    size_t references;
    uint64_t checksum;
    bool hashed;
    MessageSpan topic, value;
    uint8_t record[];
} Entry;

static size_t length(const Entry *entry) {
    return HEADER + entry->topic.size + entry->value.size;
}

static void release(Entry *entry) {
    if (!--entry->references)
        free(entry);
}

void replica_close(Replica *store) {
    for (size_t i = 0; i < store->count; ++i)
        release(store->items[i]);
    free(store->items);
    *store = (Replica){0};
}

static bool reserve(Replica *store, size_t count) {
    if (count <= store->capacity)
        return true;
    size_t capacity = store->capacity ? store->capacity * 2 : 8;
    if (capacity < count)
        capacity = count;
    if (capacity > SIZE_MAX / sizeof *store->items)
        return false;
    Entry **items = realloc(store->items, capacity * sizeof *items);
    if (!items)
        return false;
    store->items = items;
    store->capacity = capacity;
    return true;
}

bool replica_copy(Replica *dst, const Replica *src) {
    if (dst == src)
        return true;
    if (!reserve(dst, src->count))
        return false;
    // Consecutive views usually share most entries at the same sorted index.
    // Leave their references untouched when refreshing the peer's baseline.
    size_t common = dst->count < src->count ? dst->count : src->count;
    for (size_t i = 0; i < common; ++i)
        if (dst->items[i] != src->items[i])
            replica_hold(&dst->items[i], src->items[i]);
    for (size_t i = common; i < dst->count; ++i)
        release(dst->items[i]);
    for (size_t i = common; i < src->count; ++i) {
        dst->items[i] = src->items[i];
        ++dst->items[i]->references;
    }
    dst->count = src->count;
    dst->size = src->size;
    return true;
}

static size_t find(const Replica *store, MessageSpan topic) {
    size_t lo = 0, hi = store->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (messages_compare(store->items[mid]->topic, topic) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static Entry *match(const Replica *store, size_t i, MessageSpan topic) {
    if (i == store->count || messages_compare(store->items[i]->topic, topic))
        return NULL;
    return store->items[i];
}

ReplicaEntry *replica_lookup(const Replica *store, MessageSpan topic) {
    return match(store, find(store, topic), topic);
}

MessageSpan replica_value(const ReplicaEntry *entry) {
    return entry ? entry->value : (MessageSpan){0};
}

MessageSpan replica_get(const Replica *store, MessageSpan topic) {
    return replica_value(replica_lookup(store, topic));
}

void replica_hold(ReplicaEntry **held, ReplicaEntry *entry) {
    if (entry)
        ++entry->references;
    if (*held)
        release(*held);
    *held = entry;
}

static void write_name(uint8_t *p, MessageSpan topic, size_t size) {
    p[0] = topic.size;
    frame_put(p + 1, size, 4);
    memcpy(p + HEADER, topic.data, topic.size);
}

static Entry *create(MessageSpan topic, MessageSpan value) {
    Entry *item = malloc(sizeof *item + HEADER + topic.size + value.size);
    if (!item)
        return NULL;
    item->references = 1;
    item->hashed = false;
    write_name(item->record, topic, value.size);
    memcpy(item->record + HEADER + topic.size, value.data, value.size);
    item->topic = (MessageSpan){item->record + HEADER, topic.size};
    item->value = (MessageSpan){item->topic.data + topic.size, value.size};
    return item;
}

static bool equal_value(MessageSpan a, MessageSpan b) {
    return a.size == b.size && (!a.size || !memcmp(a.data, b.data, a.size));
}

ReplicaChange replica_set(Replica *dst, const Replica *base, MessageSpan topic, MessageSpan value) {
    if (!messages_topic(topic) || value.size > REPLICA_BYTES || (value.size && !value.data))
        return REPLICA_ERROR;
    if (!base)
        base = dst;
    size_t i = find(base, topic);
    Entry *old = match(base, i, topic);
    if (equal_value(replica_value(old), value))
        return REPLICA_UNCHANGED;

    size_t remaining = base->size - (old ? length(old) : 0);
    Entry *item = NULL;
    if (value.size) {
        if (HEADER + topic.size + value.size > REPLICA_BYTES - remaining)
            return REPLICA_ERROR;
        item = create(topic, value);
        if (!item)
            return REPLICA_ERROR;
    }
    // Copy only on the first real edit. The sorted position and old entry
    // survive the copy, so even a large replacement needs just one comparison.
    if ((!old && !reserve(dst, base->count + 1)) || !replica_copy(dst, base)) {
        if (item)
            release(item);
        return REPLICA_ERROR;
    }
    if (!item) {
        --dst->count;
        memmove(dst->items + i, dst->items + i + 1, (dst->count - i) * sizeof *dst->items);
    } else {
        if (!old) {
            memmove(dst->items + i + 1, dst->items + i, (dst->count - i) * sizeof *dst->items);
            ++dst->count;
        }
        dst->items[i] = item;
    }
    if (old)
        release(old);
    dst->size = remaining + (item ? length(item) : 0);
    return REPLICA_CHANGED;
}

uint64_t replica_digest(const Replica *store) {
    uint64_t hash = store->count;
    for (size_t i = 0; i < store->count; ++i) {
        // A recording checks every tick, even for large, rarely changed topics.
        Entry *item = store->items[i];
        if (!item->hashed) {
            item->checksum = checkpoint_checksum(item->record, length(item));
            item->hashed = true;
        }
        hash = sim_mix(hash, item->checksum);
    }
    return hash;
}

size_t replica_write(const Replica *store, const Replica *base, uint8_t *data, size_t capacity) {
    size_t i = 0, j = 0, used = 0;
    size_t base_count = base ? base->count : 0;
    while (i < store->count || j < base_count) {
        const Entry *item = i < store->count ? store->items[i] : NULL;
        const Entry *old = j < base_count ? base->items[j] : NULL;
        // Skip runs of shared immutable entries. An insertion or deletion
        // can shift the two indices, so bound the run by both remaining tails.
        if (item == old) {
            size_t limit = store->count - i;
            if (limit > base_count - j)
                limit = base_count - j;
            size_t n = 1;
            while (n < limit && store->items[i + n] == base->items[j + n])
                ++n;
            i += n;
            j += n;
            continue;
        }
        int order = !old ? 1 : !item ? -1 : messages_compare(old->topic, item->topic);
        if (order < 0) {
            size_t size = HEADER + old->topic.size;
            if (size > capacity - used)
                return SIZE_MAX;
            write_name(data + used, old->topic, 0);
            used += size;
            ++j;
            continue;
        }
        ++i;
        if (!order) {
            ++j;
            if (equal_value(item->value, old->value))
                continue;
        }
        if (length(item) > capacity - used)
            return SIZE_MAX;
        memcpy(data + used, item->record, length(item));
        used += length(item);
    }
    return used;
}

static bool append(Replica *dst, Entry *item) {
    if (length(item) > REPLICA_BYTES - dst->size || !reserve(dst, dst->count + 1))
        return false;
    dst->items[dst->count++] = item;
    dst->size += length(item);
    ++item->references;
    return true;
}

// Merge in order so replacing a full store can add a topic before the
// deletion that makes room for it. Reject duplicate keys and stale deletes.
bool replica_read(Replica *dst, const Replica *base, MessageSpan input) {
    size_t i = 0;
    MessageSpan last = {0};
    if (input.size > REPLICA_BYTES)
        return false;
    while (input.size) {
        if (input.size < HEADER)
            goto fail;
        size_t name = input.data[0], size = frame_get(input.data + 1, 4);
        if (HEADER + name > input.size || size > input.size - HEADER - name)
            goto fail;
        MessageSpan topic = {input.data + HEADER, name};
        MessageSpan value = {topic.data + name, size};
        if (!messages_topic(topic) || messages_compare(last, topic) >= 0)
            goto fail;
        last = topic;
        while (base && i < base->count && messages_compare(base->items[i]->topic, topic) < 0)
            if (!append(dst, base->items[i++]))
                goto fail;
        if (base && match(base, i, topic))
            ++i;
        else if (!size)
            goto fail;
        if (size) {
            if (!binary_valid(value))
                goto fail;
            Entry *item = create(topic, value);
            if (!item)
                goto fail;
            bool ok = append(dst, item);
            release(item);
            if (!ok)
                goto fail;
        }
        size_t used = HEADER + name + size;
        input.data += used;
        input.size -= used;
    }
    while (base && i < base->count)
        if (!append(dst, base->items[i++]))
            goto fail;
    return true;
fail:
    replica_close(dst);
    return false;
}
