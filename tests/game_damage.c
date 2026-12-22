#include "game_play.h"
#include "frontier.h"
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
        assert(state->replica.size == 1 && state->replica.data[0] == 'B');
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
        assert(state->replica.size == 4 && !memcmp(state->replica.data, "BBBB", 4));
    }
    session_close(s);
    game_close(&game);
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
    const Replica *score = &s->script_state->replica;
    assert(score->size == 2 * PLAYERS && score->data[2] == 1 && score->data[0] == 0);
    assert(s->world.transfers.ejected == 1);
    session_depart(s, 1);
    assert(session_seal(s) && !score->data[2]);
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
    demo_kick(s);
    free(s);
    return 0;
}
