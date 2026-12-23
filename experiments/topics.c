#include "game_play.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// Run real host callbacks and commits without stepping physics or rendering.
static bool run(Session *session, Frame *frame, unsigned ticks) {
    for (unsigned i = 0; i < ticks; ++i) {
        ++frame->tick;
        CharacterEdit edits[PLAYERS] = {0};
        if (!session->script(session->script_context, session, NULL, 0, NULL, frame, edits))
            return false;
        session->script_commit(session->script_context);
    }
    return true;
}

// Alternate between two consecutive scores so every view has one real change.
static bool measure_views(const Replica *before, const Replica *after) {
    enum { VIEWS = 5000 };
    uint8_t delta[64], wire[64];
    Replica peer = {0}, client = {0}, check = {0};
    // A client builds its own index from a full view. Its page boundaries
    // and entry identities can differ from the host's.
    uint8_t *full = malloc(before->size);
    if (!full)
        return false;
    bool ok = replica_write(before, NULL, full, before->size) == before->size &&
              replica_read(&client, NULL, (MessageSpan){full, before->size});
    free(full);
    size_t size = replica_write(after, before, wire, sizeof wire);
    ok = ok && size && size <= sizeof wire &&
         replica_read(&check, &client, (MessageSpan){wire, size}) &&
         replica_digest(&check) == replica_digest(after) && replica_copy(&peer, before);
    replica_close(&check);

    clock_t start = clock();
    for (int i = 0; ok && i < VIEWS; ++i)
        ok = replica_write(after, before, delta, sizeof delta) == size;
    clock_t middle = clock();
    for (int i = 0; ok && i < VIEWS; ++i) {
        const Replica *current = i % 2 ? before : after;
        size_t bytes = replica_write(current, &peer, delta, sizeof delta);
        ok = bytes && bytes <= sizeof delta && replica_copy(&peer, current);
    }
    clock_t sent = clock();
    for (int i = 0; ok && i < VIEWS; ++i) {
        Replica staged = {0};
        ok = replica_read(&staged, &client, (MessageSpan){wire, size});
        replica_close(&staged);
    }
    clock_t end = clock();
    replica_close(&client);
    replica_close(&peer);
    if (ok) {
        double scale = 1e9 / CLOCKS_PER_SEC / VIEWS;
        printf("%-20s %9.2f ns/view\n", "delta only", (middle - start) * scale);
        printf("%-20s %9.2f ns/view\n", "delta and baseline", (sent - middle) * scale);
        printf("%-20s %9.2f ns/view\n", "stage and release", (end - sent) * scale);
    }
    return ok;
}

static bool measure(Game *game, Session *session) {
    static const struct {
        const char *name;
        unsigned ticks, iterations;
    } cases[] = {{"read number", 3, 100000},        {"read table field", 3, 100000},
                 {"read pending table", 3, 100000}, {"write number", 3, 100000},
                 {"write table", 3, 100000},        {"unchanged tick", 5000, 1},
                 {"changed tick", 5000, 1}};
    Frame frame = {0};
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        lua_pushstring(game->lua, cases[i].name);
        lua_setglobal(game->lua, "scenario");
        lua_pushinteger(game->lua, cases[i].iterations);
        lua_setglobal(game->lua, "iterations");
        if (!run(session, &frame, 1))
            return false;
        clock_t start = clock();
        if (!run(session, &frame, cases[i].ticks))
            return false;
        double ns = (clock() - start) * 1e9 / CLOCKS_PER_SEC;
        printf("%-20s %9.2f ns/op\n", cases[i].name, ns / cases[i].ticks / cases[i].iterations);
    }

    // A queued view shares all unchanged records with the current snapshot.
    const Replica *current = &session->script_state->replica;
    Replica base = {0};
    if (current->count != 4098 || !replica_copy(&base, current))
        return false;
    bool ok = run(session, &frame, 1) && measure_views(&base, current);
    replica_close(&base);
    return ok;
}

int main(void) {
    Game game = {0};
    Session *session = calloc(1, sizeof *session);
    bool ok = session && game_load("experiments/topics", GAME_HOST, &game) &&
              game_start_world(&game, ROOM_SEED) &&
              session_init_assets(session, ROOM_SEED, true, ON_DEMAND, false, game.textures);
    if (ok) {
        game_play_attach(&game, session);
        ok = session->script && session->script_commit && measure(&game, session);
        session_close(session);
    }
    game_close(&game);
    free(session);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
