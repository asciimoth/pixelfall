#include "game_data.h"
#include "game_messages.h"
#include "replica.h"

#include <lauxlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// Keep the source value on the stack. Include ordinary Lua garbage collection,
// but exclude construction of the workload and all socket and compression costs.
static bool measure(lua_State *L, const char *name, const char *source, int runs) {
    if (runs <= 0)
        return false;
    lua_settop(L, 0);
    lua_pushstring(L, name);
    if (luaL_dostring(L, source)) {
        fprintf(stderr, "%s\n", lua_tostring(L, -1));
        return false;
    }
    GameDataBuffer scratch;
    MessageEvent event = game_messages_event(L, 1, &scratch);
    Messages batch = {0};
    MessageQueue queue = {0};
    if (!messages_push(&batch, event))
        return false;
    lua_pop(L, 1);
    MessageSpan input = {batch.data, batch.size}, copy = input;
    if (!messages_next(&copy, &event))
        return false;
    MessageSpan topic = game_messages_topic(L, 1);
    // Check the round trip once, outside the timed loops.
    game_data_decode(L, event.payload);
    MessageSpan round_trip = game_data_encode_into(L, 3, MESSAGE_PAYLOAD, &scratch);
    if (messages_compare(round_trip, event.payload))
        return false;
    lua_pop(L, 2);
    clock_t start = clock();
    for (int i = 0; i < runs; ++i) {
        game_data_encode_into(L, 2, MESSAGE_PAYLOAD, &scratch);
        lua_pop(L, 1);
    }
    clock_t encoded = clock();
    for (int i = 0; i < runs; ++i)
        if (messages_batch_count(input, MESSAGE_BINARY) != 1)
            return false;
    clock_t checked = clock();
    for (int i = 0; i < runs; ++i) {
        game_data_decode(L, event.payload);
        lua_pop(L, 1);
    }
    clock_t decoded = clock();
    for (int i = 0; i < runs; ++i) {
        batch.count = batch.size = 0;
        if (!messages_push(&batch, game_messages_event(L, 1, &scratch)))
            return false;
        lua_pop(L, 1);
        MessageSpan bytes = {batch.data, batch.size};
        MessageEvent received;
        if (messages_batch_count(bytes, MESSAGE_BINARY) != 1 || !messages_next(&bytes, &received))
            return false;
        game_data_decode(L, received.payload);
        lua_pop(L, 1);
    }
    clock_t sent = clock();
    uint8_t data[MESSAGE_BYTES];
    for (int i = 0; i < runs; ++i) {
        Replica host = {0}, peer = {0};
        MessageSpan value = game_data_encode_into(L, 2, REPLICA_BYTES, &scratch);
        bool ok = replica_set(&host, NULL, topic, value) == REPLICA_CHANGED;
        lua_pop(L, 1);
        if (ok) {
            size_t size = replica_write(&host, NULL, data, sizeof data);
            ok = size <= sizeof data && replica_read(&peer, NULL, (MessageSpan){data, size});
        }
        if (ok) {
            game_data_decode(L, replica_get(&peer, topic));
            lua_pop(L, 1);
        }
        replica_close(&peer);
        replica_close(&host);
        if (!ok)
            return false;
    }
    clock_t replicated = clock();
    // Collect the already encoded host batch for one peer, as on a skipped view.
    for (int i = 0; i < runs; ++i) {
        queue.size = queue.count = 0;
        if (!messages_collect(&queue, &batch))
            return false;
    }
    clock_t end = clock();
    if (queue.count != batch.count || queue.size != batch.size ||
        memcmp(queue.data, batch.data, batch.size))
        return false;
    double scale = 1e9 / CLOCKS_PER_SEC / runs;
    printf("%-12s %5zu %9.1f %9.1f %9.1f %9.1f %9.1f %9.1f\n", name, event.payload.size,
           (encoded - start) * scale, (checked - encoded) * scale, (decoded - checked) * scale,
           (sent - decoded) * scale, (replicated - sent) * scale, (end - replicated) * scale);
    return true;
}

int main(void) {
    lua_State *L = luaL_newstate();
    if (!L)
        return EXIT_FAILURE;
    lua_newtable(L);
    game_data_register(L);
    lua_pop(L, 1);
    puts("value        bytes    encode     check    decode   message   replica   collect  (ns/op)");
    bool ok =
        measure(L, "score", "return 100", 300000) &&
        measure(L, "ping", "return '123456'", 300000) &&
        measure(L, "hello", "return {ready=true}", 150000) &&
        measure(L, "damage", "return {points=42,ticks=120,x=-320,y=512}", 100000) &&
        measure(L, "positions", "local a={} for i=1,128 do a[i]=i*7-400 end return a", 10000) &&
        measure(L, "wide", "local a={} for i=1,128 do a[i]=i*1024-81920 end return a", 10000) &&
        measure(L, "fractions", "local a={} for i=1,128 do a[i]=i+0.25 end return a", 10000) &&
        measure(L, "dense", "local a={} for i=1,4093 do a[i]=i%128 end return a", 350) &&
        measure(L, "fields", "local t={} for i=1,16 do t['key'..i]=i end return t", 30000) &&
        measure(L, "scores", "local t={} for i=1,256 do t['slot'..i]=i end return t", 1500) &&
        measure(L, "roster", "local t={} for i=1,513 do t['k'..i]=i end return t", 700) &&
        measure(L, "history",
                "local a={} for i=1,24 do a[i]={slot=i%5,text='Hello world'} end return a", 5000);
    lua_close(L);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
