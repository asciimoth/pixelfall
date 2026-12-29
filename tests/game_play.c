#include "game_play.h"
#include "material_ids.h"
#include "checkpoint.h"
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
        assert(s->world.players[0].spawned && !s->world.players[0].flying);
        assert(s->world.players[0].x == (310 - s->world.origin.x) * SUBCELL);
        assert(!s->world.players[1].spawned);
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

// Joining can run Lua without changing the character list. Only a draw
// matching that callback needs to bypass the buffered confirmation.
static void lobby_view(void) {
    Game game = {0};
    assert(game_load("demos/timers", GAME_CLIENT, &game));
    StreamView *v = calloc(1, sizeof *v);
    assert(v);
    assert(game_play_observes_view(&game, 3));
    assert(game_play_view(&game, v, 1, 3, &(GameUpdate){0}));
    assert(!game_play_observes_view(&game, 3));
    assert(game_play_observes_view(&game, 7));
    assert(game_play_view(&game, v, 1, 7, &(GameUpdate){0}));
    assert(!game_play_observes_view(&game, 3)); // No leave handler.
    free(v);
    game_close(&game);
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
    v->tiles[1].cells[0] = SMOKE;
    v->tiles[1].cells[1] = SMOKE;
    v->tiles[1].cells[2] = FIRE;
    v->tiles[1].cells[3] = FIRE;
    v->tiles[1].foreground[0] = v->tiles[1].pickable[0] = 2;
    v->tiles[2].art = LOADING_INK;
    int count = 0;
    game.submit = submit;
    game.controller = &count;
    GameUpdate update = {0};
    assert(game_play_view(&game, v, 2, 7, &update));
    v->state.frame.tick = 80;
    v->state.remote = (PlayerLocation){{-64, 0}, {.spawned = true, .x = SUBCELL / 2}};
    v->state.players[2] = (Player){0};
    v->state.frame.slots[2] = (Input){.x = 74, .radius = 1};
    v->state.accepted = 1;
    // Add six patterned tiles below the loading tile. Vary the material
    // across rows, columns and tile boundaries.
    v->state.live = (TileRect){1, 0, 4, 3};
    v->state.cached = (TileRect){0, 0, 4, 3};
    for (int row = 1; row < 3; ++row)
        for (int col = 1; col < 4; ++col) {
            StreamTile *tile = &v->tiles[stream_index(col, row)];
            for (int i = 0; i < TILE * TILE; ++i)
                tile->cells[i] = (i + 7 * col + 13 * row) % (FIRE + 1);
        }
    v->tiles[stream_index(3, 2)].background[TILE - 1] = UINT64_C(1) << (TILE - 1);
    assert(game_play_view(&game, v, 2, 5, &update));
    assert(game_play_stop(&game) && count == 2);
    check(&game, "assert(history()=='start,+0,+1,+2,77,-1,80,stop',history()); assert(not "
                 "pcall(world.chunks))");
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
        check(&game, "assert(not pcall(world.chunk_request, 0, 0))\n"
                     "function game.on_start()\n"
                     " assert(pcall(function() world.input[0]={x=-1} end) == signed_world)\n"
                     " assert(pcall(function() world.input[0]={y=1152} end) == signed_world)\n"
                     " world.input[0]={}\n"
                     " assert(not pcall(world.chunk_request, 2147483648, 0))\n"
                     " assert(not pcall(world.chunk_request, 0, -0.5))\n"
                     " assert(world.player_fits(958,63) == nil)\n"
                     " assert(pcall(world.player_fits,-65,-1) == signed_world)\n"
                     " assert(pcall(world.place_player,0,-65,-1) == signed_world)\n"
                     " world.remove_player(0)\n"
                     " assert(world.chunk_request(0, 0) and not world.chunk(959, 63))\n"
                     " for i=1,257 do assert(world.chunk_request(959, 63)) end\n"
                     " assert(world.chunk_request(-65, -1) == signed_world)\n"
                     " assert(world.chunk_request(2147483647, -2147483648) == signed_world)\n"
                     "end\n"
                     "function game.on_tick(t)\n"
                     " if t=='1' or t=='2' then\n"
                     "  assert(not world.chunk(960, 64) and not world.chunk(-65, -1))\n"
                     "  assert(not world.cells(959,63,2,2))\n"
                     "  assert(not world.count_material('wood',959,63,2,2))\n"
                     "  if t=='2' then\n"
                     "   for i=1,256 do world.destroy('1') end\n"
                     "   assert(not pcall(world.chunk_request, 1600, 64))\n"
                     "   assert(world.chunk_request(-65, -1) == signed_world)\n"
                     "  end\n"
                     "  assert(world.chunk_request(958, 63))\n"
                     " elseif t=='3' then\n"
                     "  assert(world.player_fits(958,63) == false and world.player_fits(958,50))\n"
                     "  assert(world.cell(959, 63)=='wood' and world.cell(960, 64)=='wood')\n"
                     "  local patch=string.char(0,2,2,0,2,2,0,0,0)\n"
                     "  assert(world.cells(958,63,3,3)==patch)\n"
                     "  assert(world.count_material('wood',896,0,128,128)==4)\n"
                     "  assert(data.bytes_count(world.cells(896,0,128,128),2)==4)\n"
                     "  assert(world.player_fits(960,90)) -- background prop\n"
                     "  if signed_world then\n"
                     "   local b,x,y=world.chunk(-65, -1)\n"
                     "   assert(b:byte(4096)==2 and x==-128 and y==-64)\n"
                     "   assert(world.cell(-64, 0)=='wood' and world.chunk_request(-64, 0))\n"
                     "   assert(world.cells(-66,-1,3,3)==patch)\n"
                     "   assert(world.count_material('air',-66,-1,3,3)==5)\n"
                     "   assert(world.cells(2147483647,-2147483648,1,1)==string.char(0))\n"
                     "   assert(world.player_fits(-66,-2)==false and world.player_fits(-66,-20))\n"
                     "   assert(world.player_fits(-64,25)) -- sleeping background prop\n"
                     "   assert(world.player_fits(2147483642,-2147483648))\n"
                     "   world.place_player(0,-66,-20)\n"
                     "   assert(world.cell(2147483647, -2147483648)=='air')\n"
                     "   local n=0; for _,o in ipairs(world.chunks()) do\n"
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
        assert(s->world.players[0].spawned == signed_world);
        if (signed_world)
            assert(s->world.origin.x + s->world.players[0].x / SUBCELL == -66);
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

static Session *open_game(Game *game, bool signed_world, bool headless) {
    assert(game_start_world(game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, headless, ON_DEMAND, true, game->textures));
    if (signed_world)
        assert(frontier_open(s));
    game_play_attach(game, s);
    return s;
}

static void close_game(Game *game, Session *s) {
    session_close(s);
    game_close(game);
    free(s);
}

// Map callbacks share state with gameplay even when no on_tick handler exists.
// One extra read exercises the settings cache, cleared on both exit paths.
static void map_state(void) {
    Game game = {0};
    const char *init = "local function start()\n"
                       " assert(game.state=='' and game.state=='' and net.topic.count==nil)\n"
                       " game.state='start'; net.topic.count=1\n"
                       "end\n"
                       "local function extend()\n"
                       " assert(game.state=='tick' and game.state=='tick' and net.topic.count==2)\n"
                       " game.state='map'; net.topic.count=3\n"
                       " if fail then error('map rollback') end\n"
                       "end\n"
                       "world.map_generator {\n"
                       " {kind='lua',x=0,y=0,width=64,height=64,generate=start},\n"
                       " {kind='lua',x=960,y=64,width=64,height=64,generate=extend},\n"
                       "}\n";
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, init);
    Session *s = open_game(&game, false, true);
    assert(s->script_state && session_seal(s));
    assert(s->script_state->size == 5 && !memcmp(s->script_state->bytes, "start", 5));
    assert(s->script_state->replica.count == 1);
    check(&game, "assert(not pcall(function() return game.state end))");
    close_game(&game, s);
    for (int fail = 0; fail < 2; ++fail) {
        assert(game_load("tests/assets", GAME_HOST, &game));
        check(&game, init);
        if (fail)
            check(&game, "fail=true");
        check(&game, "function game.on_tick(t)\n"
                     " if t=='1' then\n"
                     "  assert(game.state=='start' and net.topic.count==1)\n"
                     "  assert(world.chunk_request(960,64))\n"
                     " elseif t=='2' then game.state='tick'; net.topic.count=2\n"
                     " elseif t=='3' then assert(game.state=='map' and net.topic.count==3) end\n"
                     "end");
        s = open_game(&game, false, true);
        assert(session_seal(s));
        uint64_t before = replica_digest(&s->script_state->replica);
        assert(session_seal(s) == !fail);
        check(&game, "assert(not pcall(function() return game.state end))");
        if (fail) {
            assert(s->script_state->size == 5 && !memcmp(s->script_state->bytes, "start", 5));
            assert(replica_digest(&s->script_state->replica) == before);
        } else {
            assert(session_seal(s));
        }
        close_game(&game, s);
    }
}

// A remote chunk is readable before a player visits it. Replay must notice
// different material or pending props on the delivery tick, even with no player.
static void sleeping_map_digest(void) {
    uint64_t pending = 0, delivered[3];
    for (int i = 0; i < 3; ++i) {
        Game game = {0};
        assert(game_load("tests/assets", GAME_HOST, &game));
        lua_pushinteger(game.lua, i);
        lua_setglobal(game.lua, "variant");
        check(&game, "local box=asset.prop{width=2,height=2}\n"
                     "world.map_generator {{kind='lua', x=6400, width=1, generate=function(c)\n"
                     "  c:fill(variant==1 and 'wood' or 'rock',0,0,1,1)\n"
                     "  if variant==2 then c:spawn(box,20,20) end\n"
                     "end}}\n"
                     "function game.on_start() assert(world.chunk_request(6400,0)) end");
        Session *s = open_game(&game, true, true);
        assert(session_seal(s));
        if (i)
            assert(s->world.digest == pending);
        pending = s->world.digest;
        assert(session_seal(s));
        delivered[i] = s->world.digest;
        close_game(&game, s);
    }
    assert(delivered[0] != delivered[1] && delivered[0] != delivered[2]);
}

// Under ROOM_SEED the east tile takes 198 ticks and the west tile 197.
// Both arrive together. A checkpoint must preserve the older request's
// priority even though the younger one has a lower row-major index.
static void map_deadlines(void) {
    Game games[2] = {0};
    Session *rooms[2];
    for (int i = 0; i < 2; ++i) {
        Game *game = &games[i];
        assert(game_load("tests/assets", GAME_HOST, game));
        check(game, "world.map_generator {{kind='lua', x=896, y=0, height=1,\n"
                    "  generate=function(c,x) game.state=game.state..x..',' end}}\n"
                    "function game.on_tick(t)\n"
                    "  if t=='1' then assert(world.chunk_request(2816,0)) end\n"
                    "  if t=='2' then assert(world.chunk_request(896,0)) end\n"
                    "end");
        assert(game_start_world(game, ROOM_SEED));
        rooms[i] = calloc(1, sizeof *rooms[i]);
        assert(rooms[i] &&
               session_init_assets(rooms[i], ROOM_SEED, true, SLOW_CHUNKS, true, game->textures));
        game_play_attach(game, rooms[i]);
    }
    for (int i = 0; i < 197; ++i)
        assert(session_seal(rooms[0]));
    size_t size;
    uint8_t *bytes = session_checkpoint(rooms[0], &size);
    assert(bytes && session_join(rooms[1], bytes, size));
    free(bytes);
    for (int i = 0; i < 2; ++i) {
        const ScriptState *state = rooms[i]->script_state;
        assert(!state->size && session_seal(rooms[i]));
        assert(state->size == 9 && !memcmp(state->bytes, "2816,896,", 9));
        close_game(&games[i], rooms[i]);
    }
}

// The farm stays in a separate solver when the player travels. A second,
// initially cold zone loads without a character and survives the last despawn.
static void zone_travel(void) {
    FILE *file = tmpfile();
    assert(file);
    for (int replay = 0; replay < 2; ++replay) {
        Game game = {0};
        assert(game_load("tests/assets", GAME_HOST, &game));
        check(&game, "local farm, remote\n"
                     "function game.on_start()\n"
                     " world.place_player(0,300,450)\n"
                     " farm=world.add_active_zone(200,450,64,40)\n"
                     " remote=world.add_active_zone(-10001,-10001,2,2)\n"
                     " world.spawn_material('sand',200,450)\n"
                     "end\n"
                     "function game.on_tick(t)\n"
                     " if t=='2' then world.place_player(0,10000,450) end\n"
                     " if t=='4' then\n"
                     "  assert(world.player[0].x==10000 and world.cell(200,453)=='sand')\n"
                     "  assert(world.cell(-10001,-10001)=='air')\n"
                     "  world.spawn_material('sand',-10001,-10001)\n"
                     "  assert(world.remove_active_zone(farm))\n"
                     " elseif t=='5' then\n"
                     "  assert(world.cell(200,453)=='sand')\n"
                     "  world.remove_player(0)\n"
                     " elseif t=='7' then\n"
                     "  assert(not world.player[0].x and world.cell(-10001,-9998)=='sand')\n"
                     "  assert(world.cell(200,453)=='sand')\n"
                     "  assert(world.remove_active_zone(remote))\n"
                     " end\n"
                     "end");
        Session *s = open_game(&game, true, replay);
        assert(session_header(s, file, !replay));
        if (replay)
            game_play_attach(&game, s);
        bool done;
        for (int i = 0; i < 7; ++i) {
            if (replay)
                assert(session_load(s, file, &done) && !done);
            else {
                assert(session_record(s, file));
                assert(!session_view(s, UINT64_MAX)->neighbor_count);
            }
        }
        if (replay)
            assert(session_load(s, file, &done) && done);
        else {
            assert(session_finish(file));
            rewind(file);
        }
        close_game(&game, s);
    }
    fclose(file);
}

// A remote farm becomes a streamed player view on each visit, even if its
// grid never moves and the rock was placed while the farm was unattended.
static void visit_zone(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "function game.on_start()\n"
                 " world.place_player(0,300,450)\n"
                 " world.add_active_zone(10000,450,64,64)\n"
                 "end\n"
                 "function game.on_tick(t)\n"
                 " if t=='4' then world.spawn_material('rock',10000,450) end\n"
                 " if t=='5' or t=='8' then world.place_player(1,10040,450) end\n"
                 " if t=='6' then world.remove_player(1) end\n"
                 "end");
    Session *s = open_game(&game, true, false);
    s->members |= 1u << 1;
    for (int tick = 1; tick <= 8; ++tick) {
        assert(session_seal(s));
        bool visiting = tick == 5 || tick == 8;
        assert(session_view(s, UINT64_MAX)->neighbor_count == visiting);
        if (visiting) {
            const Snapshot *v = frontier_view(s, 1);
            int x = 10000 - v->origin.x, y = 450 - v->origin.y;
            assert(v->frame.tick == (uint64_t)tick && v->players[1].spawned);
            assert((unsigned)x < ROOM_W && (unsigned)y < ROOM_H);
            assert(v->cells[sim_tile(x, y)][sim_index(x, y)] == ROCK);
        }
    }
    close_game(&game, s);
}

// Overlapping zones cover four tiles once. Restore more than one byte
// of zone IDs and remove them before checking the grace countdown.
static Session *zone_room(Game *game) {
    assert(game_load("tests/assets", GAME_HOST, game));
    check(game, "assert(not pcall(world.add_active_zone,0,0,1,1))\n"
                "local a\n"
                "function game.on_start()\n"
                " local add,remove=world.add_active_zone,world.remove_active_zone\n"
                " assert(not pcall(add,-1,0,1,1) and not pcall(add,3199,0,2,1))\n"
                " assert(not pcall(add,0,0,0,1) and not pcall(add,0,0,1,1.5))\n"
                " assert(not pcall(add,0,0,3201,1) and not pcall(add,0,0,1,1153))\n"
                " assert(not pcall(remove,0) and not remove(1))\n"
                " assert(not pcall(remove,'1') and not pcall(remove,2^53))\n"
                " assert(not pcall(add,0,0,'1',1) and not pcall(add,0,0,1,0/0))\n"
                " a=add(63,63,2,2)\n"
                " game.state = tostring(add(64,64,1,1))\n"
                " for i=3,300 do assert(add(64,64,1,1)==i) end\n"
                " assert(remove(add(0,0,3200,1152)))\n"
                " world.spawn_material('sand',70,70)\n"
                " world.spawn_material('sand',128,70)\n"
                "end\n"
                "function game.on_tick(t)\n"
                " local remove=world.remove_active_zone\n"
                " if t=='2' then assert(remove(a) and not remove(a)) end\n"
                " if t=='124' then\n"
                "  assert(remove(tonumber(game.state)))\n"
                "  for i=3,300 do assert(remove(i)) end\n"
                "  local id=world.add_active_zone(0,0,1,1)\n"
                "  assert(id==302 and remove(id))\n"
                " end\n"
                "end");
    return open_game(game, false, true);
}

static void zone_checkpoint(void) {
    Game first = {0}, restored = {0};
    Session *s = zone_room(&first);
    assert(session_seal(s));
    TileSet active = sim_active_tiles(&s->world);
    assert(sim_count(&active) == 4 && sim_at(&s->world, 70, 71) == GRAIN &&
           sim_at(&s->world, 128, 70) == GRAIN);
    assert(session_seal(s));
    size_t size;
    uint8_t *data = session_checkpoint(s, &size);
    Session *peer = zone_room(&restored);
    assert(data && session_seal(peer));
    // This fixture has a one-byte script string, no replica or pending events.
    // A duplicate ID must fail even with a valid checksum, leaving the peer intact.
    enum { FIRST = 39 + 1, SECOND = FIRST + 16 };
    assert(frame_get(data + FIRST, 8) == 2 && frame_get(data + SECOND, 8) == 3);
    frame_put(data + SECOND, 2, 8);
    frame_put(data, checkpoint_checksum(data + 8, size - 8), 8);
    assert(!session_join(peer, data, size) && peer->verified == 1);
    assert(peer->script_state->zones.count == 300 && peer->script_state->zones.items[0].id == 1);
    frame_put(data + SECOND, 3, 8);
    frame_put(data, checkpoint_checksum(data + 8, size - 8), 8);
    assert(session_join(peer, data, size));
    free(data);
    for (int i = 3; i <= 124 + GRACE; ++i) {
        assert(session_seal(s) && session_seal(peer));
        assert(s->world.digest == peer->world.digest);
        if (i == 123) {
            active = sim_active_tiles(&s->world);
            assert(sim_count(&active) == 1 && sim_marked(&active, sim_tile(64, 64)));
        }
    }
    active = sim_active_tiles(&s->world);
    assert(!sim_count(&active));
    close_game(&first, s);
    close_game(&restored, peer);
}

// More independent grids than lobby slots, with no avatars at either
// extreme of the signed map. Each zone must get its own map completions.
static void distant_zones(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local low,high=-2147483648,2147483647\n"
                 "function game.on_start()\n"
                 " assert(not pcall(world.add_active_zone,high,0,2,1))\n"
                 " assert(not pcall(world.add_active_zone,0,high,1,2))\n"
                 " assert(not pcall(world.add_active_zone,low,0,4294967297,1))\n"
                 " assert(world.remove_active_zone(world.add_active_zone(low,0,4294967296,1)))\n"
                 " world.add_active_zone(low,low,1,1)\n"
                 " world.add_active_zone(high,high,1,1)\n"
                 " for i=1,12 do world.add_active_zone(i*5000,0,1,1) end\n"
                 "end\n"
                 "function game.on_tick(t)\n"
                 " if t=='4' then\n"
                 "  assert(world.cell(low,low)=='air' and world.cell(high,high)=='air')\n"
                 "  local empty=string.rep(string.char(0),4096)\n"
                 "  assert(world.cells(low,low,64,64)==empty)\n"
                 "  assert(world.cells(high-63,high-63,64,64)==empty)\n"
                 "  assert(world.count_material('rock',high-63,high-63,64,64)==0)\n"
                 "  for i=1,12 do assert(world.cell(i*5000,0)=='air') end\n"
                 " end\n"
                 "end");
    Session *s = open_game(&game, true, false);
    for (int i = 0; i < 4; ++i) {
        assert(session_seal(s));
        assert(!session_view(s, UINT64_MAX)->neighbor_count);
    }
    close_game(&game, s);
}

// A 149 by 36 tile zone takes six overlapping grids and one delivery.
// Every tile must have one owner. Check movement at all four corners.
static void large_zone(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local farm\n"
                 "function game.on_start()\n"
                 " farm=world.add_active_zone(-1,-1,9410,2179)\n"
                 "end\n"
                 "function game.on_tick(t)\n"
                 " if t=='4' then\n"
                 "  assert(#world.chunks()==149*36)\n"
                 "  for x=-1,147 do for y=-1,34 do\n"
                 "   assert(world.cell(x*64,y*64)=='air')\n"
                 "  end end\n"
                 "  for _,x in ipairs({-1,9408}) do for _,y in ipairs({-2,2176}) do\n"
                 "   world.spawn_material('sand',x,y)\n"
                 "  end end\n"
                 " elseif t=='5' then\n"
                 "  local row=world.cells(-1,-1,9410,1)\n"
                 "  local sand=string.char(world.material_byte('sand'))\n"
                 "  assert(row==sand..string.rep(string.char(0),9408)..sand)\n"
                 "  assert(world.count_material('sand',-1,-1,9410,2179)==4)\n"
                 "  for _,x in ipairs({-1,9408}) do for _,y in ipairs({-1,2177}) do\n"
                 "   assert(world.cell(x,y)=='sand')\n"
                 "  end end\n"
                 "  assert(world.remove_active_zone(farm))\n"
                 " end\n"
                 "end");
    Session *s = open_game(&game, true, true);
    for (int i = 0; i < 5; ++i)
        assert(session_seal(s));
    close_game(&game, s);
}

// The destination can be at either end of the signed map even when the
// previous grid is at the opposite end and neither area has loaded yet.
static void large_forces(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local block = asset.prop{width=6,height=6}\n"
                 "function game.on_start()\n"
                 "  world.add_active_zone(0,384,640,192)\n"
                 "  world.apply_force(world.spawn(block,200,450), -1000001, 0)\n"
                 "  world.apply_force(world.spawn(block,400,450), 2^127, -2^127)\n"
                 "end\n"
                 "function game.on_tick(t)\n"
                 "  if t=='2' then\n"
                 "    local p = world.props()\n"
                 "    assert(p[1].vx < 0 and p[2].vx > 0 and p[2].vy < 0)\n"
                 "  end\n"
                 "end");
    Session *s = open_game(&game, false, true);
    assert(session_seal(s) && session_seal(s));
    close_game(&game, s);
}

static void limits(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local low,high = -2147483648,2147483647\n"
                 "function game.on_tick(t)\n"
                 "  local p = world.player[0]\n"
                 "  if t=='1' then\n"
                 "    world.place_player(0,low,low)\n"
                 "  elseif t=='2' then\n"
                 "    assert(p.x==low and p.y==low)\n"
                 "    world.place_player(0,high-5,high-9)\n"
                 "    assert(not pcall(world.place_player,0,high-4,high-9))\n"
                 "  elseif t=='3' then\n"
                 "    assert(p.x==high-5 and p.y==high-9)\n"
                 "    world.remove_player(0)\n"
                 "  end\n"
                 "end");
    Session *s = open_game(&game, true, false);
    for (int i = 0; i < 3; ++i)
        assert(session_seal(s));
    assert(!s->world.players[0].spawned);
    close_game(&game, s);
}

// A cursor can manipulate props before a character exists. Removing an absent
// character and sending a custom tap must both leave a live drag intact.
static void cursor_only(bool signed_world) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local block = asset.prop{width=8,height=8}\n"
                 "function game.on_tick(t)\n"
                 "  local p = world.player[0]\n"
                 "  assert(not p.x)\n"
                 "  if t=='1' then world.spawn(block,150,450)\n"
                 "  elseif t=='3' then world.remove_player(0)\n"
                 "  elseif t=='4' then assert(p.input.op=='custom' and p.input.tap)\n"
                 "  elseif t=='5' then assert(p.input.op=='drag')\n"
                 "  elseif t=='6' then world.input[0]={op='custom'} end\n"
                 "end");
    Session *s = open_game(&game, signed_world, false);
    assert(session_input(s, 0, (Input){150, 450, IDLE, 1, 0, 0}) && session_seal(s));
    const Snapshot *v = session_view(s, UINT64_MAX);
    assert(!v->players[0].spawned && v->frame.slots[0].radius);
    assert(v->frame.slots[0].x == 150 && v->frame.slots[0].y == 450);
    assert(session_input(s, 0, (Input){150, 450, GRAB, 1, 1, 0}) && session_seal(s));
    assert(rigid_grip(&s->world, 0).id);
    assert(session_input(s, 0, (Input){160, 450, DRAG, 1, 0, 0}) && session_seal(s));
    assert(rigid_grip(&s->world, 0).id);
    Input tap = {.op = CUSTOM, .radius = 1, .action = 2};
    if (signed_world)
        tap.x = -10000; // A custom action is independent of the cursor's grid.
    assert(session_input(s, 0, tap));
    assert(session_seal(s) && session_seal(s));
    assert(!s->world.players[0].spawned && rigid_grip(&s->world, 0).id);
    // Lua replaces the new grab with a tap that preserves the old grip.
    // Neither the pending target nor a retry may steer that grip.
    Input grab = {200, 450, GRAB, 1, 3, 0};
    for (int i = 0; i < 2; ++i) {
        assert(session_grab(s, 0, grab, (Origin){220 + i, 460}) && session_seal(s));
        Input held = s->controls[0].latest;
        assert(held.op == DRAG && held.x == 160 && held.y == 450);
    }
    close_game(&game, s);
}

// A script can pick up a different prop while the client is still waiting
// for confirmation. A retry belongs to the first pickup only.
static void replaced_grip(bool signed_world) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local block = asset.prop{width=8,height=8}\n"
                 "function game.on_tick(t)\n"
                 "  if t=='1' then\n"
                 "    world.spawn(block,150,450)\n"
                 "    world.spawn(block,250,450)\n"
                 "  elseif t=='3' then world.input[1]={op='custom'}\n"
                 "  elseif t=='5' then world.input[1]={op='grab',x=250,y=450} end\n"
                 "end");
    Session *s = open_game(&game, signed_world, false);
    assert(session_input(s, 1, (Input){.radius = 1}) && session_seal(s));
    Input grab = {150, 450, GRAB, 1, 1, 0};
    assert(session_grab(s, 1, grab, (Origin){160, 450}) && session_seal(s));
    unsigned first = rigid_grip(&s->world, 1).id;
    assert(first && session_seal(s));
    // A keyboard tap interrupted the drag without replacing it.
    Input held;
    assert(session_grab(s, 1, grab, (Origin){165, 450}) && session_seal(s));
    assert(rigid_resume_drag(&s->world, 1, &held) && held.x == 165 && held.y == 450);
    assert(session_seal(s));
    unsigned second = rigid_grip(&s->world, 1).id;
    assert(second && second != first);
    assert(session_grab(s, 1, grab, (Origin){170, 450}) && session_seal(s));
    assert(rigid_resume_drag(&s->world, 1, &held) && held.x == 250 && held.y == 450);
    close_game(&game, s);
}

// A generated piece reserves space before the solver installs its pixels.
static void pending(void) {
    Game game = {0};
    assert(game_load("tests/generator/assets", GAME_HOST, &game));
    check(&game, "function game.on_start()\n"
                 "  assert(world.cell(8,20)=='air' and world.player_fits(8,20)==false)\n"
                 "  assert(world.player_fits(12,20))\n"
                 "  assert(world.chunk_request(896,0) and world.chunk_request(960,0))\n"
                 "  world.place_player(0,5000,500)\n"
                 "end\n"
                 "function game.on_tick(t)\n"
                 "  if t=='2' then world.remove_player(0) end\n"
                 "  if t=='3' then\n"
                 "    assert(not world.player[0].x and world.cell(960,16)=='air')\n"
                 "    assert(world.player_fits(960,16)==false and world.player_fits(961,16))\n"
                 "  end\n"
                 "end");
    Session *s = open_game(&game, true, true);
    assert(s->world.pending_props[0] && session_seal(s));
    // The icicle is anchored in the neighboring tile at x=959. Both
    // tiles arrive in sleeping storage after the character has left.
    assert(s->world.origin.x > 960 && session_seal(s) && session_seal(s));
    close_game(&game, s);
}

// Move a loaded grid far enough that its starting columns and a prop sleep.
static void sleeping(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game,
          "local block=asset.prop{width=6,height=6,damage_group=3}; local id; function "
          "game.on_tick(t) "
          "if t=='1' then id=world.spawn(block,110,400);world.spawn_material('rock',100,400); "
          "assert(world.chunk_request(4000,400)) world.place_player(0,317,571) "
          "elseif t=='2' then world.place_player(0,3180,500) "
          "elseif t=='3' then "
          "assert(#world.props{group=2}==0); local p=world.props{group=3}[1]; "
          "assert(p.frozen and not p.ref and p.instance==id); "
          "assert(world.player_fits(110,400)==false and world.player_fits(120,400)) "
          "assert(world.cell(100,400)=='rock' and world.cell(10,10)=='air'); "
          "local found=0; for _,o in ipairs(world.chunks()) do "
          "if o.x==64 and o.y==384 then found=found+1 end end;assert(found==1); "
          "assert(#world.chunk(10,10)==4096 and world.cell(4000,400)=='air');world.destroy(id) "
          "elseif t=='4' then assert(#world.props()==0) end end");
    Session *s = open_game(&game, true, true);
    assert(session_input(s, 0, (Input){.radius = 1}) && session_seal(s));
    assert(session_seal(s) && s->world.origin.x > 128);
    assert(session_seal(s) && session_seal(s));
    close_game(&game, s);
}

// Both slots start in one world, then their spawn coordinates split the solvers.
static void split(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "world.layout = {initial={0,384,3200,256}}\n"
                 "local block=asset.prop{width=6,height=6}\n"
                 "local target=asset.prop{width=6,height=6,damage_group=255}\n"
                 "function game.on_start() "
                 "world.place_player(0,297,495);world.place_player(1,2997,495) end\n"
                 "function game.on_tick(t)\n"
                 " if t=='2' then\n"
                 "  assert(world.player[0].x==297 and world.player[1].x==2997)\n"
                 "  world.spawn_material('rock',200,450);world.spawn_material('wood',2900,450)\n"
                 "  world.spawn(block,220,450);world.spawn(target,2920,450)\n"
                 " elseif t=='3' then\n"
                 "  assert(world.cell(200,450)=='rock' and world.cell(2900,450)=='wood')\n"
                 "  local seen={}; for _,o in ipairs(world.chunks()) do\n"
                 "   local k=o.x..','..o.y;assert(not seen[k]);seen[k]=true\n"
                 "  end\n"
                 "  local p=world.props(); assert(#p==2 and p[1].x<300 and p[2].x>2900)\n"
                 "  local selected=world.props{group=255}\n"
                 "  assert(#selected==1 and selected[1].instance==p[2].instance)\n"
                 "  world.apply_force(selected[1].ref,10,0)\n"
                 " elseif t=='4' then\n"
                 "  local p=world.props(); assert(p[1].vx==0 and p[2].vx>0)\n"
                 " end\n"
                 "end");
    Session *s = open_game(&game, true, true);
    assert(session_input(s, 1, (Input){.radius = 1}));
    for (int i = 0; i < 4; ++i) {
        assert(session_seal(s));
        assert(frontier_world(s, 0) != frontier_world(s, 1));
    }
    close_game(&game, s);
}

// A drained scheduler can be restored without closures. Old IDs must stay
// stale, and subsequent IDs must agree with uninterrupted play.
static Session *checkpoint_game(Game *game) {
    assert(game_load("tests/assets", GAME_HOST, game));
    check(game, "function game.on_start()\n"
                " game.state = tostring(timer.after(2,function() end))\n"
                " timer.after(2,function() end)\n"
                "end\n"
                "function game.on_player_join(slot) assert(net.lobby.tick=='1') end\n"
                "function game.on_tick(t)\n"
                " if t=='3' then\n"
                "  assert(world.player[2] and net.lobby.count==2)\n"
                "  for _,job in ipairs(timer.work_slice({0,1,2,3},1)) do\n"
                "   world.spawn_material('rock',100+job,400)\n"
                "  end\n"
                "  local id=timer.after(1,function() game.state = 'fired' end)\n"
                "  assert(not timer.cancel(tonumber(game.state)))\n"
                "  game.state = tostring(id)\n"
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
    // The restored tick selects the same job without a saved cursor.
    int tile = sim_tile(103, 400), cell = sim_index(103, 400);
    assert(s->world.cells[tile][cell] == ROCK && peer->world.cells[tile][cell] == ROCK);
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

// A damage handler runs after the new zone layout is already in use.
static void zone_rollback(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "local farm\n"
                 "function game.on_start()\n"
                 " farm=world.add_active_zone(0,0,1,1)\n"
                 " world.damage_sources.players='burn'\n"
                 " function world.damage_handlers.players() error('burn') end\n"
                 "end\n"
                 "function game.on_tick(t)\n"
                 " if t=='2' then\n"
                 "  assert(world.remove_active_zone(farm))\n"
                 "  world.add_active_zone(256,256,1,1)\n"
                 " end\n"
                 "end");
    Session *s = open_game(&game, false, true);
    assert(session_seal(s));
    sim_place_player(&s->world, 0, (Player){.burning = true}, (Origin){50, 60});
    assert(!session_seal(s) && s->verified == 1 && s->world.tick == 2);
    const ActiveZones *zones = &s->script_state->zones;
    assert(zones->count == 1 && zones->serial == 1 && zones->items[0].id == 1);
    close_game(&game, s);
}

static void timers(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    check(&game, "assert(not pcall(timer.after,1,error)); function game.on_start() "
                 "local farm=world.add_active_zone(0,0,1,1) "
                 "timer.every(5,function(id,tick) game.state = game.state..tick end) "
                 "timer.after(30,function() world.place_player(0,90,110); "
                 "assert(world.remove_active_zone(farm)); world.add_active_zone(100,100,1,1); "
                 "world.spawn_material('rock',100,100); "
                 "assert(world.chunk_request(1600,100)); error('test') end) end");
    assert(game_start_world(&game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
    game_play_attach(&game, s);
    for (int i = 1; i < 30; ++i)
        assert(session_seal(s));
    assert(!session_seal(s) && s->verified == 29 && !s->world.players[0].spawned &&
           s->world.cells[sim_tile(100, 100)][sim_index(100, 100)] == AIR &&
           s->world.activity.wait[sim_tile(1600, 100)] == COLD);
    const ActiveZones *zones = &s->script_state->zones;
    assert(zones->count == 1 && zones->serial == 1 && zones->items[0].id == 1 &&
           zones->items[0].bounds.left == 0);
    assert(s->script_state->size == 9 && !memcmp(s->script_state->bytes, "510152025", 9));
    session_close(s);
    game_close(&game);
    free(s);
}

int main(void) {
    map_state();
    sleeping_map_digest();
    map_deadlines();
    large_zone();
    distant_zones();
    zone_travel();
    visit_zone();
    zone_checkpoint();
    zone_rollback();
    checkpoint();
    timers();
    limits();
    large_forces();
    cursor_only(false);
    cursor_only(true);
    replaced_grip(false);
    replaced_grip(true);
    pending();
    sleeping();
    split();
    lobby_view();
    client();
    prefetch(false);
    prefetch(true);
    host(false);
    host(true);
}
