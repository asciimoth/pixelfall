#include "checkpoint.h"
#include "game.h"
#include "game_input.h"
#include "game_material.h"
#include "player.h"
#include "particle.h"
#include "rigid.h"
#include "session.h"

#include <assert.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

static uint8_t id(Game *game, const char *name) {
    return game_material_find(game->lua, material_catalog(game->textures), name);
}

static void generated(Game *game, World *w) {
    assert(sim_init_assets(w, 7, ON_DEMAND, true, game->textures));
    assert(sim_at(w, 0, 0) == id(game, "flux") && sim_at(w, 1, 0) == id(game, "slate"));
    assert(!art_read(&w->wall, 0)[0] && art_read(&w->wall, 0)[1] == 'g');
    assert(sim_at(w, 2, 0) == id(game, "foaming") && sim_at(w, 0, 100) == id(game, "fiber"));
    assert(sim_at(w, 20, 20) == MATERIAL_LIMIT);
    assert(sim_unit(w, 20, 20).age > 0 && sim_unit(w, 20, 20).age <= 255 / 4);
    assert(sim_unit(w, 2, 0).age == 0);
    int counts[256] = {0};
    for (int i = 0; i < TILE * TILE; ++i)
        ++counts[w->cells[1][i]];
    assert(counts[id(game, "dust")] && counts[id(game, "slate")] && counts[id(game, "flux")]);
    sim_close(w);
}

static void solid_contacts(Game *game, World *w) {
    memset(w->cells, 0, sizeof w->cells);
    uint8_t wall = id(game, "slate");
    memset(w->cells[0], wall, TILE);
    assert(sim_resume_assets(w, 42, 0, (Activity){0}, game->textures));
    assert(w->mat->props[wall].shard_material == id(game, "dust") &&
           w->mat->props[wall].shard_min_pixels == 6);
    assert(w->tiles[0].prop_sources == TILE);
    // A scripted cut shatters slate. Spawning air simply clears it.
    sim_material(w, 1, 0, 0, AIR, true);
    sim_material(w, 2, 0, 0, AIR, false);
    assert(sim_at(w, 1, 0) == id(game, "dust") && sim_at(w, 2, 0) == AIR);
    assert(w->tiles[0].prop_sources == TILE - 2);
    sim_rebuild(w);
    assert(w->tiles[0].prop_sources == TILE - 2);
    sim_close(w);
}

static void mixed_bridge(Game *game, World *w) {
    memset(w->cells, 0, sizeof w->cells);
    assert(sim_resume_assets(w, 42, 0, (Activity){0}, game->textures));
    uint8_t wall = id(game, "slate"), fiber = id(game, "fiber"), heater = id(game, "heater");
    for (int x = 40; x <= 45; ++x)
        sim_write(w, x, 40, fiber);
    // Swapping detachable materials preserves every connection.
    sim_write(w, 40, 40, heater);
    sim_write(w, 41, 40, heater);
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(!w->work.support_visits && !w->rigid);

    sim_write(w, 39, 40, wall);
    sim_write(w, 46, 40, wall);
    sim_write(w, 39, 40, AIR);
    assert(sim_step(w, &(Frame){.tick = 2}, false));
    assert(w->work.support_visits == 6 && !w->rigid);

    // Replacing the last fixed anchor detaches both shells together.
    sim_write(w, 46, 40, fiber);
    assert(sim_step(w, &(Frame){.tick = 3}, false));
    PieceInfo p;
    assert(w->work.support_visits == 7);
    assert(rigid_piece(w, 0, &p) && p.material == fiber && p.pixels == 5);
    assert(rigid_piece(w, 1, &p) && p.material == heater && p.pixels == 2);
    sim_close(w);
}

static void reactions(Game *game, World *w) {
    memset(w->cells, 0, sizeof w->cells);
    assert(sim_resume_assets(w, 42, 0, (Activity){0}, game->textures));
    uint8_t flux = id(game, "flux"), fiber = id(game, "fiber"), mist = id(game, "mist");
    uint8_t wall = id(game, "slate"), dust = id(game, "dust"), melt = id(game, "melt");
    // Enclose a directed reaction spanning a tile edge, with the second
    // input already behind the scan cursor on the first tick.
    for (int x = 61; x <= 65; ++x)
        sim_write(w, x, 81, wall);
    sim_write(w, 62, 80, wall);
    sim_write(w, 63, 80, flux);
    sim_write(w, 64, 80, fiber);
    sim_write(w, 4, 80, wall);
    sim_write(w, 48, 80, wall);
    sim_write(w, 56, 80, wall);
    sim_write(w, 57, 80, id(game, "heater"));
    sim_write(w, 25, 80, id(game, "foaming"));
    World *full = malloc(sizeof *full);
    assert(full);
    *full = *w;
    for (int i = 1; i <= 4; ++i) {
        Frame f = {.tick = i};
        if (i == 1) {
            f.slots[0] = (Input){4, 80, CUT, 1, 1, 0};
            f.slots[1] = (Input){48, 80, HEAT_TOOL, 1, 0, 0};
        }
        if (i == 2)
            f.slots[0] = (Input){48, 81, COOL_TOOL, 1, 0, 0};
        assert(sim_step(w, &f, false) && sim_step(full, &f, true));
        assert(w->digest == full->digest);
        if (i == 1) {
            assert(sim_at(w, 63, 80) == mist && sim_at(w, 64, 80) == dust);
            assert(sim_at(w, 4, 81) == dust && sim_at(w, 48, 81) == melt);
            uint8_t age = sim_unit(w, 48, 81).age;
            assert(age == 1 || age == 2);
            assert(sim_at(w, 56, 80) == melt);
        }
        if (i == 2)
            assert(sim_at(w, 48, 81) == wall);
        if (i == 3)
            assert(sim_at(w, 25, 83) == mist);
    }
    free(full);
    sim_close(w);
}

static void actors(Game *game, World *w) {
    memset(w->cells, 0, sizeof w->cells);
    assert(sim_resume_assets(w, 42, 0, (Activity){0}, game->textures));
    for (int i = 0; i < 2; ++i) {
        sim_place_player(w, i, (Player){0}, (Origin){10 + 20 * i, 40});
        sim_write(w, 13 + 20 * i, 44, id(game, "mist"));
        player_heat(w, i);
        assert(w->players[i].burning == (i == 0));
        w->players[i].grounded = true;
        PlayerMotion move = player_control(w, i, (Input){.controls = WALK_RIGHT}, 0);
        assert(move.slippery == (i == 1));
        w->players[i].grounded = false;
    }
    assert(rigid_spawn(w, (Input){64, 64, 64, 1, 1, 0}));
    PieceInfo info;
    assert(rigid_piece(w, 0, &info) && info.material == id(game, "slate") &&
           info.liquid == id(game, "flux"));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    sim_write(w, 59, 63, id(game, "flux"));
    sim_commit(w, true);
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *peer = checkpoint_decode(data, size, 42, 1, true, game->textures);
    free(data);
    assert(peer && peer->digest == w->digest);
    Frame f = {.tick = 2};
    assert(sim_step(w, &f, false) && sim_step(peer, &f, false) && w->digest == peer->digest);
    assert(rigid_piece(w, 0, &info) && info.pixels < 48);
    sim_close(peer);
    free(peer);
    sim_close(w);
}

// Sealed pairs let each reaction run without neighboring samples or leakage.
static void chamber(World *w, int x, uint8_t a, uint8_t b) {
    uint8_t wall = w->mat->solid;
    for (int i = x - 1; i <= x + 2; ++i) {
        sim_write(w, i, 29, wall);
        sim_write(w, i, 31, wall);
    }
    sim_write(w, x - 1, 30, wall);
    sim_write(w, x + 2, 30, wall);
    sim_write(w, x, 30, a);
    sim_write(w, x + 1, 30, b);
}

// Fill every word of the presence mask. Matching density permits diffusion,
// so check each ID carries its own age even when its position changes.
static void capacity(Game *game, World *w) {
    memset(w->cells, 0, sizeof w->cells);
    memset(w->players, 0, sizeof w->players);
    assert(sim_resume_assets(w, 42, 0, (Activity){0}, game->textures));
    uint8_t wall = id(game, "slate");
    int y = ROOM_H - 1;
    sim_write(w, 8, y, wall);
    sim_write(w, 253, y, wall);
    for (int i = 9; i <= 252; ++i)
        sim_put(w, i, y, (CellUnit){i, i - 9});

    // A particle pauses its timer and deposits the same unit on impact.
    Particles *drops = calloc(1, sizeof *drops);
    assert(drops && !particle_spawn(w, drops, (Drop){.material = 252, .age = 255}));
    assert(particle_eject(w, drops, 252, y, (Drop){.x = 252, .y = y, .vy = 1}));
    assert(drops->items[0].material == 252 && drops->items[0].age == 243);
    particle_step(w, drops, 1);
    assert(!drops->count && sim_unit(w, 252, y).age == 243);
    assert(particle_spawn(w, drops, (Drop){.material = 252, .x = 5, .y = y, .vy = 1}));
    uint8_t age = drops->items[0].age;
    assert(age > 0 && age <= 255 / 4);
    particle_step(w, drops, 1);
    assert(!drops->count && sim_unit(w, 5, y).age == age);
    free(drops);

    chamber(w, 10, MATERIAL_LIMIT, id(game, "fiber"));
    Frame f = {.tick = 1, .slots = {{100, 20, frame_fill(MATERIAL_LIMIT), 1, 0, WALK_RIGHT}}};
    assert(sim_step(w, &f, false));
    assert(sim_at(w, 11, 30) == AIR && sim_at(w, 100, 19) == MATERIAL_LIMIT);
    assert(sim_contact(w, MATERIAL_LIMIT, w->mat->players[1], true, 0) == CONTACT_BURN);
    sim_put(w, 10, 30, (CellUnit){MATERIAL_LIMIT, 253});
    sim_write(w, 11, 30, wall);
    sim_commit(w, false);
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *peer = checkpoint_decode(data, size, 42, 1, false, game->textures);
    free(data);
    assert(peer && peer->digest == w->digest && peer->previous[0].op == f.slots[0].op);
    bool mixed = false;
    for (int tick = 2; tick <= 9; ++tick) {
        f = (Frame){.tick = tick};
        assert(sim_step(w, &f, false) && sim_step(peer, &f, true));
        assert(w->digest == peer->digest);
        assert(sim_at(w, 10, 30) == (tick == 2 ? MATERIAL_LIMIT : AIR));
        if (tick == 2)
            assert(sim_unit(w, 10, 30).age == 254);
        bool seen[256] = {0};
        for (int x = 9; x <= 252; ++x) {
            CellUnit unit = sim_unit(w, x, y);
            assert(unit.material >= 9 && unit.material <= 252 && !seen[unit.material]);
            assert(unit.age == unit.material - 9 + tick);
            seen[unit.material] = true;
            mixed |= x != unit.material && x >= 192;
        }
    }
    assert(mixed);
    sim_close(peer);
    free(peer);
    sim_close(w);
    // Reject invalid ages even in a uniform air row and at the byte boundary.
    w->ages[0][0] = 1;
    assert(!sim_restore_assets(w, 42, 0, (Activity){0}, game->textures));
    w->cells[0][0] = MATERIAL_LIMIT;
    w->ages[0][0] = 255;
    assert(!sim_restore_assets(w, 42, 0, (Activity){0}, game->textures));
}

static void powders_through_fire(Game *game, World *w) {
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t fire = w->mat->flame, rock = w->mat->solid;
    uint8_t sand = id(game, "sand"), coal = id(game, "coal"), burning = id(game, "burning_powder");
    sim_write(w, 20, 63, sand);
    sim_put(w, 20, 64, (CellUnit){fire, 0});
    sim_write(w, 40, 63, coal);
    sim_put(w, 40, 64, (CellUnit){fire, 0});
    // Both routes within this tile are closed. The diagonal through fire
    // into the next tile must still be considered by the optimized sweep.
    sim_put(w, 63, 63, (CellUnit){burning, 20});
    sim_put(w, 64, 64, (CellUnit){fire, 0});
    sim_write(w, 62, 64, rock);
    sim_write(w, 63, 64, rock);
    // This flame lights its neighbor. The new grain scatters later in the
    // scan order and must keep its initial age until the next heat pass.
    for (int x = 99; x <= 102; ++x)
        sim_write(w, x, 91, rock);
    sim_put(w, 100, 90, (CellUnit){fire, 0});
    sim_write(w, 101, 90, coal);

    World *full = malloc(sizeof *full);
    assert(full);
    *full = *w;
    Frame frame = {.tick = 1};
    assert(sim_step(w, &frame, false) && sim_step(full, &frame, true));
    assert(w->digest == full->digest);
    assert(sim_at(w, 20, 64) == sand && sim_at(w, 20, 63) == fire);
    assert(sim_at(w, 40, 64) == coal && sim_at(w, 40, 63) == fire);
    assert(sim_at(w, 64, 64) == burning && sim_unit(w, 64, 64).age == 21);
    assert(sim_at(w, 63, 63) == fire && sim_unit(w, 63, 63).age == 1);
    assert(sim_at(w, 101, 90) == AIR && sim_at(w, 102, 90) == burning);
    assert(sim_unit(w, 102, 90).age == sim_initial_age(w, 102, 90, burning, 1));
    assert(!w->transfers.added && !w->transfers.removed && w->transfers.converted == 1);
    free(full);
    sim_close(w);
}

static void burning_coal(Game *game, World *w) {
    enum { LEFT = 48, TOP = 48, FLOOR = 154, GRAINS = 12, SPACING = 5 };
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    w->hash_state = false;
    uint8_t coal = id(game, "coal"), burning = id(game, "burning_powder");
    int life = w->mat->cells[burning].lifetime;
    int columns[GRAINS], expires[GRAINS];
    for (int x = LEFT - 2; x <= LEFT + (GRAINS - 1) * SPACING + 2; ++x)
        sim_write(w, x, FLOOR, w->mat->solid);
    for (int i = 0; i < GRAINS; ++i)
        sim_write(w, LEFT + i * SPACING, TOP, coal);

    // Ignite every grain on the same tick and track its timer across tile seams.
    Frame heat = {
        .tick = 1,
        .slots = {{LEFT + 12, TOP, HEAT_TOOL, 13, 0, 0}, {LEFT + 42, TOP, HEAT_TOOL, 13, 0, 0}}};
    assert(sim_step(w, &heat, false));
    assert(w->transfers.converted == GRAINS && !w->transfers.added && !w->transfers.removed);
    int left = 0, right = 0, straight = 0;
    for (int i = 0; i < GRAINS; ++i) {
        int x = LEFT + i * SPACING;
        int found = 0;
        for (int offset = -1; offset <= 1; ++offset) {
            CellUnit unit = sim_unit(w, x + offset, TOP + 1);
            if (unit.material == AIR)
                continue;
            assert(unit.material == burning && unit.age >= 1 && unit.age <= life / 4 + 1);
            columns[i] = x + offset;
            expires[i] = life - unit.age + 1;
            left += offset < 0;
            right += offset > 0;
            straight += offset == 0;
            ++found;
        }
        assert(found == 1);
    }
    assert(left && right && straight);
    int airborne = 0, landed = 0;
    for (int tick = 2; tick <= life; ++tick) {
        assert(sim_step(w, &(Frame){.tick = tick}, false));
        int y = TOP + tick < FLOOR ? TOP + tick : FLOOR - 1;
        for (int i = 0; i < GRAINS; ++i) {
            CellUnit unit = sim_unit(w, columns[i], y);
            if (tick < expires[i]) {
                assert(unit.material == burning && unit.age == life - (expires[i] - tick));
            } else if (tick == expires[i]) {
                assert(unit.material == w->mat->flame);
                airborne += y < FLOOR - 1;
                landed += y == FLOOR - 1;
            }
        }
    }
    assert(airborne && landed && airborne + landed == GRAINS);
    sim_close(w);
}

static void potassium_salt(Game *game, World *w) {
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t salt = id(game, "potassium_salt"), liquid = id(game, "molten_potassium_salt");
    uint8_t vapor = id(game, "potassium_salt_vapor"), fire = w->mat->flame;
    uint8_t rock = w->mat->solid, fuse = id(game, "fuse");
    assert(material_powder(w->mat, salt) && material_liquid(w->mat, liquid));
    assert(w->mat->cells[vapor].kind == GAS);
    chamber(w, 10, salt, rock);
    chamber(w, 20, salt, fire);
    chamber(w, 30, liquid, id(game, "wood"));
    chamber(w, 40, vapor, id(game, "wine"));
    chamber(w, 50, salt, id(game, "burning_powder"));
    chamber(w, TILE - 1, liquid, id(game, "coal"));

    Frame frame = {.tick = 1, .slots = {{10, 30, HEAT_TOOL, 1, 0, 0}}};
    assert(sim_step(w, &frame, false));
    assert(sim_at(w, 10, 30) == liquid && sim_at(w, 20, 30) == liquid);
    assert(sim_at(w, 31, 30) == fire && sim_at(w, 41, 30) == fire);
    assert(sim_at(w, 51, 30) == fuse && sim_at(w, TILE, 30) == fuse);
    frame.tick = 2;
    assert(sim_step(w, &frame, false));
    assert(sim_at(w, 10, 30) == vapor && sim_at(w, 20, 30) == vapor);
    assert(sim_at(w, 51, 31) != rock && sim_at(w, TILE, 31) != rock);
    for (int tick = 3; tick <= HZ / 2; ++tick)
        assert(sim_step(w, &(Frame){.tick = tick}, false));
    assert(sim_at(w, 10, 30) == AIR);
    sim_close(w);
}

static void mixed_coal(Game *game, World *w) {
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t salt = id(game, "potassium_salt"), coal = id(game, "coal"), rock = w->mat->solid;
    // Shuffle the layers without touching their support. A small spark at the
    // top must chain through the pile to break the floor several blasts away.
    enum { X = TILE, Y = 60, R = 12 };
    for (int x = X - R - 1; x <= X + R + 1; ++x) {
        sim_write(w, x, Y + R + 1, rock);
        for (int y = Y - R; y <= Y + R; ++y)
            sim_write(w, x, y, abs(x - X) > R ? rock : y < Y ? coal : salt);
    }
    Frame mix = {.tick = 1, .slots = {{X, Y, MIX_TOOL, R, 0, 0}}};
    assert(sim_step(w, &mix, false));
    int shuffled = 0;
    for (int x = X - R; x <= X + R; ++x)
        for (int y = Y - R; y <= Y + R; ++y) {
            uint8_t c = sim_at(w, x, y);
            assert(c == salt || c == coal);
            shuffled += y < Y && c == salt;
        }
    assert(shuffled > 0);
    Frame spark = {.tick = 2, .slots = {{X, Y - R, IGNITE, 1, 0, 0}}};
    assert(sim_step(w, &spark, false));
    for (int tick = 3; tick <= 16; ++tick)
        assert(sim_step(w, &(Frame){.tick = tick}, false));
    assert(sim_at(w, X, Y + R + 1) != rock);
    sim_close(w);
}

static void alchemy(Game *game, World *w) {
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t water = id(game, "water"), steam = id(game, "steam"), ice = id(game, "ice");
    uint8_t rock = w->mat->solid, lava = id(game, "lava"), sand = id(game, "sand");
    uint8_t lime = id(game, "slaked_lime"), stone = id(game, "limestone");
    uint8_t gas = id(game, "carbon_dioxide"), mortar = id(game, "mortar");
    uint8_t mist = id(game, "mist");
    assert(w->mat->vapor == mist);
    assert(!w->mat->cells[water].reactive && !w->mat->cells[sand].reactive);

    // Put the lava across a tile seam with water on both sides. Only one
    // neighbor can evaporate before the lava becomes a solid barrier.
    chamber(w, TILE - 1, water, lava);
    sim_write(w, TILE + 1, 30, water);
    sim_write(w, TILE + 2, 30, rock);
    chamber(w, 10, lava, id(game, "brine"));
    chamber(w, 15, ice, lava);
    chamber(w, 20, id(game, "salt"), id(game, "snow"));
    chamber(w, 25, id(game, "burning_powder"), water);
    chamber(w, 30, id(game, "liquid_glass"), water);
    chamber(w, 35, id(game, "acid"), mortar);
    chamber(w, 40, lime, gas);
    chamber(w, 45, gas, w->mat->flame);
    chamber(w, 50, stone, water);
    chamber(w, 55, water, id(game, "clay"));
    chamber(w, 75, water, rock);
    chamber(w, 80, water, w->mat->flame);
    chamber(w, 85, id(game, "acid"), id(game, "quicklime"));
    chamber(w, 90, id(game, "acid"), lime);
    chamber(w, 95, steam, ice);
    Frame first = {.tick = 1,
                   .slots = {{49, 30, HEAT_TOOL, 1, 0, 0},
                             {57, 30, HEAT_TOOL, 1, 0, 0},
                             {54, 30, COOL_TOOL, 1, 0, 0},
                             {75, 30, HEAT_TOOL, 1, 0, 0}}};
    World *full = malloc(sizeof *full);
    assert(full);
    *full = *w;
    assert(sim_step(w, &first, false) && sim_step(full, &first, true));
    assert(w->digest == full->digest);
    free(full);
    assert(sim_at(w, TILE - 1, 30) == steam && sim_at(w, TILE, 30) == rock);
    assert(sim_at(w, TILE + 1, 30) == water);
    assert(sim_at(w, 10, 30) == rock && sim_at(w, 11, 30) == steam);
    assert(sim_at(w, 15, 30) == steam && sim_at(w, 16, 30) == rock);
    assert(sim_at(w, 20, 30) == AIR && sim_at(w, 21, 30) == id(game, "brine"));
    assert(sim_at(w, 25, 30) == id(game, "coal") && sim_at(w, 26, 30) == steam);
    assert(sim_at(w, 30, 30) == id(game, "shards") && sim_at(w, 31, 30) == steam);
    assert(sim_at(w, 35, 30) == id(game, "brine") && sim_at(w, 36, 30) == gas);
    assert(sim_at(w, 40, 30) == stone && sim_at(w, 41, 30) == water);
    assert(sim_at(w, 45, 30) == gas && sim_at(w, 46, 30) == AIR);
    assert(sim_at(w, 50, 30) == lime && sim_at(w, 51, 30) == steam);
    assert(sim_at(w, 55, 30) == ice && sim_at(w, 56, 30) == id(game, "brick"));
    assert(sim_at(w, 75, 30) == steam);
    assert(sim_at(w, 80, 30) == mist && sim_at(w, 81, 30) == AIR);
    assert(sim_at(w, 85, 30) == id(game, "brine") && sim_at(w, 86, 30) == steam);
    assert(sim_at(w, 90, 30) == id(game, "brine") && sim_at(w, 91, 30) == water);
    assert(sim_at(w, 95, 30) == water && sim_at(w, 96, 30) == ice);

    sim_write(w, 51, 30, sand);
    sim_material(w, 55, 30, 0, AIR, true);
    assert(sim_at(w, 55, 30) == id(game, "snow"));
    Frame second = {.tick = 2, .slots = {{75, 30, COOL_TOOL, 1, 0, 0}}};
    assert(sim_step(w, &second, false));
    assert(sim_at(w, 50, 30) == mortar && sim_at(w, 51, 30) == mortar);
    assert(sim_at(w, 75, 30) == water);
    for (int tick = 3; tick <= 121; ++tick)
        assert(sim_step(w, &(Frame){.tick = tick}, false));
    assert(sim_at(w, TILE - 1, 30) == steam);
    assert(sim_at(w, 36, 30) == AIR);
    assert(sim_at(w, 80, 30) == AIR && sim_at(w, 81, 30) == AIR);
    sim_close(w);
}

static void gas_drift(Game *game, World *w) {
    enum { SAMPLES = 64, FIRST = 2 * TILE, TOP = 30, SPACING = 4 };
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t gases[] = {id(game, "steam"), id(game, "propane")};
    for (int row = 0; row < 2; ++row) {
        int y = TOP + row * SPACING;
        for (int i = 0; i < SAMPLES; ++i)
            sim_write(w, FIRST + i * SPACING, y, gases[row]);
        // Leave only the outlet across the tile seam open for this unit.
        for (int x = TILE - 2; x <= TILE; ++x)
            sim_write(w, x, y - 1, w->mat->solid);
        sim_write(w, TILE - 2, y, w->mat->solid);
        sim_write(w, TILE - 1, y, gases[row]);
    }

    World *full = malloc(sizeof *full);
    assert(full);
    *full = *w;
    Frame f = {.tick = 1};
    assert(sim_step(w, &f, false) && sim_step(full, &f, true));
    assert(w->digest == full->digest);
    free(full);

    for (int row = 0; row < 2; ++row) {
        int y = TOP + row * SPACING;
        uint8_t gas = gases[row];
        assert(sim_at(w, TILE, y) == gas && sim_at(w, TILE - 1, y) == AIR);
        int left = 0, right = 0, up = 0;
        for (int i = 0; i < SAMPLES; ++i) {
            int x = FIRST + i * SPACING;
            bool moved_left = sim_at(w, x - 1, y) == gas;
            bool moved_right = sim_at(w, x + 1, y) == gas;
            bool rose = sim_at(w, x, y - 1) == gas;
            assert(moved_left + moved_right + rose == 1);
            assert(sim_at(w, x, y) == AIR);
            left += moved_left;
            right += moved_right;
            up += rose;
        }
        assert(left && right && up);
    }
    sim_close(w);
}

static void propane_cycle(Game *game, World *w) {
    enum {
        LEFT = 56,
        RIGHT = 108,
        CEILING = SURFACE_Y + 154,
        POOL = SURFACE_Y + 198,
        FLOOR = SURFACE_Y + 204,
        FUEL = (RIGHT - LEFT) * (FLOOR - POOL)
    };
    assert(game_start_world(game, ROOM_SEED));
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, false, game->textures));
    uint8_t ice = id(game, "ice"), fuel = id(game, "liquid_propane"), gas = id(game, "propane");
    for (int x = LEFT; x < RIGHT; ++x) {
        assert(sim_at(w, x, CEILING - 1) == ice);
        assert(sim_at(w, x, CEILING) == AIR);
        for (int y = POOL; y < FLOOR; ++y)
            assert(sim_at(w, x, y) == fuel);
    }

    Footprint area = {0};
    sim_include(&area.active, sim_rect(LEFT - 4, CEILING - 9, RIGHT + 3, FLOOR + 4));
    for (int cycle = 0; cycle < 2; ++cycle) {
        bool rose = false, condensed = false, fell = false, refilled = false;
        for (int i = 0; i < 6 * HZ; ++i) {
            Frame f = {.tick = w->tick + 1};
            assert(sim_step_room(w, &f, false, &area));
            int total = 0, pooled = 0;
            for (int y = CEILING; y < FLOOR; ++y) {
                for (int x = LEFT; x < RIGHT; ++x) {
                    uint8_t c = sim_at(w, x, y);
                    total += c == gas || c == fuel;
                    pooled += c == fuel && y >= POOL;
                    rose |= c == gas && y == (CEILING + POOL) / 2;
                    condensed |= c == fuel && y == CEILING;
                    fell |= condensed && c == fuel && y == (CEILING + POOL) / 2;
                }
            }
            assert(total == FUEL);
            refilled |= fell && pooled == FUEL;
        }
        assert(rose && condensed && fell && refilled);
    }
    for (int x = LEFT; x < RIGHT; ++x)
        assert(sim_at(w, x, CEILING - 1) == ice);
    sim_close(w);
}

static void conduction(Game *game, World *w) {
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t steel = id(game, "steel");
    chamber(w, TILE - 1, steel, steel);
    sim_put(w, TILE - 1, 30, (CellUnit){steel, 200});
    sim_put(w, 0, 0, (CellUnit){steel, 8});
    uint8_t molten = id(game, "molten_steel");
    chamber(w, 20, molten, w->mat->solid);
    assert(!sim_heat(w, 20, 30, UINT8_MAX));
    assert(sim_unit(w, 20, 30).age == UINT8_MAX);
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *copy = checkpoint_decode(data, size, 31, 1, false, game->textures);
    free(data);
    assert(copy && copy->digest == w->digest);
    assert(sim_unit(copy, 20, 30).age == UINT8_MAX);

    // A closed seam pair shares exactly what was stored. At the world corner
    // only the two faces open to air lose heat.
    for (int tick = 2; tick <= 8; ++tick) {
        Frame frame = {.tick = tick};
        assert(sim_step(w, &frame, false) && sim_step(copy, &frame, true));
        assert(copy->digest == w->digest);
        assert(sim_unit(w, TILE - 1, 30).age + sim_unit(w, TILE, 30).age == 200);
    }
    assert(sim_unit(w, TILE, 30).age == 100);
    assert(sim_unit(w, 0, 0).age == 6);
    sim_close(copy);
    free(copy);

    Snapshot *view = calloc(1, sizeof *view);
    assert(view);
    art_reset(&view->overlay.texel);
    int k = sim_index(TILE - 1, 30);
    art_edit(&w->wall, 0)[k] = 'g';
    rigid_refresh(w, view->cells, &view->overlay, &w->redraw);
    Texel warm = session_texel(view, TILE - 1, 30);
    assert(warm && warm != 'g');
    Texel white = session_texel(view, 20, 30);
    assert(white);
    sim_write(w, 20, 30, molten);
    rigid_refresh(w, view->cells, &view->overlay, &w->redraw);
    assert(session_texel(view, 20, 30) != white);
    w->redraw = (TileSet){0};
    assert(!sim_heat(w, TILE - 1, 30, 100));
    rigid_refresh(w, view->cells, &view->overlay, &w->redraw);
    assert(session_texel(view, TILE - 1, 30) != warm);
    assert(sim_step(w, &(Frame){.tick = 9, .slots = {{TILE - 1, 30, COOL_TOOL, 1, 0, 0}}}, false));
    rigid_refresh(w, view->cells, &view->overlay, &w->redraw);
    assert(!sim_unit(w, TILE - 1, 30).age && session_texel(view, TILE - 1, 30) == 'g');
    free(view);
    sim_close(w);
}

static void hot_steel(Game *game, World *w) {
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t steel = id(game, "steel"), molten = id(game, "molten_steel");
    uint8_t water = id(game, "water"), steam = id(game, "steam");
    uint8_t liquid = id(game, "liquid_glass");
    chamber(w, 10, steel, w->mat->flame);
    chamber(w, 20, steel, id(game, "lava"));
    const char *inputs[] = {"ice", "snow", "water", "sand", "glass", "shards", "oil"};
    const uint8_t products[] = {water, water, steam, liquid, liquid, liquid, id(game, "fuse")};
    for (int i = 0; i < 7; ++i) {
        int x = 30 + 5 * i;
        chamber(w, x, steel, id(game, inputs[i]));
        sim_put(w, x, 30, (CellUnit){steel, 200});
        if (i < 3)
            chamber(w, x + 50, molten, id(game, inputs[i]));
    }
    chamber(w, 100, steel, water);
    sim_put(w, 100, 30, (CellUnit){steel, 79});
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(sim_unit(w, 10, 30).age == 2 && sim_unit(w, 20, 30).age == 4);
    assert(sim_at(w, 101, 30) == water && sim_unit(w, 100, 30).age == 78);
    for (int i = 0; i < 7; ++i) {
        int x = 30 + 5 * i;
        assert(sim_at(w, x + 1, 30) == products[i]);
        if (i < 6)
            assert(sim_unit(w, x, 30).age == 200 - w->mat->cells[id(game, inputs[i])].heat_cost);
        if (i < 3) {
            assert(sim_at(w, x + 50, 30) == molten);
            assert(sim_unit(w, x + 50, 30).age == MELT_HEAT - LIQUID_BASE - (i == 2 ? 1 : 16));
            assert(sim_at(w, x + 51, 30) == water);
        }
    }
    sim_write(w, 61, 30, AIR); // Remove the oil fuse before detonation.
    for (int tick = 2; tick < 64; ++tick) {
        assert(sim_step(w, &(Frame){.tick = tick}, false));
        assert(sim_at(w, 20, 30) == steel);
    }
    assert(sim_at(w, 101, 30) == water && sim_unit(w, 100, 30).age == 63);
    assert(sim_at(w, 91, 30) == steam);
    // Equal density lets the liquids exchange places as lava adds heat.
    assert(material_pool(w->mat, molten) == material_pool(w->mat, id(game, "lava")));
    for (int tick = 64; tick <= 80; ++tick) {
        assert(sim_step(w, &(Frame){.tick = tick}, false));
        int x = sim_at(w, 20, 30) == molten ? 20 : 21;
        assert(sim_at(w, x, 30) == molten);
        assert(sim_unit(w, x, 30).age == 4 * tick - LIQUID_BASE);
    }
    sim_close(w);
}

static void cool_molten(Game *game, World *w) {
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    uint8_t steel = id(game, "steel"), molten = id(game, "molten_steel");
    uint8_t water = id(game, "water");
    // Replenish each bath to compare solidification under identical cooling.
    chamber(w, 10, molten, water);
    chamber(w, 20, molten, water);
    assert(!sim_heat(w, 20, 30, 128));
    // A single exposed face cools the liquid across the phase boundary.
    chamber(w, 30, molten, w->mat->solid);
    sim_write(w, 30, 29, AIR);
    sim_put(w, 30, 30, (CellUnit){molten, 1});
    // A falling drop must retain its stored heat on the grid and in flight.
    sim_put(w, 40, 30, (CellUnit){molten, 197});
    for (int tick = 1; tick <= 32; ++tick) {
        sim_write(w, 11, 30, water);
        sim_write(w, 21, 30, water);
        assert(sim_step(w, &(Frame){.tick = tick}, false));
        if (tick == 1) {
            assert(sim_at(w, 40, 31) == molten && sim_unit(w, 40, 31).age == 197);
            Particles *drops = calloc(1, sizeof *drops);
            sim_write(w, 40, 32, w->mat->solid);
            assert(drops && particle_eject(w, drops, 40, 31, (Drop){.x = 40, .y = 31, .vy = 1}));
            assert(drops->items[0].age == 197);
            particle_step(w, drops, 1);
            assert(!drops->count && sim_unit(w, 40, 31).age == 197);
            free(drops);
        }
        if (tick == 8)
            assert(sim_at(w, 30, 30) == molten && sim_unit(w, 30, 30).age == 0);
        if (tick == 16) {
            assert(sim_at(w, 30, 30) == steel && sim_unit(w, 30, 30).age == LIQUID_BASE - 1);
            assert(sim_at(w, 10, 30) == steel && sim_unit(w, 10, 30).age > 0);
            assert(sim_at(w, 20, 30) == molten);
        }
    }
    assert(sim_at(w, 20, 30) == steel && sim_unit(w, 20, 30).age > 0);
    sim_close(w);
}

static void acid_lifetime(Game *game, World *w) {
    enum { LIFE = 255, PAIRS = 32, FIRST = 16 };
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game->textures));
    w->hash_state = false;
    uint8_t acid = id(game, "acid"), water = id(game, "water");
    assert(w->mat->pairs[acid][water].odds == 50);
    chamber(w, 10, acid, w->mat->solid);
    sim_put(w, 10, 30, (CellUnit){acid, 0});
    for (int i = 0; i < PAIRS; ++i)
        chamber(w, FIRST + i * 4, acid, water);

    for (int tick = 1; tick < LIFE; ++tick) {
        assert(sim_step(w, &(Frame){.tick = tick}, false));
        assert(sim_at(w, 10, 30) == acid && sim_unit(w, 10, 30).age == tick);
        if (tick == HZ) {
            int converted = 0;
            for (int i = 0; i < PAIRS; ++i) {
                int x = FIRST + i * 4;
                uint8_t result = sim_at(w, x, 30);
                assert(result == acid || result == water);
                assert(sim_at(w, x + 1, 30) == water);
                converted += result == water;
            }
            assert(converted > 0 && converted < PAIRS);
        }
    }
    assert(sim_step(w, &(Frame){.tick = LIFE}, false));
    assert(sim_at(w, 10, 30) == AIR);
    sim_close(w);
}

static void examples(World *w) {
    Game game = {0};
    assert(game_load("demos/default", GAME_HOST, &game));
    memset(w, 0, sizeof *w);
    assert(sim_resume_assets(w, 31, 0, (Activity){0}, game.textures));
    w->hash_state = false;
    uint8_t water = id(&game, "water"), salt = id(&game, "salt"), brine = id(&game, "brine");
    uint8_t steel = id(&game, "steel"), acid = id(&game, "acid"), glass = id(&game, "glass");
    uint8_t lava = id(&game, "lava"), hot = id(&game, "liquid_glass");
    uint8_t fuel = id(&game, "liquid_propane"), gas = id(&game, "propane");
    uint8_t wine = id(&game, "wine"), coal = id(&game, "coal");
    uint8_t soil = id(&game, "soil");
    assert(material_solid(w->mat, soil));
    assert(w->mat->cells[w->mat->prop].pattern == PATTERN_PLANK);
    assert(w->mat->cells[w->mat->solid].pattern == PATTERN_BRICK);
    assert(w->mat->cells[glass].pattern == PATTERN_PLAIN);
    assert(material_pool(w->mat, water) == material_pool(w->mat, wine));
    assert(w->mat->cells[wine].stain_odds > w->mat->cells[id(&game, "blood")].stain_odds);
    chamber(w, 10, salt, water);
    chamber(w, 20, steel, acid);
    chamber(w, 30, id(&game, "wood"), acid);
    chamber(w, 40, lava, glass);
    chamber(w, 50, lava, id(&game, "sand"));
    chamber(w, 60, lava, id(&game, "shards"));
    chamber(w, 70, hot, hot);
    chamber(w, 80, soil, acid);
    chamber(w, 84, soil, AIR);
    // Seal a row of propane across a tile seam. Count transitions by tick
    // so gas and liquid can trade places without changing the expectation.
    enum { WIDTH = 128, LEFT = 700, LIFE = 240 };
    int expires[LIFE + 1] = {0};
    sim_write(w, LEFT - 1, 30, steel);
    sim_write(w, LEFT + WIDTH, 30, steel);
    for (int x = LEFT; x < LEFT + WIDTH; ++x) {
        sim_write(w, x, 29, steel);
        sim_write(w, x, 31, steel);
        sim_write(w, x, 30, fuel);
        uint8_t age = sim_unit(w, x, 30).age;
        assert(age <= LIFE / 4);
        ++expires[LIFE - age];
    }
    chamber(w, 90, coal, wine);
    for (int i = 0; i < 64; ++i) {
        chamber(w, 100 + i * 4, steel, brine);
        chamber(w, 400 + i * 4, steel, water);
    }
    for (int tick = 1; tick <= 90; ++tick) {
        Frame f = {.tick = tick};
        if (tick == 1)
            f.slots[0] = (Input){90, 30, IGNITE, 1, 0, 0};
        assert(sim_step(w, &f, false));
        if (tick == 1) {
            assert(sim_at(w, 10, 30) == AIR && sim_at(w, 11, 30) == brine);
            for (int i = 41; i <= 61; i += 10)
                assert(sim_at(w, i, 30) == hot);
            assert(sim_at(w, 90, 30) == id(&game, "burning_powder"));
            assert(material_flame(w->mat, sim_at(w, 91, 30)));
        }
    }
    assert(sim_at(w, 20, 30) != steel && sim_at(w, 30, 30) != id(&game, "wood"));
    assert(sim_at(w, 80, 30) != soil && sim_at(w, 81, 30) != soil);
    assert(sim_at(w, 84, 30) == soil);
    assert(sim_at(w, 70, 30) == glass && sim_at(w, 71, 30) == glass);
    assert(material_pool(w->mat, sim_at(w, 41, 30)) == material_pool(w->mat, hot));
    int salted = 0, fresh = 0;
    for (int i = 0; i < 64; ++i) {
        salted += sim_at(w, 100 + i * 4, 30) == id(&game, "rust");
        fresh += sim_at(w, 400 + i * 4, 30) == id(&game, "rust");
    }
    assert(salted > fresh && fresh > 0);
    int evaporated = 0, distinct = 0;
    for (int tick = 91; tick <= LIFE; ++tick) {
        Frame f = {.tick = tick};
        assert(sim_step(w, &f, false));
        evaporated += expires[tick];
        distinct += expires[tick] > 0;
        int vapor = 0;
        for (int x = LEFT; x < LEFT + WIDTH; ++x) {
            CellUnit unit = sim_unit(w, x, 30);
            assert(unit.material == fuel || (unit.material == gas && !unit.age));
            vapor += unit.material == gas;
        }
        assert(vapor == evaporated);
    }
    assert(evaporated == WIDTH && distinct > 30);
    sim_close(w);
    conduction(&game, w);
    hot_steel(&game, w);
    cool_molten(&game, w);
    alchemy(&game, w);
    powders_through_fire(&game, w);
    burning_coal(&game, w);
    potassium_salt(&game, w);
    mixed_coal(&game, w);
    gas_drift(&game, w);
    propane_cycle(&game, w);
    acid_lifetime(&game, w);
    game_close(&game);
}

int main(void) {
    Game game = {0}, client = {0};
    assert(game_load("tests/materials", GAME_HOST, &game) && game_start_world(&game, 7));
    assert(game_load("tests/materials", GAME_CLIENT, &client));
    const Materials *m = material_catalog(game.textures);
    assert(m->hash == material_catalog(client.textures)->hash);
    assert(m->cells[id(&game, "slate")].alpha == 92);
    assert(luaL_dostring(client.lua, "return {op='fill',material='flux'}") == 0);
    Input in = game_input_read(client.lua, 1, &client, NULL, false);
    assert(in.op == frame_fill(id(&game, "flux")));
    assert(luaL_dostring(client.lua, "return {op='fill',material='last'}") == 0);
    in = game_input_read(client.lua, 2, &client, NULL, false);
    assert(in.op == frame_fill(MATERIAL_LIMIT) && frame_fills(in.op));
    assert(m->pairs[MATERIAL_LIMIT][id(&game, "fiber")].odds == 1);
    World *w = calloc(1, sizeof *w);
    assert(w);
    generated(&game, w);
    solid_contacts(&game, w);
    mixed_bridge(&game, w);
    reactions(&game, w);
    actors(&game, w);
    capacity(&game, w);
    examples(w);
    free(w);
    game_close(&client);
    game_close(&game);
}
