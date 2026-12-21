#include "game_play.h"
#include "frontier.h"
#include "map_worker.h"

#include <assert.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

static void check(Game *game, const char *code) {
    int status = luaL_dostring(game->lua, code);
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(game->lua, -1));
    assert(!status);
}

static Session *start(Game *game, const char *extra) {
    Session *s = calloc(1, sizeof *s);
    assert(s && game_load("tests/messaging", GAME_HOST, game));
    if (extra)
        check(game, extra);
    assert(game_start_world(game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game->textures));
    game_play_attach(game, s);
    return s;
}

static void close_game(Session *s, Game *game) {
    session_close(s);
    game_close(game);
    free(s);
}

static void request(Session *s, int slot) {
    uint8_t data[] = {3, 3, 0, 'a', 's', 'k', 'x', 0, '0' + slot, 5, 0, 0, 'e', 'm', 'p', 't', 'y'};
    s->members |= 1u << slot;
    assert(messages_append(&s->script_state->incoming[slot], (MessageSpan){data, sizeof data}));
}

static void seek(FILE *file, long offset) {
    int result = fseek(file, offset, SEEK_SET);
    assert(!result);
}

static void replace_byte(FILE *file, long offset, int value, long start) {
    seek(file, offset);
    int result = fputc(value, file);
    assert(result == value);
    seek(file, start);
}

// Every rejection must precede even the startup callback.
static void corrupt(Game *game, Session *s, FILE *file, long offset, int value) {
    long start = ftell(file);
    assert(start > 0);
    seek(file, offset);
    int saved = fgetc(file);
    assert(saved != EOF && saved != value);
    replace_byte(file, offset, value, start);
    bool done;
    assert(!session_load(s, file, &done) && !done && !s->verified && s->members == 1);
    check(game, "assert(history=='')");
    replace_byte(file, offset, saved, start);
}

static void replay(bool signed_world) {
    FILE *file = tmpfile();
    assert(file);
    for (int pass = 0; pass < 2; ++pass) {
        Game game = {0};
        Session *s = start(&game, NULL);
        if (!pass && signed_world)
            assert(frontier_open(s));
        assert(session_header(s, file, !pass));
        game_play_attach(&game, s);
        if (!pass) {
            request(s, 2);
            request(s, 1);
        } else {
            long mask = ftell(file) + 1 + 9 + 8 + (signed_world ? 8 : 0) + 1;
            corrupt(&game, s, file, mask, 1);      // Host cannot submit a client request.
            corrupt(&game, s, file, mask, 8);      // Absent slot.
            corrupt(&game, s, file, mask + 1, 16); // Truncated final event.
            corrupt(&game, s, file, mask + 3, 0);  // Empty topic.
        }
        bool done;
        for (int tick = 1; tick <= 6; ++tick) {
            if (pass)
                assert(session_load(s, file, &done) && !done);
            else {
                s->poll_map = signed_world && tick <= 3;
                assert(session_record(s, file));
            }
            if (tick == 1) {
                check(&game, "assert(history=='+0+1+2origin1ask1empty2ask2empty', history)");
                assert(s->script_state->outgoing[1].count == 2 && map_worker_pending(s->world.map));
            }
            if (tick == 2 && !signed_world)
                assert(map_worker_inbox(s->world.map)->count == 4);
        }
        check(&game,
              "assert(history=='+0+1+2origin1ask1empty2ask2emptyechoa\\0btilea\\0bidle', history)");
        assert(!s->script_state->replica.size && s->script_state->size == 6 &&
               !memcmp(s->script_state->bytes,
                       "x\0"
                       "1x\0"
                       "2",
                       6));
        if (!pass) {
            assert(session_finish(file));
            rewind(file);
        } else
            assert(session_load(s, file, &done) && done);
        close_game(s, &game);
    }
    fclose(file);
}

// The starting terrain can emit events before any host tick has been sealed.
// Changing just those events must invalidate playback before Lua sees them.
static void startup_mismatch(void) {
    FILE *file = tmpfile();
    Game game = {0};
    Session *s = start(&game, NULL);
    MessageQueue *inbox = map_worker_inbox(s->world.map);
    assert(file && inbox->count == 1 && inbox->size == 9);
    inbox->data[3] = 'O';
    assert(session_header(s, file, true) && session_record(s, file) && session_finish(file));
    close_game(s, &game);
    rewind(file);
    s = start(&game, NULL);
    assert(!session_header(s, file, false));
    check(&game, "assert(history=='')");
    close_game(s, &game);
    fclose(file);
}

static void checkpoint(void) {
    Game game = {0}, restored = {0};
    Session *s = start(&game, NULL);
    size_t size;
    for (int tick = 1; tick <= 3; ++tick) {
        assert(session_seal(s));
        assert(!session_checkpoint(s, &size) && !size);
    }
    assert(session_seal(s));
    uint8_t *data = session_checkpoint(s, &size);
    assert(data && size);
    Session *peer =
        start(&restored, "function game.on_tick() assert(game.replica()=='round\\0one') end");
    assert(session_join(peer, data, size) && session_seal(peer));
    check(&restored, "assert(history=='', history)");
    close_game(peer, &restored);

    // Replacing a live session must not publish its last tick's output as
    // part of the restored view. Failed joins must leave that output alone.
    peer = start(&restored, "function game.on_start() end");
    peer->members = 3;
    assert(session_seal(peer) && peer->script_state->outgoing[1].count == 1);
    request(peer, 1);
    assert(!session_join(peer, data, size) && peer->script_state->outgoing[1].count == 1);
    session_depart(peer, 1);
    assert(session_join(peer, data, size));
    assert(!peer->script_state->outgoing[1].count && !peer->script_state->outgoing[1].size);
    request(s, 1);
    assert(!session_checkpoint(s, &size) && !size);
    session_depart(s, 1);
    assert(!s->script_state->incoming[1].size);
    free(data);
    close_game(peer, &restored);
    close_game(s, &game);
}

// Delay collection until all message slots are occupied. The sender can
// reuse its storage immediately, and the replies must stay in FIFO order.
static void worker_batches(void) {
    Game game = {0};
    Session *s = start(&game, NULL);
    MapWorker *worker = s->world.map;
    World *world = &s->world;
    assert(map_receive(&world, 1, 1, false, NULL, NULL));
    Messages batch = {0};
    uint8_t id = 0;
    MessageEvent event = {{(const uint8_t *)"batch", 5}, {&id, 1}};
    assert(messages_push(&batch, event));
    batch.data[batch.size++] = 1;
    assert(!map_worker_send(worker, &batch) && !map_worker_pending(worker));
    enum { FIRST = 2, LIMIT = 64 };
    for (id = 0; id < LIMIT; ++id) {
        batch.size = batch.count = 0;
        assert(messages_push(&batch, event));
        assert(map_worker_send(worker, &batch) && !map_worker_send(worker, &batch));
        batch.data[batch.size - 1] = 0;
        assert(map_worker_submit(worker, FIRST + id, NULL, 0));
    }
    for (int i = 0; i < LIMIT; ++i) {
        MapBatch result;
        assert(map_worker_receive(worker, true, &result));
        assert(result.tick == (uint64_t)(FIRST + i) && !result.count);
        map_worker_dispose(&result);
    }
    const MessageQueue *inbox = map_worker_inbox(worker);
    MessageSpan replies = {inbox->data, inbox->size};
    for (int i = 0; i < LIMIT; ++i) {
        assert(messages_next(&replies, &event));
        assert(event.payload.size == 1 && event.payload.data[0] == i);
    }
    assert(!replies.size && inbox->count == LIMIT);

    // Exceed the limit and shut down with both staged and queued messages.
    for (int i = 0; i <= LIMIT; ++i) {
        assert(map_worker_send(worker, &batch));
        assert(map_worker_submit(worker, FIRST + LIMIT + i, NULL, 0) == (i < LIMIT));
    }
    close_game(s, &game);
}

static void limits(void) {
    Game game = {0};
    Session *s = start(&game, "function game.on_tick() "
                              "for i=1,32 do game.send_client(2,'event','') end "
                              "assert(not pcall(game.broadcast,'overflow','')) "
                              "game.send_client(1,'ok','') end");
    s->members = 7;
    assert(session_seal(s));
    assert(s->script_state->outgoing[1].count == 1 && s->script_state->outgoing[2].count == 32);
    close_game(s, &game);

    s = start(&game, "function game.on_tick() game.broadcast('partial','') error('abort') end");
    s->members = 3;
    assert(!session_seal(s) && !s->verified && !s->script_state->outgoing[1].size &&
           !s->script_state->replica.size && !s->script_state->to_map.size);
    close_game(s, &game);

    s = start(&game, "function game.on_start() game.send_map('fail','') end");
    bool first = session_seal(s);
    assert(!first || !session_seal(s));
    close_game(s, &game);
}

int main(void) {
    startup_mismatch();
    replay(false);
    replay(true);
    checkpoint();
    worker_batches();
    limits();
}
