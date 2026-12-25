#include "game_play.h"
#include "material_ids.h"
#include "game_local.h"
#include "frontier.h"
#include "game_data.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void manual(Session *s, bool signed_world) {
    FILE *file = tmpfile();
    assert(file);
    for (int replay = 0; replay < 2; ++replay) {
        Game game = {0};
        assert(game_load("tests/hits", GAME_HOST, &game) && game_start_world(&game, 1));
        assert(session_init_assets(s, 1, true, ON_DEMAND, true, game.textures));
        if (!replay && signed_world)
            assert(frontier_open(s));
        assert(session_header(s, file, !replay));
        game_play_attach(&game, s);
        bool done = false;
        for (int i = 0; i < 5; ++i) {
            if (replay)
                assert(session_load(s, file, &done) && !done);
            else
                assert(session_record(s, file));
            unsigned expected = i == 2 || i == 3 ? 1u << DAMAGE_KICK : 0;
            assert(!s->world.damage.players && s->world.damage.props == expected);
        }
        if (!replay) {
            assert(session_finish(file));
            rewind(file);
        }
        const ScriptState *state = s->script_state;
        assert(state->size == 11 && !memcmp(state->bytes, "IGIGACXSPAC", 11));
        PieceInfo piece;
        assert(rigid_piece(&s->world, 0, &piece) && piece.pixels == 32);
        session_close(s);
        game_close(&game);
    }
    fclose(file);
}

static void physics(Session *s, unsigned seed) {
    Game game = {0};
    assert(game_load("tests/hits", GAME_HOST, &game) && game_start_world(&game, seed));
    assert(session_init_assets(s, seed, true, RESIDENT, true, game.textures));
    game_play_attach(&game, s);
    assert(s->script_state);
    for (int i = 0; i < 2; ++i)
        sim_place_player(&s->world, i, (Player){.flying = true, .burning = true},
                         (Origin){50 + 30 * i, 60});
    assert(session_seal(s) == (seed != 3));
    const ScriptState *state = s->script_state;
    if (seed == 3) {
        // A failed second handler must not commit the first hit's writes.
        assert(!s->verified && !state->size && !state->replica.size);
    } else if (seed == 2) {
        assert(state->size == 1 && state->bytes[0] == 'B');
        assert(rigid_stats(&s->world).airborne == 1 && s->world.transfers.added == 1);
    } else {
        size_t size;
        uint8_t *bytes = session_checkpoint(s, &size);
        assert(bytes && session_seal(s));
        uint64_t digest = s->world.digest;
        session_close(s);
        game_close(&game);
        assert(game_load("tests/hits", GAME_HOST, &game) && game_start_world(&game, seed));
        assert(session_init_assets(s, seed, true, RESIDENT, true, game.textures));
        game_play_attach(&game, s);
        assert(session_join(s, bytes, size) && session_seal(s));
        free(bytes);
        state = s->script_state;
        assert(s->world.digest == digest);
        assert(state->size == 4 && !memcmp(state->bytes, "BBBB", 4));
    }
    if (seed != 3) {
        MessageSpan hit = replica_get(&state->replica, (MessageSpan){(const uint8_t *)"hits", 4});
        game_data_decode(game.lua, hit);
        assert(lua_type(game.lua, -1) == LUA_TSTRING && lua_objlen(game.lua, -1) == state->size);
        assert(!memcmp(lua_tostring(game.lua, -1), state->bytes, state->size));
        lua_pop(game.lua, 1);
    }
    session_close(s);
    game_close(&game);
}

// The kicked box and the projectile hit different players in the same room.
static void contacts(Session *s, bool burning) {
    Game game = {0};
    assert(game_load("tests/hits/contacts", GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, true, RESIDENT, true, game.textures));
    game_play_attach(&game, s);
    const Origin positions[] = {{50, 50}, {65, 50}, {30, 100}, {72, 100}};
    for (int i = 0; i < 4; ++i)
        sim_place_player(&s->world, i, (Player){.flying = true}, positions[i]);
    assert(session_input(s, 0, (Input){.op = KICK, .radius = 1, .action = 1}));
    assert(session_input(s, 1, (Input){.radius = 1}));
    assert(
        session_input(s, 2, (Input){140, 105, burning ? SHOOT_FIRE_ARROW : SHOOT_ARROW, 1, 1, 0}));
    assert(session_input(s, 3, (Input){.radius = 1}));
    for (int i = 0; i < 4; ++i)
        assert(session_seal(s));
    const ScriptState *state = s->script_state;
    assert(state->size == 2 && !memcmp(state->bytes, burning ? "IF" : "IA", 2));
    assert(s->world.players[3].burning == burning);
    session_close(s);
    game_close(&game);
}

static void check_damage(Game *game, int points, int ticks) {
    const Replica *store = game_play_replica(game);
    assert(store->count == (points ? 1u : 0u));
    MessageSpan value = replica_get(store, (MessageSpan){(const uint8_t *)"damage.1", 8});
    if (!points) {
        assert(!value.size);
        return;
    }
    lua_State *L = game->lua;
    game_data_decode(L, value);
    lua_getfield(L, -1, "points");
    lua_getfield(L, -2, "ticks");
    assert(lua_isnumber(L, -2) && lua_tointeger(L, -2) == points);
    assert(lua_isnumber(L, -1) && lua_tointeger(L, -1) == ticks);
    lua_pop(L, 3);
}

static void demo_kick(Session *s) {
    Game game = {0};
    assert(game_load("demos/default", GAME_HOST, &game) && game_start_world(&game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, true, RESIDENT, true, game.textures));
    game_play_attach(&game, s);
    for (int i = 0; i < 2; ++i)
        sim_place_player(&s->world, i, (Player){.flying = true}, (Origin){50 + 12 * i, 60});
    assert(session_input(s, 1, (Input){.radius = 1}));
    assert(session_input(s, 0, (Input){.radius = 1, .op = KICK, .action = 1}));
    assert(session_seal(s));
    check_damage(&game, 1, 0);
    assert(s->world.transfers.ejected == 1);
    session_depart(s, 1);
    assert(session_seal(s));
    check_damage(&game, 0, 0);
    session_close(s);
    game_close(&game);
}

static void demo_respawn(Session *s) {
    Game game = {0};
    assert(game_load("demos/default", GAME_HOST, &game) && game_start_world(&game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, true, RESIDENT, true, game.textures));
    game_play_attach(&game, s);
    World *w = &s->world;
    Player *player = &w->players[1];
    sim_place_player(w, 1, (Player){.flying = true, .burning = true}, (Origin){80, 60});
    assert(session_input(s, 1, (Input){.radius = 1}));

    for (int points = 1; points <= 100; ++points) {
        assert(session_seal(s) && player->spawned);
        check_damage(&game, points, 0);
    }
    assert(session_seal(s));
    check_damage(&game, 101, 3 * HZ);
    // Losing the local character starts spectating. Switch to the next
    // living slot, then stay at the fatal hit until someone respawns.
    assert(game_local_characters(&game, 1, 5) && game.camera.mode == 1);
    assert(game_local_characters(&game, 1, 4) && game.camera.mode == 3);
    assert(game_local_characters(&game, 1, 0) && game.camera.mode == CAMERA_FREE);
    assert(game.camera.center.x == 80 + PLAYER_W / 2 && game.camera.center.y == 60 + PLAYER_H / 2);

    const int x = 331, y = SURFACE_Y + 113, top = SURFACE_Y - 64;
    for (int row = top; row < y + PLAYER_H; ++row)
        sim_write(w, x, row, ROCK);
    assert(session_input(s, 1, (Input){.radius = 1, .op = CUSTOM, .action = 1}));
    for (int ticks = 3 * HZ - 1; ticks >= 0; --ticks) {
        assert(session_seal(s) && !player->spawned && (s->members & (1u << 1)));
        check_damage(&game, 101, ticks);
        assert(game_local_characters(&game, 1, 0) && game.camera.mode == CAMERA_FREE);
        assert(game.camera.center.x == 80 + PLAYER_W / 2 &&
               game.camera.center.y == 60 + PLAYER_H / 2);
    }
    assert(game_local_characters(&game, 1, 4) && game.camera.mode == 3);
    assert(session_input(s, 1, (Input){.x = 130, .y = 80, .radius = 1, .op = BUILD_ROCK}));
    assert(session_seal(s) && !player->spawned && sim_at(w, 130, 80) == AIR);

    for (int row = top; row < top + PLAYER_H; ++row)
        sim_write(w, x, row, AIR);
    assert(session_input(s, 1, (Input){.radius = 1, .op = TOGGLE_FLIGHT, .action = 2}));
    assert(session_seal(s) && player->spawned && !player->burning && !player->flying);
    assert(player->x / SUBCELL == x && player->y / SUBCELL == top);
    assert(game_local_characters(&game, 1, 7) && !game.camera.mode);
    check_damage(&game, 0, 0);
    session_close(s);
    game_close(&game);
}

int main(void) {
    Game client = {0};
    assert(game_load("tests/hits", GAME_CLIENT, &client));
    game_close(&client);
    Session *s = calloc(1, sizeof *s);
    assert(s);
    manual(s, false);
    manual(s, true);
    physics(s, 2);
    physics(s, 3);
    physics(s, 4);
    contacts(s, false);
    contacts(s, true);
    demo_kick(s);
    demo_respawn(s);
    free(s);
    return 0;
}
