#include "checkpoint.h"
#include "demo.h"
#include "game_material.h"
#include "map.h"
#include "map_loader.h"
#include "stream_check.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static Player hover(int x, int y) {
    return (Player){.spawned = true, .flying = true, .x = x * SUBCELL, .y = y * SUBCELL};
}

static void step(World *w, Input in) {
    Frame frame = {.tick = w->tick + 1, .slots = {in}};
    assert(sim_step(w, &frame, false));
}

// The starting boiler returns steam to the reservoir through its ice ceiling.
// The pipe stays solid while boiling and leaves time to refill after it starts melting.
static void boiler(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, false, demo_textures()));
    demo_place(w, 0);
    uint8_t steel = game_material_find(demo.lua, w->mat, "steel");
    uint8_t molten = game_material_find(demo.lua, w->mat, "molten_steel");
    uint8_t steam = game_material_find(demo.lua, w->mat, "steam");
    uint8_t ice = game_material_find(demo.lua, w->mat, "ice");
    uint8_t lava = game_material_find(demo.lua, w->mat, "lava");
    enum {
        LEFT = 238,
        WIDTH = 24,
        TIP_LEFT = 246,
        TIP_WIDTH = 8,
        LAVA_LEFT = 242,
        LAVA_WIDTH = 16,
        TOP = SURFACE_Y - 41,
        BOTTOM = TOP + 12,
        CEILING = SURFACE_Y - 116
    };
    for (int x = 232; x < 268; ++x) {
        assert(sim_at(w, x, BOTTOM + 1) ==
               (x >= LAVA_LEFT && x < LAVA_LEFT + LAVA_WIDTH ? lava : ROCK));
        assert(sim_at(w, x, BOTTOM + 2) == ROCK);
        assert(sim_at(w, x, BOTTOM) == (x >= TIP_LEFT && x < TIP_LEFT + TIP_WIDTH ? steel : ROCK));
    }
    assert(sim_at(w, 220, CEILING) == ROCK);
    assert(sim_at(w, 279, CEILING) == ROCK);
    for (int x = 221; x < 279; ++x) {
        bool above_pipe = x >= LEFT && x < LEFT + WIDTH;
        bool tooth = above_pipe && (x - LEFT) % 2 == 0;
        assert(sim_at(w, x, TOP) == steel && sim_at(w, x, TOP - 1) == steel);
        assert(sim_at(w, x, TOP - 2) == (tooth ? steel : ice));
        assert(sim_at(w, x, TOP - 3) == (tooth ? ice : WATER));
        assert((sim_at(w, x, TOP + 1) == steel) == above_pipe);
        assert(sim_at(w, x, CEILING - 1) == ice);
        assert(sim_at(w, x, CEILING) == AIR);
    }
    int boils = 0;
    bool uneven = false, condensed = false, fell = false, still_boiling = false;
    bool wet_tooth = false;
    for (int tick = 1; tick <= 60 * HZ; ++tick) {
        step(w, (Input){.radius = 1});
        for (int x = LEFT; x < LEFT + WIDTH; ++x) {
            for (int y = TOP; y < BOTTOM; ++y)
                assert(sim_at(w, x, y) == steel);
            bool boiling = sim_at(w, x, TOP - 2) == steam || sim_at(w, x, TOP - 3) == steam;
            boils += boiling;
            still_boiling |= tick > 55 * HZ && boiling;
        }
        for (int x = TIP_LEFT; x < TIP_LEFT + TIP_WIDTH; ++x) {
            assert(sim_at(w, x, BOTTOM) == steel);
            // The glow should vary across a row even before boiling starts.
            if (!boils)
                uneven |= sim_unit(w, x, BOTTOM).age / HEAT_PER_SHADE !=
                          sim_unit(w, TIP_LEFT, BOTTOM).age / HEAT_PER_SHADE;
        }
        for (int x = 221; x < 279; ++x) {
            condensed |= sim_at(w, x, CEILING) == WATER;
            fell |= condensed && sim_at(w, x, CEILING + 4) == WATER;
        }
        wet_tooth |= sim_at(w, 250, TOP - 2) == steel && sim_at(w, 249, TOP - 2) == WATER &&
                     sim_at(w, 251, TOP - 2) == WATER;
    }
    for (int x = 221; x < 279; ++x) {
        assert(sim_at(w, x, TOP) == steel && sim_at(w, x, TOP - 1) == steel);
        assert(sim_at(w, x, CEILING - 1) == ice);
    }
    for (int x = LEFT; x < LEFT + WIDTH; x += 2)
        assert(sim_at(w, x, TOP - 2) == steel);
    assert(sim_unit(w, LEFT - 1, TOP).age && sim_unit(w, LEFT + WIDTH, TOP).age);
    assert(uneven && boils > 100);
    assert(wet_tooth && condensed && fell && still_boiling);
    assert(sim_unit(w, 250, BOTTOM).age > sim_unit(w, 250, TOP).age);
    for (int y = CEILING; y < TOP; ++y)
        for (int x = 221; x < 279; ++x) {
            uint8_t c = sim_at(w, x, y);
            if (c == WATER || c == steam)
                sim_write(w, x, y, AIR);
        }
    bool melted = false;
    for (int tick = 0; tick < 12 * HZ && !melted; ++tick) {
        step(w, (Input){.radius = 1});
        for (int x = TIP_LEFT; x < TIP_LEFT + TIP_WIDTH; ++x)
            melted |= sim_at(w, x, BOTTOM) == molten;
    }
    assert(melted);

    // Let the melt spread before refilling. The upper pipe should still be solid.
    for (int tick = 0; tick < 3 * HZ; ++tick)
        step(w, (Input){.radius = 1});
    for (int x = LEFT; x < LEFT + WIDTH; ++x)
        assert(sim_at(w, x, TOP + 1) == steel);
    uint8_t hot_floor = sim_unit(w, 250, TOP).age;
    for (int y = TOP - 21; y < TOP - 1; ++y)
        for (int x = 221; x < 279; ++x) {
            uint8_t c = sim_at(w, x, y);
            if (c == AIR || c == steam)
                sim_write(w, x, y, WATER);
        }

    bool resumed = false;
    for (int tick = 0; tick < 10 * HZ; ++tick) {
        step(w, (Input){.radius = 1});
        for (int x = LEFT; x < LEFT + WIDTH; ++x) {
            assert(sim_at(w, x, TOP + 1) == steel);
            resumed |= sim_at(w, x, TOP - 2) == steam || sim_at(w, x, TOP - 3) == steam;
        }
    }
    assert(resumed && sim_unit(w, 250, TOP).age < hot_floor);
    sim_close(w);
}

static void propane_boiler(World *w) {
    enum {
        LEFT = 477,
        RIGHT = 529,
        CENTER = (LEFT + RIGHT) / 2,
        CEILING = SURFACE_Y - 136,
        FLOOR = SURFACE_Y - 91,
        POOL_DEPTH = 16,
        SHELF_WIDTH = 14,
        TIP = SURFACE_Y - 76,
        CHARGE = (RIGHT - LEFT) * POOL_DEPTH - SHELF_WIDTH,
        SOAK = 300 * HZ
    };
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, false, demo_textures()));
    uint8_t liquid = game_material_find(demo.lua, w->mat, "liquid_propane");
    uint8_t gas = game_material_find(demo.lua, w->mat, "propane");
    uint8_t steel = game_material_find(demo.lua, w->mat, "steel");
    uint8_t molten = game_material_find(demo.lua, w->mat, "molten_steel");
    uint8_t lava = game_material_find(demo.lua, w->mat, "lava");
    uint8_t ice = game_material_find(demo.lua, w->mat, "ice");
    uint8_t fire = game_material_find(demo.lua, w->mat, "fire");
    Footprint area = {0};
    sim_include(&area.active, sim_rect(LEFT - 4, CEILING - 4, RIGHT + 3, TIP + 5));
    for (int x = CENTER - 2; x < CENTER + 2; ++x) {
        assert(sim_at(w, x, TIP) == steel);
        assert(sim_at(w, x, TIP + 1) == lava);
    }

    int cooled_peak = 0;
    bool rose = false, condensed = false, dripped = false;
    for (int tick = 1; tick <= SOAK; ++tick) {
        Frame frame = {.tick = w->tick + 1};
        assert(sim_step_room(w, &frame, false, &area));
        int charge = 0;
        for (int x = LEFT; x < RIGHT; ++x) {
            assert(sim_at(w, x, CEILING - 1) == ice);
            assert(sim_at(w, x, FLOOR) == steel && sim_at(w, x, FLOOR + 1) == steel);
            for (int y = CEILING; y < FLOOR; ++y) {
                uint8_t c = sim_at(w, x, y);
                charge += c == liquid || c == gas;
                if (tick > SOAK - 10 * HZ) {
                    rose |= c == gas && y == (CEILING + FLOOR - POOL_DEPTH) / 2;
                    condensed |= c == liquid && y == CEILING;
                    dripped |= c == liquid && y == CEILING + 4;
                }
            }
        }
        assert(charge == CHARGE);
        for (int x = CENTER - 2; x < CENTER + 2; ++x) {
            CellUnit tip = sim_unit(w, x, TIP);
            assert(tip.material == steel && sim_at(w, x, TIP + 1) == lava);
            if (tip.age > cooled_peak)
                cooled_peak = tip.age;
        }
    }
    assert(rose && condensed && dripped);

    // Add heat to the steel alone. The gas can catch if the floor overheats.
    bool ignited = false;
    for (int tick = 0; tick < HZ && !ignited; ++tick) {
        for (int x = CENTER - 2; x < CENTER + 2; ++x) {
            CellUnit shelf = sim_unit(w, x, FLOOR - 1);
            assert(shelf.material == steel);
            if (shelf.age < 224)
                assert(!sim_heat(w, x, FLOOR - 1, 224 - shelf.age));
        }
        Frame frame = {.tick = w->tick + 1};
        assert(sim_step_room(w, &frame, false, &area));
        for (int y = FLOOR - POOL_DEPTH; y < FLOOR - 1; ++y)
            for (int x = LEFT; x < RIGHT; ++x)
                ignited |= sim_at(w, x, y) == fire;
    }
    assert(ignited);
    sim_close(w);

    // With the same lava and steel geometry, a drained boiler runs hotter and melts.
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, false, demo_textures()));
    for (int y = FLOOR - POOL_DEPTH; y < FLOOR; ++y)
        for (int x = LEFT; x < RIGHT; ++x)
            if (sim_at(w, x, y) == liquid)
                sim_write(w, x, y, AIR);
    bool melted = false, hotter = false;
    for (int tick = 0; tick < SOAK && !melted; ++tick) {
        Frame frame = {.tick = w->tick + 1};
        assert(sim_step_room(w, &frame, false, &area));
        for (int x = CENTER - 2; x < CENTER + 2; ++x) {
            CellUnit tip = sim_unit(w, x, TIP);
            hotter |= tip.material == steel && tip.age > cooled_peak;
            melted |= tip.material == molten;
        }
    }
    assert(hotter && melted);
    sim_close(w);
}

static void coal_hopper(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    uint8_t coal = game_material_find(demo.lua, w->mat, "coal");
    uint8_t burning = game_material_find(demo.lua, w->mat, "burning_powder");
    int x = 420, top = SURFACE_Y - 100, outlet = top + 44;
    assert(sim_at(w, x, top) == AIR && sim_at(w, x, top + 5) == coal);
    assert(sim_at(w, x - 30, top) == ROCK && sim_at(w, x + 29, top) == ROCK);
    assert(sim_at(w, x - 5, outlet) == ROCK && sim_at(w, x + 4, outlet) == ROCK);
    assert(sim_at(w, x, outlet) == WOOD);
    for (int i = 0; i < 12; ++i)
        step(w, (Input){0});
    assert(sim_at(w, x, outlet - 1) == coal);
    assert(sim_at(w, x, outlet + 4) == AIR);

    step(w, (Input){x, outlet + 1, HEAT_TOOL, 6, 0, 0});
    assert(sim_at(w, x, outlet) != WOOD);
    bool falling = false;
    for (int tick = 0; tick < 24; ++tick) {
        step(w, (Input){0});
        for (int y = outlet + 8; y < outlet + 24; ++y)
            for (int u = x - 8; u < x + 8; ++u)
                falling |= sim_at(w, u, y) == burning;
    }
    assert(falling);
    sim_close(w);
}

static void mixed_pile(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, false, demo_textures()));
    uint8_t coal = game_material_find(demo.lua, w->mat, "coal");
    uint8_t salt = game_material_find(demo.lua, w->mat, "potassium_salt");
    int x = 354, floor = SURFACE_Y - 76;
    for (int tick = 0; tick < 12; ++tick)
        step(w, (Input){0});
    bool has_coal = false, has_salt = false;
    for (int y = floor - 20; y < floor; ++y) {
        uint8_t c = sim_at(w, x, y);
        assert(c == coal || c == salt);
        has_coal |= c == coal;
        has_salt |= c == salt;
    }
    assert(has_coal && has_salt && sim_at(w, x, floor) == ROCK);
    step(w, (Input){x, floor - 20, HEAT_TOOL, 1, 0, 0});
    for (int tick = 0; tick < 12; ++tick)
        step(w, (Input){0});
    assert(sim_at(w, x, floor) != ROCK);
    sim_close(w);
}

// Travel toward a bridge pier. It should be requested in advance, then
// installed while still asleep. Unrelated tiles stay cold indefinitely.
static void travel(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    int x = 840, y = SURFACE_Y + 211;
    int t = sim_tile(x, y), k = sim_index(x, y);
    assert(w->activity.wait[t] == COLD && !w->cells[t][k]);
    w->players[0] = hover(390, 380);
    Input east = {.radius = 1, .controls = WALK_RIGHT};
    step(w, east);
    assert(w->activity.wait[t] == 1);
    // The heading adds one more column beyond the all-direction halo.
    assert(w->activity.wait[t + 1] == 1 && w->activity.wait[t + 2] == COLD);
    for (int i = LOAD_TICKS; i > 0; --i) {
        step(w, east);
        assert(w->activity.wait[t] == (i == 1 ? 0 : 2) && !w->activity.remaining[t]);
    }
    assert(w->cells[t][k] == ROCK && !sim_marked(&w->work.scanned, t));
    for (int i = 0; i < 30; ++i)
        step(w, east);
    assert(w->activity.remaining[t] && w->activity.wait[TILES - 1] == COLD);
    sim_write(w, x, y, AIR);
    assert(!w->cells[t][k]);
    for (int i = 0; i <= GRACE; ++i)
        step(w, (Input){0});
    assert(!w->activity.remaining[t]);
    step(w, east);
    assert(!w->cells[t][k] && w->activity.remaining[t]);
    sim_close(w);
}

// One due tile supersedes later timers, but a previously cut hole stays open.
// Each missing tile arrives once, including empty tiles outside the forecast.
static void batch(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, SLOW_CHUNKS, true, demo_textures()));
    w->origin = (Origin){-24 * TILE, 5 * TILE};
    memset(w->cells, 0, sizeof w->cells);
    art_reset(&w->wall);
    memset(w->activity.wait, COLD, TILES);
    w->redraw = (TileSet){0};
    sim_rebuild(w);
    int cut = sim_tile(48, 280);
    w->activity.wait[cut] = 0;
    TileSet forecast = {0};
    sim_mark(&forecast, 9);
    map_request(w, &(TileSet){0}, forecast);
    step(w, (Input){0});
    sim_mark(&forecast, 0);
    map_request(w, &(TileSet){0}, forecast);
    sim_mark(&w->excluded, 1);
    w->redraw = (TileSet){0};
    while (w->activity.wait[9] && w->tick <= SLOW_MAX)
        step(w, (Input){0});
    assert(!w->activity.wait[9] && !w->activity.wait[0] && w->activity.wait[1] == COLD);
    assert(sim_at(w, 48, 280) == AIR && sim_at(w, 270, 280) == ROCK);
    assert(sim_count(&w->redraw) == 48 && !sim_marked(&w->redraw, cut));
    assert(w->activity.wait[10] == COLD && !w->rigid);
    w->redraw = (TileSet){0};
    while (w->tick <= SLOW_MAX + 1) {
        step(w, (Input){0});
        assert(!sim_count(&w->redraw) && !w->transfers.added);
    }
    sim_close(w);
}

// Isolate spanning props from activity. Half a boat must never appear.
// Arrivals after a player leaves still complete, in stable order, once.
static void props(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    int y = SURFACE_Y + 300;
    TileSet forecast = {0};
    sim_mark(&forecast, sim_tile(1040, y));
    map_request(w, &(TileSet){0}, forecast);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(w, (Input){0});
    // The demo reserves its harbor boat for endless play. The lake boat
    // still needs its neighboring tile.
    assert(!w->rigid);
    sim_include(&forecast, (TileRect){0, 0, COLS, ROWS});
    map_request(w, &(TileSet){0}, forecast);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(w, (Input){0});
    World *reference = malloc(sizeof *reference);
    assert(reference);
    demo_world(reference, ROOM_SEED);
    assert(!memcmp(reference->cells, w->cells, CELLS) && art_equal(&reference->wall, &w->wall));
    free(reference);
    assert(rigid_stats(w).bodies == 6 + 15);
    assert(rigid_at(w, 1008, y) == WOOD && rigid_at(w, 1040, y) == WOOD);
    assert(rigid_at(w, 1190, SURFACE_Y + 210) == WOOD && rigid_at(w, 2190, 93) == WOOD);
    assert(rigid_at(w, 1828, SURFACE_Y + 275) == WOOD &&
           rigid_at(w, 2240, SURFACE_Y + 301) == WOOD);
    assert(rigid_at(w, 2716, SURFACE_Y + 227) == WOOD);
    // Removing the box is permanent even after another request for its tile.
    step(w, (Input){2240, SURFACE_Y + 301, CUT, 10, 1, 0});
    map_request(w, &forecast, (TileSet){0});
    for (int i = 0; i <= LOAD_TICKS; ++i)
        step(w, (Input){0});
    assert(!rigid_at(w, 2240, SURFACE_Y + 301) && rigid_stats(w).bodies == 5 + 15);
    sim_close(w);
}

// The anchor arrives before the bow. Recover the pending mask on restore,
// then keep the missing boat missing after a successful placement and cut.
static void restore_boat(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    int y = SURFACE_Y + 300;
    TileSet forecast = {0};
    sim_mark(&forecast, sim_tile(1040, y));
    map_request(w, &(TileSet){0}, forecast);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(w, (Input){0});
    for (int pass = 0; pass < 2; ++pass) {
        size_t size;
        uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
        assert(data);
        World *restored = checkpoint_decode(data, size, w->seeds.game, w->tick, false, w->textures);
        free(data);
        assert(restored);
        sim_mark(&forecast, sim_tile(1008, y));
        map_request(w, &(TileSet){0}, forecast);
        map_request(restored, &(TileSet){0}, forecast);
        for (int i = 0; i < LOAD_TICKS; ++i) {
            step(w, (Input){0});
            step(restored, (Input){0});
            assert(w->digest == restored->digest);
        }
        assert(rigid_at(restored, 1040, y) == (pass ? AIR : WOOD));
        sim_close(restored);
        free(restored);
        if (!pass)
            step(w, (Input){1040, y, CUT, 6, 1, 0});
    }
    sim_close(w);
}

static void pyramid(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    w->players[0] = hover(1880, 530);
    for (int i = 0; i < 3 * HZ; ++i)
        step(w, (Input){.radius = 1});
    for (int row = 0; row < 5; ++row)
        for (int i = 0; i < 5 - row; ++i)
            assert(rigid_foreground_at(w, 1932 + row * 5 + 10 * i, 561 - row * 10) == WOOD);
    sim_close(w);
}

// A player can place a background box on the first half of the boat's
// footprint before the other half arrives. The live box must win.
static void occupied_boat(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    int y = SURFACE_Y + 300;
    TileSet forecast = {0};
    sim_mark(&forecast, sim_tile(1040, y));
    map_request(w, &(TileSet){0}, forecast);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(w, (Input){0});
    step(w, (Input){1040, y, SPAWN_BOX(8), 8, 1, BACKGROUND_PROP});
    assert(w->rigid && rigid_at(w, 1040, y) == WOOD);
    assert(w->activity.wait[sim_tile(1008, y)] == 1);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(w, (Input){0});
    assert(!w->activity.wait[sim_tile(1008, y)] && !rigid_at(w, 1008, y));
    assert(rigid_at(w, 1040, y) == WOOD && !rigid_foreground_at(w, 1040, y));
    sim_close(w);
}

// Exercise both recovery paths and obstruct a generated prop with an avatar.
// No damage or buried collision pixels, even with a partial subcell at the edge.
static void teleport(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    DemoHits events;
    demo_track_damage(w, &events);
    w->players[0] = hover(2520, SURFACE_Y + 306);
    w->players[1] = hover(1650, 975);
    w->players[1].x++;
    w->players[2] = hover(1188, SURFACE_Y + 204);
    // A live wall under a fourth avatar forces a different escape pocket.
    w->players[3] = hover(1740, 975);
    sim_write(w, 1740, 975, WOOD);
    sim_write(w, 2510, 700, WOOD);
    for (int tick = 1; tick <= LOAD_TICKS + 1; ++tick) {
        Frame f = {.tick = tick};
        for (int i = 0; i < 4; ++i)
            f.slots[i].radius = 1;
        assert(sim_step(w, &f, false));
    }
    assert(w->players[0].y == (SURFACE_Y + 306 - PLAYER_H) * SUBCELL);
    assert(w->players[0].grounded && !events.players[0]);
    assert(w->players[1].x == 1650 * SUBCELL + 1 && w->players[1].y == 975 * SUBCELL);
    assert(sim_at(w, 1649, 975) == ROCK && sim_at(w, 1657, 975) == ROCK);
    for (int y = 975; y < 975 + PLAYER_H; ++y)
        for (int x = 1650; x <= 1650 + PLAYER_W; ++x)
            assert(sim_at(w, x, y) == AIR);
    assert(sim_at(w, 2510, 700) == WOOD);
    assert(sim_at(w, 1740, 975) == WOOD);
    assert(w->players[3].x == 1741 * SUBCELL && w->players[3].y == 975 * SUBCELL);
    for (int y = 975; y < 975 + PLAYER_H; ++y)
        for (int x = 1741; x < 1741 + PLAYER_W; ++x)
            assert(sim_at(w, x, y) == AIR);
    assert(w->rigid && !rigid_at(w, 1190, SURFACE_Y + 210));
    sim_close(w);
}

// The last grain at the lip of an empty tile must be reconsidered on
// arrival, even if that tile doesn't import a single material pixel.
static void seam(World *w) {
    assert(sim_init_assets(w, ROOM_SEED, SLOW_CHUNKS, true, demo_textures()));
    demo_place(w, 0);
    int x = 300, y = SURFACE_Y + 192, t = sim_tile(x, y);
    sim_write(w, x, y - 1, GRAIN);
    assert(rigid_open(w) && rigid_add(w, 270, y - 10, 8, 8, 2, 0));
    PieceInfo box;
    step(w, (Input){.radius = 1});
    assert(w->activity.wait[t] == 1);
    while (w->activity.wait[t] && w->tick <= SLOW_MAX) {
        assert(sim_at(w, x, y - 1) == GRAIN && sim_at(w, x, y) == BARRIER);
        assert(rigid_piece(w, 0, &box) && box.y < y - 7);
        step(w, (Input){.radius = 1});
    }
    assert(w->tick > SLOW_MIN && w->tick <= SLOW_MAX + 1);
    assert(sim_at(w, x, y) == GRAIN);
    for (int i = 0; i < 16; ++i)
        step(w, (Input){.radius = 1});
    assert(rigid_piece(w, 0, &box) && box.y > y);
    sim_close(w);
}

static void slow(Session *s, Session *peer) {
    FILE *file = tmpfile();
    TestStream *link = calloc(1, sizeof *link);
    assert(file && link);
    assert(demo_room(s, ROOM_SEED, false, SLOW_CHUNKS, true));
    assert(demo_room(peer, ROOM_SEED, true, ON_DEMAND, true));
    assert(session_header(s, file, true));
    World *w = &s->world;
    int x = 108, y = SURFACE_Y + 100, t = sim_tile(x, y), k = sim_index(x, y);
    const int delay = 181; // Scheduled for this tile under ROOM_SEED.
    for (int i = 1; i <= SLOW_MAX + 4; ++i) {
        Input in = {.radius = 1, .controls = MOVE_DOWN};
        if (i == 1)
            in = (Input){x, y, SPAWN_BOX(8), 8, 1, BACKGROUND_PROP | MOVE_DOWN};
        if (i == 2)
            in = (Input){x, y, CUT, 8, 2, MOVE_DOWN};
        if (i == 3)
            in = (Input){350, SURFACE_Y + 180, SPAWN_BOX(8), 8, 3, MOVE_DOWN};
        assert(session_input(s, 0, in));
        memcpy(peer->controls, s->controls, sizeof s->controls);
        assert(session_record(s, file));
        if (i == 1) {
            assert(w->activity.remaining[t] && !rigid_stats(w).bodies);
            assert(w->activity.wait[t] == 1 && w->activity.wait[t + 1] == 1);
        }
        assert(w->activity.wait[t] == (i <= delay ? i : 0));
        // Restore once without props and again with a body resting on
        // the temporary collider. Both must resume the same countdown.
        if (i == 1 || i == HZ) {
            if (i == HZ)
                assert(rigid_stats(w).bodies == 1);
            size_t size;
            uint8_t *data = session_checkpoint(s, &size);
            assert(data && session_join(peer, data, size));
            free(data);
        } else {
            assert(session_seal(peer) && w->digest == peer->world.digest);
        }
        if (i == 1 || i == SLOW_MAX + 4) {
            const StreamView *v = stream_check(link, s, 0);
            const StreamTile *tile = &v->tiles[stream_index(x / TILE, y / TILE)];
            assert(tile->cells[k] == (i == 1 ? BARRIER : GRAIN));
            assert(stream_texel(tile, k) == (i == 1 ? LOADING_INK : 0));
        }
    }
    assert(!w->activity.wait[t] && w->cells[t][k] == GRAIN);
    assert(session_finish(file));
    rewind(file);
    assert(demo_replay(peer, file));
    bool done = false;
    while (!done)
        assert(session_load(peer, file, &done));
    assert(peer->world.digest == w->digest);
    sim_close(&peer->world);
    sim_close(w);
    fclose(file);
    free(link);
}

// A pristine tile uses batched interior writes. Check the resulting indexes
// and wakeups against individual writes, including a stain across the seam.
static void install(World *w, World *reference) {
    World *worlds[] = {w, reference};
    for (int i = 0; i < 2; ++i) {
        World *v = worlds[i];
        memset(v->cells, 0, CELLS);
        memset(v->players, 0, sizeof v->players);
        assert(demo_restore(v, ROOM_SEED, 0) && rigid_open(v));
        sim_write(v, TILE - 1, TILE, BLOOD);
        memset(v->stain_rows, 0, sizeof v->stain_rows);
    }
    MapChunk chunk = {0};
    uint8_t cells[] = {ROCK,  FIRE,  BLOOD, OIL,
                       WATER, GRAIN, AIR,   game_material_find(demo.lua, w->mat, "molten_steel")};
    int t = COLS + 1;
    assert(rigid_load_tile(reference, t));
    for (int k = 0; k < TILE * TILE; ++k) {
        uint8_t c = k < TILE * 2 ? ROCK : cells[k % sizeof cells];
        chunk.cells[k] = c;
        sim_write(reference, TILE + k % TILE, TILE + k / TILE, c);
        reference->transfers.added += c != AIR;
    }
    sim_install_tile(w, t, &chunk);
    assert(w->transfers.added == reference->transfers.added);
    assert(!memcmp(w->cells, reference->cells, CELLS));
    assert(!memcmp(w->ages, reference->ages, CELLS));
    assert(!memcmp(w->stain_rows, reference->stain_rows, sizeof w->stain_rows));
    assert(!memcmp(w->next, reference->next, sizeof w->next));
    assert(!memcmp(&w->rows, &reference->rows, sizeof w->rows));
    assert(!memcmp(w->tiles, reference->tiles, sizeof w->tiles));
    assert(!memcmp(&w->work, &reference->work, sizeof w->work));
    sim_close(w);
    sim_close(reference);
}

int main(void) {
    Session *s = malloc(sizeof *s), *peer = malloc(sizeof *peer);
    assert(s && peer);
    install(&s->world, &peer->world);
    boiler(&s->world);
    propane_boiler(&s->world);
    coal_hopper(&s->world);
    mixed_pile(&s->world);
    travel(&s->world);
    batch(&s->world);
    props(&s->world);
    restore_boat(&s->world);
    pyramid(&s->world);
    occupied_boat(&s->world);
    teleport(&s->world);
    seam(&s->world);
    slow(s, peer);
    free(peer);
    free(s);
    return 0;
}
