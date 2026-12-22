#include "game_play.h"
#include "frontier.h"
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

static void reject_first_frame(Game *game, Session *s, FILE *file) {
    bool done;
    assert(!session_load(s, file, &done) && !done);
    assert(!s->world.tick && s->members == 1);
    check(game, "assert(history()=='')");
}

static void invalid_replay(Game *game, Session *s, FILE *file, long mask) {
    long start = ftell(file);
    assert(start >= 0 && mask > start);
    int result = fseek(file, mask, SEEK_SET);
    assert(!result);
    int saved = fgetc(file);
    assert(saved == 3);
    // Each slot is required here. The host is always present and slot one
    // has a recorded input. Restore the original byte for normal replay.
    for (int members = 1; members <= saved; ++members) {
        result = fseek(file, mask, SEEK_SET);
        assert(!result);
        result = fputc(members, file);
        assert(result == members);
        result = fseek(file, start, SEEK_SET);
        assert(!result);
        if (members == saved)
            break;
        reject_first_frame(game, s, file);
    }

    // These samples fit the wire format but could never enter the host queue.
    // Reject both before on_start, then restore the original frame for replay.
    const Input samples[] = {
        {.op = PLACEMENT_LAST, .radius = 1, .action = 1},
        {.op = PLACEMENT_FIRST, .radius = 1, .action = 1, .controls = BACKGROUND_PROP},
        {.radius = 1}};
    int length = fgetc(file);
    for (size_t i = 0; i < sizeof samples / sizeof *samples; ++i) {
        Frame frame = {.tick = 1, .slots = {[1] = samples[i]}};
        uint8_t data[FRAME_BYTES];
        size_t n = frame_encode(data, sizeof data, &frame);
        assert(n && length == (int)n);
        result = fseek(file, start + 1, SEEK_SET);
        assert(!result);
        size_t written = fwrite(data, 1, n, file);
        assert(written == n);
        result = fseek(file, start, SEEK_SET);
        assert(!result);
        if (samples[i].action)
            reject_first_frame(game, s, file);
    }
}

static void host(bool signed_world) {
    Session *s = calloc(1, sizeof *s);
    FILE *file = tmpfile();
    long mask = 0;
    assert(s && file);
    for (int replay = 0; replay < 2; ++replay) {
        Game game = {0};
        assert(game_load("tests/play", GAME_HOST, &game));
        assert(game_start_world(&game, ROOM_SEED));
        assert(session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
        if (signed_world && !replay)
            assert(frontier_open(s));
        assert(session_header(s, file, !replay));
        game_play_attach(&game, s);
        if (replay)
            invalid_replay(&game, s, file, mask);
        bool done = false;
        for (int i = 1; i <= 6; ++i) {
            if (!replay) {
                if (i == 1)
                    assert(session_input(s, 1, (Input){.radius = 1}));
                if (i == 5) {
                    // A replacement can submit before the old avatar departs.
                    session_depart(s, 1);
                    assert(session_input(s, 1, (Input){.op = KICK, .radius = 1, .action = 1}));
                }
                assert(session_record(s, file));
                if (i == 1)
                    mask = ftell(file) - TILES * 8 - 2;
                if (i >= 5)
                    assert(s->controls[1].accepted == (i == 6));
            } else
                assert(session_load(s, file, &done) && !done);
            if (i == 1) {
                size_t size;
                assert(!session_checkpoint(s, &size) && !size);
            }
        }
        if (!replay) {
            assert(session_finish(file));
            rewind(file);
        } else
            assert(session_load(s, file, &done) && done);
        assert(!s->script_state->timers.count);
        assert(game_play_stop(&game) && game_play_stop(&game));
        check(&game, "assert(history()=='start,+0,+1,one,1,repeat2,two,2,3,repeat4,4,-1,five,5,+1,"
                     "6,stop',history())");
        session_close(s);
        game_close(&game);
    }
    free(s);
    fclose(file);
}

static bool submit(void *context, Input input, uint32_t accepted) {
    int *count = context;
    ++*count;
    return accepted == (uint32_t)*count - 1 && input.op == KICK && input.action &&
           input.controls == WALK_LEFT;
}

static void client(void) {
    Game game = {0};
    assert(game_load("tests/play", GAME_CLIENT, &game));
    StreamView *v = calloc(1, sizeof *v);
    assert(v);
    v->state.origin.x = -128;
    v->state.live = (TileRect){1, 0, 3, 1};
    v->state.cached = (TileRect){0, 0, 4, 1};
    v->state.frame.tick = 77;
    v->state.players[2] = (Player){.spawned = true, .x = 64 * SUBCELL + SUBCELL / 2};
    v->tiles[1].cells[63] = WATER;
    v->tiles[1].foreground[0] = v->tiles[1].pickable[0] = 2;
    v->tiles[2].art = LOADING_INK;
    int count = 0;
    game.submit = submit;
    game.controller = &count;
    GameUpdate update = {0};
    assert(game_play_view(&game, v, 2, 7, &update));
    v->state.frame.tick = 80;
    v->state.accepted = 1;
    assert(game_play_view(&game, v, 2, 5, &update));
    assert(game_play_stop(&game) && count == 2);
    check(&game, "assert(history()=='start,+0,+1,+2,77,-1,80,stop',history()); assert(not "
                 "pcall(game.chunks))");
    game_close(&game);
    free(v);
}

static void prefetch(bool signed_world) {
    Session *s = calloc(1, sizeof *s);
    FILE *file = tmpfile();
    assert(s && file);
    for (int replay = 0; replay < 2; ++replay) {
        Game game = {0};
        assert(game_load("tests/generator/groups", GAME_HOST, &game));
        check(&game, signed_world ? "signed_world=true" : "signed_world=false");
        check(&game, "assert(not pcall(game.chunk_request, 0, 0))\n"
                     "function game.on_start()\n"
                     " assert(not pcall(game.chunk_request, 2147483648, 0))\n"
                     " assert(not pcall(game.chunk_request, 0, -0.5))\n"
                     " assert(game.chunk_request(0, 0) and not game.chunk(959, 63))\n"
                     " for i=1,257 do assert(game.chunk_request(959, 63)) end\n"
                     " assert(game.chunk_request(-65, -1) == signed_world)\n"
                     " assert(game.chunk_request(2147483647, -2147483648) == signed_world)\n"
                     "end\n"
                     "function game.on_tick(t)\n"
                     " if t=='1' or t=='2' then\n"
                     "  assert(not game.chunk(960, 64) and not game.chunk(-65, -1))\n"
                     "  if t=='2' then\n"
                     "   for i=1,256 do game.destroy('1') end\n"
                     "   assert(not pcall(game.chunk_request, 1600, 64))\n"
                     "   assert(game.chunk_request(-65, -1) == signed_world)\n"
                     "  end\n"
                     "  assert(game.chunk_request(958, 63))\n"
                     " elseif t=='3' then\n"
                     "  assert(game.cell(959, 63)=='wood' and game.cell(960, 64)=='wood')\n"
                     "  if signed_world then\n"
                     "   local b,x,y=game.chunk(-65, -1)\n"
                     "   assert(b:byte(4096)==2 and x==-128 and y==-64)\n"
                     "   assert(game.cell(-64, 0)=='wood' and game.chunk_request(-64, 0))\n"
                     "   assert(game.cell(2147483647, -2147483648)=='air')\n"
                     "   local n=0; for _,o in ipairs(game.chunks()) do\n"
                     "    if o.x==-128 and o.y==-64 then n=n+1 end end; assert(n==1)\n"
                     "  end\n"
                     " end\n"
                     "end");
        assert(game_start_world(&game, ROOM_SEED));
        assert(session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
        if (signed_world && !replay)
            assert(frontier_open(s));
        assert(session_header(s, file, !replay));
        game_play_attach(&game, s);
        bool done = false;
        for (int i = 0; i < 3; ++i) {
            if (replay)
                assert(session_load(s, file, &done) && !done);
            else
                assert(session_record(s, file));
        }
        if (replay)
            assert(session_load(s, file, &done) && done);
        else {
            assert(session_finish(file));
            rewind(file);
        }
        session_close(s);
        game_close(&game);
    }
    fclose(file);
    free(s);
}

// Move a loaded grid far enough that its starting columns and a prop sleep.
static void sleeping(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local block=game.prop{width=6,height=6}; local id; function game.on_tick(t) "
                 "if t=='1' then id=game.spawn(block,110,400);game.spawn_material('rock',100,400); "
                 "assert(game.chunk_request(4000,400)) "
                 "elseif t=='3' then "
                 "local p=game.props()[1];assert(p.frozen and not p.ref and p.instance==id); "
                 "assert(game.cell(100,400)=='rock' and game.cell(10,10)=='air'); "
                 "local found=0; for _,o in ipairs(game.chunks()) do "
                 "if o.x==64 and o.y==384 then found=found+1 end end;assert(found==1); "
                 "assert(#game.chunk(10,10)==4096 and game.cell(4000,400)=='air');game.destroy(id) "
                 "elseif t=='4' then assert(#game.props()==0) end end");
    assert(game_start_world(&game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
    assert(frontier_open(s));
    game_play_attach(&game, s);
    assert(session_input(s, 0, (Input){.radius = 1}) && session_seal(s));
    s->world.players[0] =
        (Player){.spawned = true, .flying = true, .x = (ROOM_W - 20) * SUBCELL, .y = 500 * SUBCELL};
    assert(session_seal(s) && s->world.origin.x > 128);
    assert(session_seal(s) && session_seal(s));
    session_close(s);
    game_close(&game);
    free(s);
}

// Both slots start in one world, then their spawn coordinates split the solvers.
static void split(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local a={300,500};game.world_layout({a,{3000,500},a,a,a},{0,384,3200,256})\n"
                 "local block=game.prop{width=6,height=6}\n"
                 "function game.on_start() game.input(0,{});game.input(1,{}) end\n"
                 "function game.on_tick(t)\n"
                 " if t=='2' then\n"
                 "  assert(game.player(0).x==297 and game.player(1).x==2997)\n"
                 "  game.spawn_material('rock',200,450);game.spawn_material('wood',2900,450)\n"
                 "  game.spawn(block,220,450);game.spawn(block,2920,450)\n"
                 " elseif t=='3' then\n"
                 "  assert(game.cell(200,450)=='rock' and game.cell(2900,450)=='wood')\n"
                 "  local seen={}; for _,o in ipairs(game.chunks()) do\n"
                 "   local k=o.x..','..o.y;assert(not seen[k]);seen[k]=true\n"
                 "  end\n"
                 "  local p=game.props(); assert(#p==2 and p[1].x<300 and p[2].x>2900)\n"
                 "  game.apply_force(p[2].ref,10,0)\n"
                 " elseif t=='4' then\n"
                 "  local p=game.props(); assert(p[1].vx==0 and p[2].vx>0)\n"
                 " end\n"
                 "end");
    assert(game_start_world(&game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
    assert(frontier_open(s));
    game_play_attach(&game, s);
    assert(session_input(s, 1, (Input){.radius = 1}));
    for (int i = 0; i < 4; ++i) {
        assert(session_seal(s));
        assert(frontier_world(s, 0) != frontier_world(s, 1));
    }
    session_close(s);
    game_close(&game);
    free(s);
}

// A drained scheduler can be restored without closures. Old IDs must stay
// stale, and subsequent IDs must agree with uninterrupted play.
static Session *checkpoint_game(Game *game) {
    assert(game_load("tests/assets", GAME_HOST, game));
    check(game, "function game.on_start()\n"
                " game.state(tostring(game.after(2,function() end)))\n"
                " game.after(2,function() end)\n"
                "end\n"
                "function game.on_player_join(slot) assert(game.lobby().tick=='1') end\n"
                "function game.on_tick(t)\n"
                " if t=='3' then\n"
                "  assert(game.player(2) and game.lobby().count==2)\n"
                "  local id=game.after(1,function() game.state('fired') end)\n"
                "  assert(not game.cancel(tonumber(game.state())))\n"
                "  game.state(tostring(id))\n"
                " end\n"
                "end");
    assert(game_start_world(game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game->textures));
    game_play_attach(game, s);
    return s;
}

static void checkpoint(void) {
    Game first = {0}, again = {0};
    Session *s = checkpoint_game(&first), *peer = checkpoint_game(&again);
    s->members |= 1u << 2; // A spectator never sent any input.
    assert(session_seal(s) && session_seal(s));
    size_t size;
    uint8_t *bytes = session_checkpoint(s, &size);
    assert(bytes && session_seal(peer));
    assert(!session_join(peer, bytes, size) && peer->verified == 1);
    session_close(peer);
    game_close(&again);
    free(peer);
    peer = checkpoint_game(&again);
    assert(session_join(peer, bytes, size));
    assert(session_seal(s) && session_seal(peer));
    assert(s->script_state->size == peer->script_state->size &&
           !memcmp(s->script_state->bytes, peer->script_state->bytes, s->script_state->size));
    assert(session_seal(peer));
    assert(peer->script_state->size == 5 && !memcmp(peer->script_state->bytes, "fired", 5));
    free(bytes);
    session_close(peer);
    session_close(s);
    game_close(&again);
    game_close(&first);
    free(peer);
    free(s);
}

static void timers(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "assert(not pcall(game.after,1,error)); function game.on_start() "
                 "game.every(5,function(id,tick) game.state(game.state()..tick) end) "
                 "game.after(30,function() game.spawn_material('rock',100,100); "
                 "assert(game.chunk_request(1600,100)); error('test') end) end");
    assert(game_start_world(&game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
    game_play_attach(&game, s);
    for (int i = 1; i < 30; ++i)
        assert(session_seal(s));
    assert(!session_seal(s) && s->verified == 29 &&
           s->world.cells[sim_tile(100, 100)][sim_index(100, 100)] == AIR &&
           s->world.activity.wait[sim_tile(1600, 100)] == COLD);
    assert(s->script_state->size == 9 && !memcmp(s->script_state->bytes, "510152025", 9));
    session_close(s);
    game_close(&game);
    free(s);
}

int main(void) {
    checkpoint();
    timers();
    sleeping();
    split();
    client();
    prefetch(false);
    prefetch(true);
    host(false);
    host(true);
}
