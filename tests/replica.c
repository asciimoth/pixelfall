#include "replica.h"
#include "cbor.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define SPAN(literal) ((MessageSpan){(const uint8_t *)(literal), sizeof(literal) - 1})

static void deltas(void) {
    Replica base = {0}, current = {0}, peer = {0};
    MessageSpan a = SPAN("a"), b = SPAN("b"), c = SPAN("c"), d = SPAN("d");
    MessageSpan one = SPAN("\x01"), two = SPAN("\x02"), empty = SPAN("\x40");
    assert(replica_set(&base, d, empty));
    assert(replica_set(&base, b, two));
    assert(replica_set(&base, a, one));
    assert(replica_copy(&current, &base));
    assert(replica_set(&current, b, one));
    assert(replica_set(&current, a, (MessageSpan){0}));
    assert(replica_set(&current, c, two));
    assert(!messages_compare(replica_get(&base, a), one));
    assert(!replica_get(&current, a).size);
    assert(!messages_compare(replica_get(&base, b), two));
    uint8_t data[128];
    size_t n = replica_write(&current, &base, data, sizeof data);
    assert(n == 6 + 7 + 7);
    assert(replica_write(&current, &base, data, n - 1) == SIZE_MAX);
    assert(!replica_read(&peer, &base, (MessageSpan){data, n - 1}));
    assert(!peer.size && !peer.count && !peer.items);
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
    data[n - 1] = 0xff; // Invalid CBOR after valid records.
    assert(!replica_read(&current, NULL, (MessageSpan){data, n}));
    assert(!current.items);
    replica_close(&base);
    replica_close(&peer);
}

static void capacity(void) {
    Replica store = {0};
    size_t size = REPLICA_BYTES - 6;
    uint8_t *bytes = calloc(size, 1);
    assert(bytes);
    bytes[0] = 0x5a;
    for (int i = 0; i < 4; ++i)
        bytes[4 - i] = (size - 5) >> (8 * i);
    assert(cbor_valid((MessageSpan){bytes, size}));
    assert(replica_set(&store, SPAN("x"), (MessageSpan){bytes, size}));
    assert(store.size == REPLICA_BYTES);
    assert(!replica_set(&store, SPAN("y"), SPAN("\xf4")));
    assert(replica_get(&store, SPAN("x")).size == size);

    Replica peer = {0}, next = {0};
    assert(replica_copy(&peer, &store));
    // Even a valid record can overflow the receiver's merged snapshot.
    assert(!replica_read(&next, &peer, SPAN("\1\1\0\0\0y\xf4")));
    assert(!next.items && peer.size == REPLICA_BYTES);
    // A sorted delta can add a topic before shrinking the old value.
    assert(replica_set(&store, SPAN("x"), SPAN("\xf4")));
    assert(replica_set(&store, SPAN("a"), SPAN("\xf6")));
    size_t n = replica_write(&store, &peer, bytes, size);
    assert(n == 14 && replica_read(&next, &peer, (MessageSpan){bytes, n}));
    assert(replica_digest(&next) == replica_digest(&store));
    replica_close(&next);
    replica_close(&peer);
    replica_close(&store);
    free(bytes);
}

static void wire_values(void) {
    assert(cbor_valid(SPAN("\xa2\x40\xf6\x41x\x02")));
    assert(!cbor_valid(SPAN("\xa2\x41x\x01\x41x\x02")));
    assert(!cbor_valid(SPAN("\xa2\x41x\x01\x40\x02")));
    assert(!cbor_valid(SPAN("\x01\x02")));
    assert(!cbor_valid(SPAN("\x9a\xff\xff\xff\xff")));
    uint8_t nested[CBOR_DEPTH + 2];
    memset(nested, 0x81, sizeof nested);
    nested[sizeof nested - 1] = 0xf6;
    assert(!cbor_valid((MessageSpan){nested, sizeof nested}));
    assert(cbor_valid((MessageSpan){nested + 1, sizeof nested - 1}));
}

int main(void) {
    deltas();
    capacity();
    wire_values();
}
