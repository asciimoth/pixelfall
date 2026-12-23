#include "replica.h"
#include "binary.h"
#include "checkpoint.h"
#include "frame.h"

#include <stdlib.h>
#include <string.h>

enum { HEADER = 5, PAGE_ENTRIES = 64 };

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

// A page owns one reference per entry regardless of how many snapshots
// share it. A single score change only detaches the page containing it.
typedef struct ReplicaPage {
    size_t references, count, size;
    Entry *items[PAGE_ENTRIES];
} Page;

static Page *new_page(void) {
    Page *page = malloc(sizeof *page);
    if (page) {
        page->references = 1;
        page->size = page->count = 0;
    }
    return page;
}

static void drop(Page *page) {
    if (--page->references)
        return;
    for (size_t i = 0; i < page->count; ++i)
        release(page->items[i]);
    free(page);
}

// Snapshots move by value at commit. Never store a pointer into the
// snapshot itself across a move.
static Page *const *directory(const Replica *store) {
    return store->pages ? store->pages : &store->single;
}

void replica_close(Replica *store) {
    for (size_t i = 0; i < store->page_count; ++i)
        drop(directory(store)[i]);
    free(store->pages);
    *store = (Replica){0};
}

static Page **reserve(Replica *store, size_t count) {
    if (!store->pages && count <= 1)
        return &store->single;
    if (count <= store->capacity)
        return store->pages;
    // At most one page per record, bounded by REPLICA_BYTES.
    size_t capacity = store->capacity ? store->capacity * 2 : 4;
    if (capacity < count)
        capacity = count;
    if (capacity > SIZE_MAX / sizeof *store->pages)
        return NULL;
    Page **pages = realloc(store->pages, capacity * sizeof *pages);
    if (!pages)
        return NULL;
    if (!store->capacity && store->page_count) {
        pages[0] = store->single;
        store->single = NULL;
    }
    store->pages = pages;
    store->capacity = capacity;
    return pages;
}

// Reserve an optional slot for a page split before replacing any references.
static Page **copy_directory(Replica *dst, const Replica *src, bool extra) {
    Page **pages = reserve(dst, src->page_count + extra);
    if (!pages || dst == src)
        return pages;
    // Refresh a peer's baseline without touching reference counts on pages
    // already in place. The source holds every page across directory shifts.
    Page *const *from = directory(src);
    for (size_t i = 0; i < src->page_count; ++i) {
        if (i < dst->page_count) {
            if (pages[i] == from[i])
                continue;
            drop(pages[i]);
        }
        pages[i] = from[i];
        ++pages[i]->references;
    }
    for (size_t i = src->page_count; i < dst->page_count; ++i)
        drop(pages[i]);
    if (!src->page_count)
        dst->single = NULL;
    dst->page_count = src->page_count;
    dst->count = src->count;
    dst->size = src->size;
    return pages;
}

bool replica_copy(Replica *dst, const Replica *src) {
    return copy_directory(dst, src, false) != NULL;
}

typedef struct {
    size_t page, slot;
} Cursor;

static Entry *at(const Replica *store, Cursor pos) {
    if (!store || pos.page == store->page_count)
        return NULL;
    return directory(store)[pos.page]->items[pos.slot];
}

static void advance(const Replica *store, Cursor *pos) {
    if (++pos->slot == directory(store)[pos->page]->count) {
        ++pos->page;
        pos->slot = 0;
    }
}

static MessageSpan last_topic(const Page *page) {
    return page->items[page->count - 1]->topic;
}

// Return either the matching record or the insertion point in the first
// page whose last key covers the name. Appends go in the final page.
static Entry *find(const Replica *store, MessageSpan topic, Cursor *pos) {
    if (!store->page_count) {
        *pos = (Cursor){0};
        return NULL;
    }
    size_t lo = 0, hi = store->page_count - 1;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (messages_compare(last_topic(directory(store)[mid]), topic) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    pos->page = lo;
    Page *page = directory(store)[lo];
    lo = 0;
    hi = page->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int order = messages_compare(page->items[mid]->topic, topic);
        if (!order) {
            pos->slot = mid;
            return page->items[mid];
        }
        if (order < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    pos->slot = lo;
    return NULL;
}

ReplicaEntry *replica_lookup(const Replica *store, MessageSpan topic) {
    Cursor pos;
    return find(store, topic, &pos);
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
    if (value.size > SIZE_MAX - sizeof(Entry) - HEADER - topic.size)
        return NULL;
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

// Both pages are private. Transfer the upper half and its references,
// then adjust the insertion cursor to point into the correct half.
static Page *split_page(Replica *store, Cursor *pos, Page *right) {
    Page **pages = store->pages; // Space for at least two pages was reserved.
    Page *left = pages[pos->page];
    right->count = left->count / 2;
    left->count -= right->count;
    for (size_t i = 0; i < right->count; ++i) {
        right->items[i] = left->items[left->count + i];
        right->size += length(right->items[i]);
    }
    left->size -= right->size;
    size_t next = pos->page + 1;
    memmove(pages + next + 1, pages + next, (store->page_count - next) * sizeof *pages);
    pages[next] = right;
    ++store->page_count;
    if (pos->slot < left->count)
        return left;
    pos->page = next;
    pos->slot -= left->count;
    return right;
}

// Allocate everything before changing dst. On success the target page
// is private, with room for one insertion if requested.
static Page *prepare(Replica *dst, const Replica *base, Cursor *pos, bool insert) {
    Page *page = base->page_count ? directory(base)[pos->page] : NULL;
    bool grow = !page || (insert && page->count == PAGE_ENTRIES);
    bool detach = page && (base != dst || page->references > 1);
    if (!grow && !detach)
        return page;

    Page *copy = detach ? new_page() : NULL;
    Page *extra = grow ? new_page() : NULL;
    if ((detach && !copy) || (grow && !extra))
        goto fail;
    Page **pages = copy_directory(dst, base, grow);
    if (!pages)
        goto fail;
    if (!page) {
        pages[dst->page_count++] = extra;
        return extra;
    }
    if (copy) {
        copy->count = page->count;
        copy->size = page->size;
        for (size_t i = 0; i < page->count; ++i) {
            copy->items[i] = page->items[i];
            ++copy->items[i]->references;
        }
        drop(page);
        pages[pos->page] = copy;
        page = copy;
    }
    return extra ? split_page(dst, pos, extra) : page;
fail:
    free(extra);
    free(copy);
    return NULL;
}

ReplicaChange replica_set(Replica *dst, const Replica *base, MessageSpan topic, MessageSpan value) {
    if (!messages_topic(topic) || value.size > REPLICA_BYTES || (value.size && !value.data))
        return REPLICA_ERROR;
    if (!base)
        base = dst;
    Cursor pos;
    Entry *old = find(base, topic, &pos);
    if (equal_value(replica_value(old), value))
        return REPLICA_UNCHANGED;

    size_t remaining = base->size - (old ? length(old) : 0);
    Entry *item = NULL;
    if (value.size) {
        if (value.size > REPLICA_BYTES - remaining ||
            HEADER + topic.size > REPLICA_BYTES - remaining - value.size)
            return REPLICA_ERROR;
        item = create(topic, value);
        if (!item)
            return REPLICA_ERROR;
    }
    Page *page = prepare(dst, base, &pos, !old);
    if (!page) {
        if (item)
            release(item);
        return REPLICA_ERROR;
    }
    size_t i = pos.slot;
    if (old)
        page->size -= length(old);
    if (!item) {
        --dst->count;
        --page->count;
        memmove(page->items + i, page->items + i + 1, (page->count - i) * sizeof *page->items);
        if (!page->count) {
            drop(page);
            --dst->page_count;
            if (!dst->pages)
                dst->single = NULL;
            else
                memmove(dst->pages + pos.page, dst->pages + pos.page + 1,
                        (dst->page_count - pos.page) * sizeof *dst->pages);
        }
    } else {
        if (!old) {
            memmove(page->items + i + 1, page->items + i, (page->count - i) * sizeof *page->items);
            ++page->count;
            ++dst->count;
        }
        page->items[i] = item;
        page->size += length(item);
    }
    if (old)
        release(old);
    dst->size = remaining + (item ? length(item) : 0);
    return REPLICA_CHANGED;
}

uint64_t replica_digest(const Replica *store) {
    uint64_t hash = store->count;
    for (Cursor pos = {0}; pos.page < store->page_count; advance(store, &pos)) {
        // A recording checks every tick, even for large, rarely changed topics.
        Entry *item = at(store, pos);
        if (!item->hashed) {
            item->checksum = checkpoint_checksum(item->record, length(item));
            item->hashed = true;
        }
        hash = sim_mix(hash, item->checksum);
    }
    return hash;
}

size_t replica_write(const Replica *store, const Replica *base, uint8_t *data, size_t capacity) {
    Cursor i = {0}, j = {0};
    size_t used = 0;
    for (;;) {
        if (!i.slot && !j.slot && base) {
            while (i.page < store->page_count && j.page < base->page_count &&
                   directory(store)[i.page] == directory(base)[j.page]) {
                ++i.page;
                ++j.page;
            }
        }
        const Entry *item = at(store, i), *old = at(base, j);
        if (item == old) {
            if (!item)
                return used;
            advance(store, &i);
            advance(base, &j);
            continue;
        }
        int order = !old ? 1 : !item ? -1 : messages_compare(old->topic, item->topic);
        if (order < 0) {
            size_t size = HEADER + old->topic.size;
            if (size > capacity - used)
                return SIZE_MAX;
            write_name(data + used, old->topic, 0);
            used += size;
            advance(base, &j);
            continue;
        }
        advance(store, &i);
        if (!order) {
            advance(base, &j);
            if (equal_value(item->value, old->value))
                continue;
        }
        if (length(item) > capacity - used)
            return SIZE_MAX;
        memcpy(data + used, item->record, length(item));
        used += length(item);
    }
}

// Consume one owned reference on success. Never extend a shared page.
static bool append(Replica *dst, Entry *item) {
    if (length(item) > REPLICA_BYTES - dst->size)
        return false;
    Page *tail = dst->page_count ? directory(dst)[dst->page_count - 1] : NULL;
    if (!tail || tail->references > 1 || tail->count == PAGE_ENTRIES) {
        Page **pages = reserve(dst, dst->page_count + 1);
        if (!pages)
            return false;
        tail = new_page();
        if (!tail)
            return false;
        pages[dst->page_count++] = tail;
    }
    tail->items[tail->count++] = item;
    tail->size += length(item);
    ++dst->count;
    dst->size += length(item);
    return true;
}

// Copy the unchanged prefix before the next edit, or the entire remaining
// tail for an empty topic. Repack sparse pages so repeated small appends
// cannot leave the receiver with one page per topic.
static bool carry(Replica *dst, const Replica *base, Cursor *pos, MessageSpan topic) {
    while (base && pos->page < base->page_count) {
        Page *page = directory(base)[pos->page];
        if (!pos->slot && page->count >= PAGE_ENTRIES / 2 &&
            (!topic.size || messages_compare(last_topic(page), topic) < 0)) {
            Page **pages = reserve(dst, dst->page_count + 1);
            if (!pages || page->size > REPLICA_BYTES - dst->size)
                return false;
            pages[dst->page_count++] = page;
            ++page->references;
            dst->count += page->count;
            dst->size += page->size;
            ++pos->page;
            continue;
        }
        Entry *entry = page->items[pos->slot];
        if (topic.size && messages_compare(entry->topic, topic) >= 0)
            break;
        if (!append(dst, entry))
            return false;
        ++entry->references;
        advance(base, pos);
    }
    return true;
}

// Merge in order so replacing a full store can add a topic before the
// deletion that makes room for it. Reject duplicate keys and stale deletes.
bool replica_read(Replica *dst, const Replica *base, MessageSpan input) {
    Cursor pos = {0};
    MessageSpan last = {0};
    if (dst == base || dst->count || input.size > REPLICA_BYTES || (input.size && !input.data))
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
        if (!carry(dst, base, &pos, topic))
            goto fail;
        Entry *old = at(base, pos);
        if (old && !messages_compare(old->topic, topic))
            advance(base, &pos);
        else if (!size)
            goto fail;
        if (size) {
            if (!binary_valid(value))
                goto fail;
            Entry *item = create(topic, value);
            if (!item)
                goto fail;
            if (!append(dst, item)) {
                release(item);
                goto fail;
            }
        }
        size_t used = HEADER + name + size;
        input.data += used;
        input.size -= used;
    }
    if (!carry(dst, base, &pos, (MessageSpan){0}))
        goto fail;
    return true;
fail:
    replica_close(dst);
    return false;
}
