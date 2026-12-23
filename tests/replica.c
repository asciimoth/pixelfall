#include "replica.h"
#include "binary.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define SPAN(literal) ((MessageSpan){(const uint8_t *)(literal), sizeof(literal) - 1})

static void deltas(void) {
    Replica base = {0}, current = {0}, peer = {0};
    MessageSpan a = SPAN("a"), b = SPAN("b"), c = SPAN("c"), d = SPAN("d");
    MessageSpan one = SPAN("\x01"), two = SPAN("\x02"), empty = SPAN("\xa0");
    assert(replica_set(&base, NULL, d, empty) == REPLICA_CHANGED);
    assert(replica_set(&base, NULL, b, two) == REPLICA_CHANGED);
    assert(replica_set(&base, NULL, a, one) == REPLICA_CHANGED);
    assert(replica_set(&current, &base, b, two) == REPLICA_UNCHANGED);
    assert(replica_set(&current, &base, c, (MessageSpan){0}) == REPLICA_UNCHANGED);
    assert(!current.single && !current.pages && !current.count && !current.size);
    assert(replica_set(&current, &base, b, one) == REPLICA_CHANGED);
    assert(replica_set(&current, NULL, b, one) == REPLICA_UNCHANGED);
    assert(replica_set(&current, NULL, a, (MessageSpan){0}) == REPLICA_CHANGED);
    assert(replica_set(&current, NULL, c, two) == REPLICA_CHANGED);
    assert(!messages_compare(replica_get(&base, a), one));
    assert(!replica_get(&current, a).size);
    assert(!messages_compare(replica_get(&base, b), two));
    uint8_t data[128];
    size_t n = replica_write(&current, &base, data, sizeof data);
    assert(n == 6 + 7 + 7);
    assert(replica_write(&current, &base, data, n - 1) == SIZE_MAX);
    uint64_t digest = replica_digest(&base);
    assert(!replica_read(&base, &base, (MessageSpan){data, n}));
    assert(!replica_read(&base, NULL, (MessageSpan){0}));
    assert(!replica_read(&peer, &base, (MessageSpan){NULL, n}));
    assert(replica_digest(&base) == digest);
    assert(!replica_read(&peer, &base, (MessageSpan){data, n - 1}));
    assert(!peer.size && !peer.count && !peer.single && !peer.pages);
    assert(!replica_read(&peer, NULL, (MessageSpan){data, n})); // Delete in a full snapshot.
    assert(replica_read(&peer, &base, (MessageSpan){data, n}));
    assert(replica_digest(&peer) == replica_digest(&current));
    assert(!replica_write(&peer, &current, data, sizeof data));
    replica_close(&base);
    replica_close(&current);
    assert(!messages_compare(replica_get(&peer, d), empty));

    n = replica_write(&peer, NULL, data, sizeof data);
    assert(n == peer.size && replica_read(&base, NULL, (MessageSpan){data, n}));
    assert(replica_digest(&base) == replica_digest(&peer));
    data[12] = 'b'; // Duplicate key.
    assert(!replica_read(&current, NULL, (MessageSpan){data, n}));
    data[12] = 'a'; // Out of order.
    assert(!replica_read(&current, NULL, (MessageSpan){data, n}));
    data[12] = 'c';
    data[n - 1] = 0xff; // Invalid binary after valid records.
    assert(!replica_read(&current, NULL, (MessageSpan){data, n}));
    assert(!current.single && !current.pages);
    replica_close(&base);
    replica_close(&peer);
}

// A peer can skip multiple ticks. One entry is shared, one changed back
// to its original bytes, and one was deleted at the end of the index.
static void skipped_views(void) {
    Replica base = {0}, current = {0}, peer = {0};
    MessageSpan a = SPAN("a"), b = SPAN("b"), c = SPAN("c"), d = SPAN("d");
    MessageSpan one = SPAN("\x01"), two = SPAN("\x02");
    assert(replica_set(&base, NULL, b, one) == REPLICA_CHANGED);
    assert(replica_set(&base, NULL, c, one) == REPLICA_CHANGED);
    assert(replica_set(&base, NULL, d, one) == REPLICA_CHANGED);
    assert(replica_set(&current, &base, a, two) == REPLICA_CHANGED);
    assert(replica_set(&current, NULL, c, two) == REPLICA_CHANGED);
    assert(replica_set(&current, NULL, c, one) == REPLICA_CHANGED);
    assert(replica_set(&current, NULL, d, (MessageSpan){0}) == REPLICA_CHANGED);
    assert(replica_lookup(&current, b) == replica_lookup(&base, b));
    assert(replica_lookup(&current, c) != replica_lookup(&base, c));

    MessageSpan expected = SPAN("\1\1\0\0\0a\2\1\0\0\0\0d");
    uint8_t bytes[32];
    size_t n = replica_write(&current, &base, bytes, sizeof bytes);
    assert(n == expected.size && !memcmp(bytes, expected.data, n));
    assert(replica_read(&peer, &base, (MessageSpan){bytes, n}));
    assert(replica_digest(&peer) == replica_digest(&current));
    replica_close(&peer);
    replica_close(&current);
    replica_close(&base);
}

// An insertion shifts a run of shared entries. A deletion realigns the
// indices before the final run, which ends at just one of the two tails.
static void shared_runs(void) {
    Replica base = {0}, current = {0};
    MessageSpan one = SPAN("\x01");
    for (uint8_t name = 'b'; name <= 'h'; ++name)
        assert(replica_set(&base, NULL, (MessageSpan){&name, 1}, one) == REPLICA_CHANGED);
    assert(replica_set(&current, &base, SPAN("a"), one) == REPLICA_CHANGED);
    assert(replica_set(&current, NULL, SPAN("e"), (MessageSpan){0}) == REPLICA_CHANGED);
    assert(replica_set(&current, NULL, SPAN("i"), one) == REPLICA_CHANGED);
    const Replica *views[] = {&base, &current};
    for (int i = 0; i < 2; ++i) {
        const Replica *from = views[i], *to = views[1 - i];
        Replica copy = {0};
        uint8_t data[20];
        size_t n = replica_write(to, from, data, sizeof data);
        assert(n == (i ? 19 : 20));
        assert(replica_read(&copy, from, (MessageSpan){data, n}));
        assert(replica_digest(&copy) == replica_digest(to));
        assert(replica_write(to, from, data, n - 1) == SIZE_MAX);
        replica_close(&copy);
    }
    replica_close(&current);
    replica_close(&base);
}

// Refresh a peer's baseline as insertions and deletions shift shared entries.
static void refresh(void) {
    Replica host = {0}, peer = {0};
    MessageSpan a = SPAN("a"), b = SPAN("b"), c = SPAN("c");
    MessageSpan one = SPAN("\x01"), two = SPAN("\x02");
    assert(replica_set(&host, NULL, a, one) == REPLICA_CHANGED);
    assert(replica_set(&host, NULL, c, one) == REPLICA_CHANGED);
    assert(replica_copy(&peer, &host));
    assert(replica_set(&host, NULL, b, two) == REPLICA_CHANGED);
    assert(replica_copy(&peer, &host));
    assert(replica_digest(&peer) == replica_digest(&host));
    assert(replica_set(&host, NULL, c, two) == REPLICA_CHANGED);
    assert(replica_copy(&peer, &host));
    assert(replica_set(&host, NULL, a, (MessageSpan){0}) == REPLICA_CHANGED);
    assert(replica_copy(&peer, &host));
    replica_close(&host);
    assert(peer.count == 2 && !replica_get(&peer, a).size);
    assert(!messages_compare(replica_get(&peer, b), two));
    assert(!messages_compare(replica_get(&peer, c), two));
    assert(replica_copy(&peer, &host) && !peer.count && !peer.size);
    replica_close(&peer);
}

// Build the same index with different page boundaries on the host and
// client. Split a shared page, remove entire pages and change a later value.
static void paged_views(void) {
    enum { COUNT = 512, WIDTH = 8 };
    uint8_t records[COUNT][WIDTH], data[sizeof records + 16];
    Replica host = {0}, base = {0}, client = {0}, next = {0};
    for (int i = 0; i < COUNT; ++i) {
        uint8_t record[] = {2, 1, 0, 0, 0, 1 + i / 128, 1 + i % 128, i % 128};
        memcpy(records[i], record, WIDTH);
        assert(replica_set(&host, NULL, (MessageSpan){record + 5, 2},
                           (MessageSpan){record + 7, 1}) == REPLICA_CHANGED);
    }
    assert(replica_write(&host, NULL, data, sizeof data) == sizeof records);
    assert(!memcmp(data, records, sizeof records));
    assert(replica_copy(&base, &host));
    assert(replica_read(&client, NULL, (MessageSpan){data, sizeof records}));
    uint64_t digest = replica_digest(&base);
    assert(digest == replica_digest(&client));

    ReplicaEntry *held = NULL;
    replica_hold(&held, replica_lookup(&host, SPAN("\2\1")));
    assert(replica_set(&host, NULL, SPAN("z"), SPAN("\xa1!")) == REPLICA_CHANGED);
    assert(host.pages[0] == base.pages[0]);
    for (int i = 128; i < 256; ++i)
        assert(replica_set(&host, NULL, (MessageSpan){records[i] + 5, 2}, (MessageSpan){0}) ==
               REPLICA_CHANGED);
    assert(replica_set(&host, NULL, SPAN("\4\1"), SPAN("\x7f")) == REPLICA_CHANGED);
    assert(replica_digest(&base) == digest);
    size_t n = replica_write(&host, &base, data, sizeof data);
    assert(n == 128 * 7 + WIDTH + 8);
    assert(!replica_read(&next, &client, (MessageSpan){data, n - 1}));
    assert(!next.count && !next.single && !next.pages && replica_digest(&client) == digest);
    assert(replica_read(&next, &client, (MessageSpan){data, n}));
    assert(next.pages[0] == client.pages[0]);
    // Insert before the first key of a full, shared page. The second
    // snapshot must keep its original directory and records.
    assert(replica_set(&client, NULL, SPAN("\1"), SPAN("\1")) == REPLICA_CHANGED);
    assert(client.count == COUNT + 1 && !replica_get(&next, SPAN("\1")).size);
    assert(!messages_compare(replica_get(&client, SPAN("\1")), SPAN("\1")));
    assert(replica_copy(&base, &host) && replica_digest(&base) == replica_digest(&host));
    replica_close(&client);
    replica_close(&base);
    assert(!messages_compare(replica_value(held), SPAN("\0")));
    replica_hold(&held, NULL);
    assert(next.count == COUNT - 127 && next.size == host.size);
    assert(replica_digest(&next) == replica_digest(&host));
    assert(!replica_write(&next, &host, NULL, 0));
    assert(!replica_get(&next, SPAN("\2\1")).size);
    assert(!messages_compare(replica_get(&next, SPAN("\4\1")), SPAN("\x7f")));
    assert(!messages_compare(replica_get(&next, SPAN("z")), SPAN("\xa1!")));
    replica_close(&next);
    replica_close(&host);
}

static void capacity(void) {
    Replica store = {0};
    size_t size = REPLICA_BYTES - 6;
    uint8_t *bytes = calloc(size, 1);
    assert(bytes);
    assert(binary_header(bytes, BINARY_BYTES, size - 5) == 5);
    assert(binary_valid((MessageSpan){bytes, size}));
    assert(replica_set(&store, NULL, SPAN("x"), (MessageSpan){bytes, size}) == REPLICA_CHANGED);
    assert(store.size == REPLICA_BYTES);
    assert(replica_set(&store, NULL, SPAN("y"), SPAN("\xf4")) == REPLICA_ERROR);
    assert(replica_get(&store, SPAN("x")).size == size);

    Replica peer = {0}, next = {0};
    assert(replica_set(&peer, &store, SPAN("y"), SPAN("\xf4")) == REPLICA_ERROR);
    assert(!peer.single && !peer.pages && !peer.size);
    assert(replica_copy(&peer, &store));
    // Even a valid record can overflow the receiver's merged snapshot.
    assert(!replica_read(&next, &peer, SPAN("\1\1\0\0\0y\xf4")));
    assert(!next.single && !next.pages && peer.size == REPLICA_BYTES);
    // A sorted delta can add a topic before shrinking the old value.
    assert(replica_set(&store, NULL, SPAN("x"), SPAN("\xf4")) == REPLICA_CHANGED);
    assert(replica_set(&store, NULL, SPAN("a"), SPAN("\xf6")) == REPLICA_CHANGED);
    size_t n = replica_write(&store, &peer, bytes, size);
    assert(n == 14 && replica_read(&next, &peer, (MessageSpan){bytes, n}));
    assert(replica_digest(&next) == replica_digest(&store));
    replica_close(&next);
    replica_close(&peer);
    replica_close(&store);
    free(bytes);
}

int main(void) {
    deltas();
    skipped_views();
    shared_runs();
    refresh();
    paged_views();
    capacity();
}
