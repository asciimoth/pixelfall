#include "game_data.h"
#include "material_ids.h"
#include "frontier.h"
#include "game_local.h"
#include "game_material.h"
#include "game_play.h"
#include "map_loader.h"
#include "rigid.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static Session *start(Game *game, const char *path) {
    Session *s = calloc(1, sizeof *s);
    assert(s && game_load(path, GAME_HOST, game) && game_start_world(game, 7));
    assert(session_init_assets(s, 7, true, ON_DEMAND, false, game->textures));
    game_play_attach(game, s);
    assert(session_seal(s));
    return s;
}

static void finish(Session *s, Game *game) {
    session_close(s);
    game_close(game);
    free(s);
}

static lua_State *topic(Game *game, const char *name) {
    MessageSpan key = {(const uint8_t *)name, strlen(name)};
    MessageSpan bytes = replica_get(game_play_replica(game), key);
    assert(bytes.size);
    lua_State *L = game->lua;
    game_data_decode(L, bytes);
    return L;
}

static int value(Game *game, const char *name, const char *field) {
    lua_State *L = topic(game, name);
    if (field)
        lua_getfield(L, -1, field);
    assert(lua_type(L, -1) == LUA_TNUMBER);
    int result = lua_tointeger(L, -1);
    lua_pop(L, field ? 2 : 1);
    return result;
}

static bool press(void *queue, Input in) {
    Session *s = queue;
    in.action = s->controls[0].accepted + 1;
    return session_input(s, 0, in);
}

static void click(Session *s, Game *game, int x, int y) {
    GameLocal local = {.game = game, .press = press, .queue = s};
    GameEvent e = {.kind = "button_down", .button = 1, .size = session_viewport(VIEW_W)};
    e.camera = session_free_camera((Origin){0}, game->camera.center);
    e.x = x - e.camera.left;
    e.y = y - e.camera.top + game->top;
    bool quit = false;
    assert(game_local_event(&local, &e, &quit) && !quit);
}

static void reservoirs(void) {
    Game game = {0};
    Session *s = start(&game, "demos/reservoirs");
    // Reverse both pumps and exercise the two limits on selectable depth.
    click(s, &game, 160, 448);
    click(s, &game, 288, 571);
    for (int i = 0; i < 480; ++i)
        assert(session_seal(s));
    assert(!s->world.players[0].spawned);
    assert(abs(value(&game, "depth.1", NULL) - 104) <= 1);
    assert(abs(value(&game, "depth.2", NULL) - 12) <= 1);
    assert(abs(value(&game, "depth.3", NULL) - 62) <= 1);
    assert(abs(value(&game, "depth.4", NULL) - 84) <= 1);
    assert(sim_at(&s->world, 160, 512) == WATER && sim_at(&s->world, 288, 512) == AIR);
    finish(s, &game);
}

static void salvage(void) {
    Game game = {0};
    Session *s = start(&game, "demos/salvage");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    assert(rigid_stats(&s->world).bodies == 3);
    // Pressing the title bar must not activate the magnet.
    click(s, &game, 320, 319);
    Input sample;
    assert(game_local_sample(&local, 1, 0, false, true, &sample));
    assert(!(sample.controls & MOVE_UP));
    for (int step = 2; step < 360; ++step) {
        Input held;
        assert(game_local_sample(&local, step, 0, true, false, &held));
        assert(session_input(s, 0, held) && session_seal(s));
    }
    assert(value(&game, "saved", NULL) == 3 && !rigid_stats(&s->world).bodies);
    bool quit = false;
    GameEvent restart = {.kind = "key_down", .key = "R"};
    assert(game_local_event(&local, &restart, &quit) && !quit && session_seal(s));
    assert(!value(&game, "saved", NULL) && rigid_stats(&s->world).bodies == 3);

    // Salvage uses Up for the magnet. Losing input must not create a
    // hidden magnet at the world origin after the cursor times out.
    Input magnet = {140, 408, IDLE, 1, 0, MOVE_UP};
    for (int i = 0; i < 2; ++i)
        assert(session_input(s, 1, magnet) && session_seal(s));
    for (int i = 0; i < 2; ++i) {
        assert(session_seal(s));
        Input held = session_view(s, UINT64_MAX)->frame.slots[1];
        assert(held.controls == MOVE_UP && held.x == magnet.x && held.y == magnet.y);
    }
    assert(session_seal(s));
    assert(!session_view(s, UINT64_MAX)->frame.slots[1].radius);
    finish(s, &game);
}

static void gallery(void) {
    Game game = {0};
    Session *s = start(&game, "demos/gallery");
    click(s, &game, VIEW_W, 492);
    assert(!s->controls[0].latest.action);
    click(s, &game, 456, 492);
    for (int i = 0; i < HZ; ++i)
        assert(session_seal(s));
    assert(value(&game, "score.0", NULL) == 1 && value(&game, "round", "number") == 2);
    assert(value(&game, "round", "lane") != 2);
    // The next fuse expires without an arrow. Advance without awarding points.
    for (int i = 0; i < 3 * HZ; ++i)
        assert(session_seal(s));
    assert(value(&game, "score.0", NULL) == 1 && value(&game, "round", "number") == 3);
    finish(s, &game);
}

static void courier(void) {
    Game game = {0};
    Session *s = start(&game, "demos/courier");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    // Without jumping the runner misses the first roof and returns to the depot.
    for (int i = 0; i < 100; ++i)
        assert(session_seal(s));
    assert(value(&game, "route.0", "falls") == 1);
    assert(!value(&game, "route.0", "deliveries"));
    // Automatic jumping must work in both directions.
    for (int i = 0; i < 720; ++i) {
        Input held;
        assert(game_local_sample(&local, 102 + i, 0, true, false, &held));
        assert(session_input(s, 0, held) && session_seal(s));
    }
    assert(value(&game, "route.0", "deliveries") == 2);
    assert(value(&game, "route.0", "falls") == 1);

    // The host replaces Up (auto-jump) with its own steering every tick.
    // Only the script's direction should survive the input timeout.
    for (int i = 0; i < 2; ++i)
        assert(session_input(s, 1, (Input){.radius = 1, .controls = MOVE_UP}) && session_seal(s));
    for (int i = 0; i < 3; ++i)
        assert(session_seal(s));
    assert(!s->controls[1].latest.radius);
    assert(s->world.previous[1].controls == WALK_RIGHT);
    finish(s, &game);
}

static void spillway(void) {
    Game game = {0};
    Session *s = start(&game, "demos/spillway");
    click(s, &game, 128, 420); // Reinforced foot
    assert(session_seal(s));
    click(s, &game, 320, 420); // Oil outlet
    for (int i = 0; i < HZ; ++i)
        assert(session_seal(s));
    assert(value(&game, "level.1", NULL) == 1800);
    assert(value(&game, "level.2", NULL) < 1800);
    PieceInfo piece;
    int tanks = 0;
    for (int i = 0; rigid_piece(&s->world, i, &piece); ++i) {
        if (!piece.liquid)
            continue;
        ++tanks;
        assert(piece.anchored);
        assert(piece.pixels == 64 * 32 - (piece.liquid == OIL ? 11 : 0));
    }
    assert(tanks == 3);
    GameLocal local = {.game = &game, .press = press, .queue = s};
    GameEvent refill = {.kind = "key_down", .key = "R"};
    bool quit = false;
    assert(game_local_event(&local, &refill, &quit) && !quit);
    assert(session_seal(s) && session_seal(s));
    assert(value(&game, "level.2", NULL) == 1800);
    assert(rigid_stats(&s->world).bodies == 11);
    finish(s, &game);
}

static void sonar(void) {
    Game game = {0};
    Session *s = start(&game, "demos/sonar");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    // Ping the top left corner twice. The duplicate costs nothing.
    GameEvent ping = {
        .kind = "button_down", .button = 1, .size = session_viewport(VIEW_W), .x = 88, .y = 60};
    bool quit = false;
    for (int i = 0; i < 2; ++i)
        assert(game_local_event(&local, &ping, &quit) && !quit);
    assert(session_seal(s));
    lua_State *L = topic(&game, "board");
    lua_getfield(L, -1, "answer");
    assert(lua_isnil(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, -1, "pings");
    assert(lua_objlen(L, -1) == 1);
    lua_rawgeti(L, -1, 1);
    lua_getfield(L, -1, "range");
    assert(lua_tointeger(L, -1) == 12);
    lua_pop(L, 4);

    // The automatic solver can finish from that clue using the public board.
    for (int step = 1; step <= 2; ++step) {
        Input held;
        assert(game_local_sample(&local, step * HZ, 0, true, false, &held));
        assert(session_seal(s));
    }
    L = topic(&game, "board");
    lua_getfield(L, -1, "answer");
    lua_getfield(L, -1, "x");
    lua_getfield(L, -2, "y");
    assert(lua_tointeger(L, -2) == 6 && lua_tointeger(L, -1) == 6);
    lua_pop(L, 4);
    GameEvent next = {.kind = "key_down", .key = "R"};
    assert(game_local_event(&local, &next, &quit) && !quit && session_seal(s));
    assert(value(&game, "board", "round") == 2);
    finish(s, &game);
}

static void quilt(void) {
    Game game = {0};
    Session *s = start(&game, "demos/quilt");
    assert(rigid_stats(&s->world).bodies == 25);
    // Paint the first cell red and stitch the last patch. A second edit to
    // the same square in this tick must not overwrite the first placement.
    click(s, &game, 295, 630);
    click(s, &game, 108, 412);
    click(s, &game, 531, 611);
    click(s, &game, 110, 630);
    click(s, &game, 108, 412);
    click(s, &game, 531, 611);
    assert(session_seal(s));
    for (int i = 0; i < 2; ++i) {
        if (i) {
            click(s, &game, 492, 572);
            assert(session_seal(s));
        }
        assert(rigid_stats(&s->world).bodies == 25);
        lua_State *L = topic(&game, "patch.25");
        lua_getfield(L, -1, "pixels");
        size_t length;
        const char *pixels = lua_tolstring(L, -1, &length);
        assert(pixels && length == 64 && pixels[0] == (i ? 'N' : 'o'));
        // The private image handle is already released. Check the visible prop.
        Snapshot *v = &s->views[0];
        rigid_draw(&s->world, v->cells, &v->overlay);
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 40; ++x) {
                Texel texel = session_texel(v, 492 + x, 572 + y);
                assert(skin_resolve(&v->overlay.skins, game.textures, texel) ==
                       pixels[y / 5 * 8 + x / 5]);
            }
        lua_pop(L, 2);
    }
    finish(s, &game);
}

static void survey(void) {
    Game game = {0};
    Session *s = start(&game, "demos/survey");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    GameEvent drill = {
        .kind = "button_down", .button = 1, .size = session_viewport(VIEW_W), .x = 584, .y = 96};
    bool quit = false;
    // Request the eighth core twice while its four chunks are still cold.
    assert(s->world.activity.wait[sim_tile(1756, 384)] == COLD);
    for (int i = 0; i < 2; ++i)
        assert(game_local_event(&local, &drill, &quit) && !quit);
    assert(session_seal(s));
    lua_State *L = topic(&game, "core.8");
    lua_getfield(L, -1, "loading");
    assert(lua_toboolean(L, -1));
    lua_pop(L, 2);
    for (int i = 0; i < 10; ++i)
        assert(session_seal(s));
    L = topic(&game, "core.8");
    lua_getfield(L, -1, "cells");
    size_t length;
    const char *cells = lua_tolstring(L, -1, &length);
    assert(cells && length == 8 * 256);
    int oil = 0, water = 0;
    for (int i = 0; i < 8 * 256; ++i) {
        assert(cells[i] == sim_at(&s->world, 1756 + i % 8, 384 + i / 8));
        oil += cells[i] == OIL;
        water += cells[i] == WATER;
    }
    lua_pop(L, 2);
    assert(oil > 0 && water > 0);
    assert(value(&game, "core.8", "oil") == oil && value(&game, "core.8", "water") == water);
    assert(s->world.activity.wait[sim_tile(1692, 384)] == COLD);
    finish(s, &game);
}

static void halves(void) {
    Game game = {0};
    Session *s = start(&game, "demos/halves");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    // The rim is out of bounds. One row lower leaves a very thin lid.
    click(s, &game, 194, 470);
    assert(!game_play_pending(&game));
    click(s, &game, 194, 471);
    click(s, &game, 194, 512);
    assert(session_seal(s) && session_seal(s));
    assert(value(&game, "round", "done") == 1 && rigid_stats(&s->world).bodies == 4);
    for (int step = 1; step <= 2; ++step) {
        Input held;
        assert(game_local_sample(&local, step * HZ, 0, true, false, &held));
        assert(session_seal(s) && session_seal(s));
    }
    assert(value(&game, "round", "done") == 3 && rigid_stats(&s->world).bodies == 6);
    lua_State *L = topic(&game, "round");
    lua_getfield(L, -1, "vases");
    for (int i = 1; i <= 3; ++i) {
        lua_rawgeti(L, -1, i);
        lua_getfield(L, -1, "lid");
        lua_getfield(L, -2, "base");
        int lid = lua_tointeger(L, -2), base = lua_tointeger(L, -1);
        assert(lid > 0 && base > 0);
        assert(i == 1 ? lid <= 24 && base > 500 : abs(lid - base) <= 24);
        lua_pop(L, 3);
    }
    lua_pop(L, 2);
    GameEvent next = {.kind = "key_down", .key = "R"};
    bool quit = false;
    assert(game_local_event(&local, &next, &quit) && !quit);
    assert(session_seal(s) && session_seal(s));
    assert(value(&game, "round", "number") == 2 && !value(&game, "round", "done"));
    assert(rigid_stats(&s->world).bodies == 3);
    finish(s, &game);
}

static int count_cells(const World *w, PropRect area, uint8_t material) {
    int count = 0;
    for (int y = area.y; y < area.y + area.height; ++y)
        for (int x = area.x; x < area.x + area.width; ++x)
            count += sim_at(w, x - w->origin.x, y - w->origin.y) == material;
    return count;
}

static Session *start_scene(Game *game, const char *path, unsigned members) {
    Session *s = calloc(1, sizeof *s);
    assert(s && game_load(path, GAME_HOST, game));
    assert(game_start_world(game, game->seed));
    assert(session_init_assets(s, game->seed, members == 1, ON_DEMAND, false, game->textures));
    game_play_attach(game, s);
    assert(frontier_open(s));
    s->members = members;
    return s;
}

static void falling_props(void) {
    Game game = {0};
    Session *s = start_scene(&game, "experiments/falling_props", 1);
    const World *w = &s->world;
    uint8_t sand = game_material_find(game.lua, w->mat, "sand");
    uint8_t burning = game_material_find(game.lua, w->mat, "burning_powder");
    // Probe beneath the upper west pond and around the coal and lava chamber.
    PropRect below_pond = {155, 198, 69, 28};
    PropRect hot_pocket = {515, 390, 114, 130};
    for (int i = 0; i < 12; ++i)
        assert(session_seal(s));
    assert(!count_cells(w, below_pond, w->mat->liquid) && !count_cells(w, hot_pocket, burning));
    int initial_sand = count_cells(w, below_pond, sand);
    int mushrooms = 0;
    PieceInfo piece;
    for (int i = 0; rigid_piece(w, i, &piece); ++i)
        mushrooms += piece.background && piece.anchored;
    assert(mushrooms > 0);

    bool drained = false, sediment = false, ignition = false;
    int peak_falling = 0;
    for (int tick = 13; tick <= 132; ++tick) {
        assert(session_seal(s));
        const Input input = w->previous[0];
        if ((tick - 13) % 3 == 0)
            assert(input.op == CUSTOM && input.radius == 32);
        else
            assert(input.op == IDLE);
        const Player *player = &w->players[0];
        assert(player->spawned && w->origin.x + player->x / SUBCELL == 381);
        assert(abs(w->origin.y + player->y / SUBCELL - 310) <= 1);
        drained |= count_cells(w, below_pond, w->mat->liquid) > 0;
        sediment |= count_cells(w, below_pond, sand) > initial_sand;
        ignition |= count_cells(w, hot_pocket, burning) > 0;
        int falling = 0;
        for (int i = 0; rigid_piece(w, i, &piece); ++i)
            falling += !piece.background && !piece.anchored && piece.enabled && piece.vy > 0.5f;
        if (falling > peak_falling)
            peak_falling = falling;
    }
    assert(drained && sediment && ignition && peak_falling >= 25);
    finish(s, &game);
}

static void floodworks(void) {
    Game game = {0};
    Session *s = start_scene(&game, "experiments/floodworks", 1);
    const World *w = &s->world;
    uint8_t oil = game_material_find(game.lua, w->mat, "oil");
    PropRect dock = {369, 468, 140, 34}; // Above the harbor's original waterline.
    for (int i = 0; i < 12; ++i)
        assert(session_seal(s));
    assert(!count_cells(w, dock, w->mat->liquid) && !count_cells(w, dock, oil));
    unsigned spills = 0;
    while (s->verified < 360) {
        assert(session_seal(s));
        spills += w->transfers.spills;
    }
    assert(count_cells(w, dock, w->mat->liquid) > 500);
    assert(count_cells(w, dock, oil) > 500 && spills > 0);
    finish(s, &game);
}

static void sawmill_fire(void) {
    Game game = {0};
    Session *s = start_scene(&game, "experiments/sawmill_fire", 1);
    const World *w = &s->world;
    uint8_t smoke = game_material_find(game.lua, w->mat, "smoke");
    uint8_t water = game_material_find(game.lua, w->mat, "water");
    uint8_t wood = game_material_find(game.lua, w->mat, "wood");
    PropRect mill = {280, 309, 200, 207}; // The central mill below the cistern.
    uint64_t support = 0;
    bool collapse = false;
    while (s->verified < 350) {
        assert(session_seal(s));
        support += w->work.support_visits;
        if (s->verified == 180) {
            assert(count_cells(w, mill, smoke) > 0);
            assert(!count_cells(w, mill, water));
        }
        PieceInfo p;
        for (int i = 0; !collapse && rigid_piece(w, i, &p); ++i)
            collapse = !p.instance && p.material == wood && p.pixels > 30;
    }
    assert(count_cells(w, mill, water) > 500 && support > 100000 && collapse);
    finish(s, &game);
}

static void survey_expedition(void) {
    Game game = {0};
    Session *s = start_scene(&game, "experiments/survey_expedition", 7);
    const Origin west = {-1472, 448};
    bool three_grids = false;
    for (int tick = 1; tick <= 560; ++tick) {
        assert(session_seal(s));
        const World *home = frontier_world(s, 0);
        const World *left = frontier_world(s, 1), *right = frontier_world(s, 2);
        three_grids |= left != right && left != home && right != home;
        if (tick == 90 || tick == 315 || tick == 560) {
            assert(left == home && right == home);
        } else if (tick == 150 || tick == 450) {
            assert(left != right);
            assert(left->players[1].spawned && right->players[2].spawned);
            assert(left->origin.x + left->players[1].x / SUBCELL < -1480);
            assert(right->origin.x + right->players[2].x / SUBCELL > 2232);
            assert(frontier_view(s, 1)->players[1].spawned);
            assert(frontier_view(s, 2)->players[2].spawned);
        }
        if (tick == 315 || tick == 560) {
            const uint8_t *cells;
            uint8_t uniform;
            assert(frontier_chunk(s, west, &cells, &uniform) == CHUNK_READY);
        }
    }
    assert(three_grids);
    finish(s, &game);
}

// Flood the air with a player-sized rectangle. Reaching the landmarks by
// flight must not depend on the travel shortcuts, digging or moving water.
static void depths(uint64_t seed) {
    enum { LEFT = -832, TOP = 512, WIDTH = 2048, HEIGHT = 1152, COUNT = WIDTH * HEIGHT };
    Game game = {0};
    assert(game_load("demos/depths", GAME_HOST, &game) && game_start_world(&game, seed));
    MapStart init = {.source = map_source(game.textures)};
    MapLoader *loader = map_loader_open(seed_systems(seed).map, ON_DEMAND, &init);
    assert(loader);
    for (int y = TOP; y < TOP + HEIGHT; y += TILE)
        for (int x = LEFT; x < LEFT + WIDTH; x += TILE)
            assert(map_loader_queue(loader, (MapRequest){.origin = {x, y}, .age = LOAD_TICKS}));
    MapBatch batch;
    assert(map_loader_step(loader, NULL, 0, &batch) && batch.count == COUNT / (TILE * TILE));

    // Each obstacle excludes the top-left positions that would overlap it.
    enum { CLEAR, BLOCKED, REACHED };
    uint8_t *cells = calloc(COUNT, 1);
    int *queue = malloc(COUNT * sizeof *queue);
    assert(cells && queue);
    int gardens = 0, chests = 0, crystals = 0, carts = 0, water = 0, sand = 0;
    for (size_t i = 0; i < batch.count; ++i) {
        const MapChunk *c = batch.chunks[i];
        if (c->props) {
            for (size_t j = 0; j < c->props->count; ++j) {
                PropRect b = c->props->items[j].bounds;
                int x = c->origin.x + b.x, y = c->origin.y + b.y;
                gardens += y < 864;
                chests += y >= 864 && y < 1248 && x >= -192 && x < 960;
                crystals += x < 0 && y >= 1248;
                carts += x >= 768 && y >= 1440;
            }
        }
        for (int k = 0; k < TILE * TILE; ++k) {
            // Count only the new pool west of the shaft, excluding the reef.
            int wx = c->origin.x + k % TILE, wy = c->origin.y + k / TILE;
            if (wx >= 6 && wx < 208 && wy >= 704 && wy < 796) {
                water += c->cells[k] == WATER;
                sand += c->cells[k] == GRAIN;
            }
            if (c->cells[k] == AIR)
                continue;
            int x = wx - LEFT, y = wy - TOP;
            int width = x < PLAYER_W ? x + 1 : PLAYER_W;
            for (int j = 0; j < PLAYER_H && j <= y; ++j)
                memset(cells + (y - j) * WIDTH + (x + 1 - width), BLOCKED, width);
        }
    }
    assert(gardens && chests && crystals && carts && water && sand);
    map_loader_dispose(&batch);
    map_loader_close(loader);
    game_close(&game);

    static const Origin gates[] = {{320, 627}, {336, 1008}, {-608, 1370}, {1056, 1570}};
    int count = 1;
    queue[0] = (gates[0].y - TOP - PLAYER_H / 2) * WIDTH + gates[0].x - LEFT - PLAYER_W / 2;
    assert(cells[queue[0]] == CLEAR);
    cells[queue[0]] = REACHED;
    for (int i = 0; i < count; ++i) {
        int x = queue[i] % WIDTH, y = queue[i] / WIDTH;
        static const Origin moves[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        for (int d = 0; d < 4; ++d) {
            int nx = x + moves[d].x, ny = y + moves[d].y;
            if ((unsigned)nx > WIDTH - PLAYER_W || (unsigned)ny > HEIGHT - PLAYER_H)
                continue;
            int next = ny * WIDTH + nx;
            if (cells[next] == CLEAR) {
                cells[next] = REACHED;
                queue[count++] = next;
            }
        }
    }
    for (int i = 1; i < 4; ++i) {
        int x = gates[i].x - LEFT - PLAYER_W / 2, y = gates[i].y - TOP - PLAYER_H / 2;
        assert(cells[y * WIDTH + x] == REACHED);
    }
    free(queue);
    free(cells);
}

int main(void) {
    depths(713);
    depths(7);
    falling_props();
    floodworks();
    sawmill_fire();
    survey_expedition();
    reservoirs();
    salvage();
    gallery();
    courier();
    spillway();
    sonar();
    quilt();
    survey();
    halves();
    return 0;
}
