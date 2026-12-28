#include "rigid.h"
#include "checkpoint.h"
#include "demo.h"
#include "game_local.h"
#include "game_material.h"
#include "stream_check.h"

#include <assert.h>
#include <lauxlib.h>
#include <string.h>

static World *empty(void) {
    World *w = calloc(1, sizeof *w);
    assert(w && demo_restore(w, ROOM_SEED, 0));
    return w;
}

static void release(World *w) {
    sim_close(w);
    free(w);
}

static PieceInfo piece(World *w, int i) {
    PieceInfo info;
    assert(rigid_piece(w, i, &info));
    return info;
}

static void fill(World *w, PropRect b, uint8_t c) {
    for (int y = b.y; y < b.y + b.height; ++y)
        for (int x = b.x; x < b.x + b.width; ++x)
            sim_write(w, x, y, c);
}

static Texel texel(const Snapshot *v, int x, int y) {
    return art_read(&v->overlay.texel, sim_tile(x, y))[sim_index(x, y)];
}

static void bridge(const TextureCatalog *textures) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_resume_assets(w, 42, 0, (Activity){0}, textures));
    assert(w->mat->props[WOOD].detach_min_pixels == 4 && !w->mat->props[ROCK].detach_min_pixels);
    sim_write(w, 57, 63, ROCK);
    sim_write(w, 71, 63, ROCK);
    fill(w, (PropRect){58, 63, 13, 1}, WOOD);
    sim_write(w, 64, 64, WOOD);
    sim_write(w, 71, 64, ROCK); // Only diagonal contact after the second cut.
    art_edit(&w->wall, 0)[sim_index(63, 63)] = 'C';
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(!w->work.support_visits);
    // Lose a wooden end across the tile seam, then the last stone support.
    Frame erase = {.tick = 2, .slots = {{57, 63, ERASE, 1, 0, 0}}};
    assert(sim_step(w, &erase, false));
    assert(!w->rigid && w->work.support_visits == 13 && sim_at(w, 59, 63) == WOOD);
    assert(sim_step(w, &(Frame){.tick = 3}, false) && !w->work.support_visits);
    sim_begin_edits(w);
    sim_material(w, 71, 63, 0, AIR, false);
    assert(sim_step(w, &(Frame){.tick = 4}, false));
    assert(w->work.support_visits == 13 && w->transfers.removed == 1);
    PieceInfo p = piece(w, 0);
    assert(!p.anchored && p.material == WOOD && p.width == 12 && p.height == 2 && p.pixels == 13);
    assert(sim_at(w, 71, 64) == ROCK && rigid_at(w, 64, 64) == WOOD);
    for (int x = 59; x <= 70; ++x)
        assert(!sim_unit(w, x, 63).material && rigid_at(w, x, 63) == WOOD);
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    rigid_draw(w, v->cells, &v->overlay);
    assert(texel(v, 63, 63) == 'C' && !art_read(&w->wall, 0)[sim_index(63, 63)]);
    free(v);

    // Checkpoint immediately, even when detachment created the first solver.
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *peer = checkpoint_decode(data, size, 42, 4, true, textures);
    free(data);
    assert(peer && peer->digest == w->digest);
    for (int tick = 5; tick <= 16; ++tick) {
        Frame f = {.tick = tick};
        assert(sim_step(w, &f, false) && sim_step(peer, &f, true));
        assert(!w->work.support_visits && w->digest == peer->digest);
    }
    assert(piece(w, 0).y > p.y);
    release(peer);
    release(w);
}

static void nearby_support(void) {
    World *w = empty();
    fill(w, (PropRect){20, 30, 1000, 1}, WOOD);
    sim_write(w, 20, 30, AIR);
    sim_write(w, 21, 29, ROCK); // Added later in the same batch.
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(!w->rigid && w->work.support_visits == 1);

    // The far end belongs to another grid. Stop at the seam even though
    // the stored cells continue past the boundary.
    sim_mark(&w->excluded, 1);
    sim_write(w, 21, 29, AIR);
    assert(sim_step(w, &(Frame){.tick = 2}, false));
    assert(!w->rigid && w->work.support_visits == TILE - 21);
    assert(sim_at(w, 63, 30) == WOOD);
    release(w);
}

static void fragments(const TextureCatalog *textures) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_resume_assets(w, 42, 0, (Activity){0}, textures));
    fill(w, (PropRect){30, 30, 6, 1}, WOOD);
    sim_write(w, 32, 30, AIR);
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(!w->rigid && w->transfers.removed == 5);
    for (int x = 30; x < 36; ++x)
        assert(!sim_at(w, x, 30));

    assert(rigid_open(w));
    fill(w, (PropRect){80, 60, 1, 4}, WOOD);
    fill(w, (PropRect){81, 60, 1, 4}, ROCK);
    fill(w, (PropRect){81, 60, 1, 4}, AIR);
    fill(w, (PropRect){80, 64, 1, 2}, WOOD);
    sim_write(w, 80, 64, AIR);
    assert(sim_step(w, &(Frame){.tick = 2}, false));
    assert(w->work.support_visits == 5 && w->transfers.removed == 1);
    assert(piece(w, 0).pixels == 4 && rigid_at(w, 80, 60) == WOOD);
    RigidSave *save = rigid_save(w);
    assert(save && rigid_restore(w, save));
    free(save);

    // Check the entire span before splitting into bounded masks.
    fill(w, (PropRect){200, 100, 302, 1}, WOOD);
    sim_write(w, 502, 100, ROCK);
    sim_write(w, 200, 100, AIR);
    assert(sim_step(w, &(Frame){.tick = 3}, false));
    assert(w->work.support_visits == 301 && sim_at(w, 201, 100) == WOOD);
    sim_write(w, 502, 100, AIR);
    assert(sim_step(w, &(Frame){.tick = 4}, false));
    assert(piece(w, 1).pixels == PROP_MAX_WIDTH && piece(w, 2).pixels == 301 - PROP_MAX_WIDTH);
    release(w);
}

static void clearance(void) {
    World *w = empty();
    fill(w, (PropRect){50, 50, 29, 23}, ROCK);
    sim_begin_edits(w);
    assert(rigid_cut_into_prop(w, &(PropCut){.area = {58, 50, 13, 13}}));
    PieceInfo block = piece(w, 0);
    assert(block.width == 11 && block.height == 11 && block.pixels == 121);
    assert(w->transfers.removed == 48);
    for (int y = 50; y <= 63; ++y)
        for (int x = 57; x <= 71; ++x) {
            bool outside = x == 57 || x == 71 || y == 63;
            bool inside = x > 58 && x < 70 && y > 50 && y < 62;
            assert(sim_unit(w, x, y).material == (outside ? ROCK : AIR));
            assert(rigid_at(w, x, y) == (inside ? ROCK : AIR));
        }
    // Pull the block through the open top of its socket.
    Frame frame = {.tick = 1, .slots = {{64, 56, GRAB, 1, 1, 0}}};
    assert(sim_step(w, &frame, false) && rigid_grip(w, 0).id == block.id);
    frame.slots[0] = (Input){64, 24, DRAG, 1, 0, 0};
    for (frame.tick = 2; frame.tick <= 30; ++frame.tick)
        assert(sim_step(w, &frame, false));
    assert(piece(w, 0).y + block.height < 50);
    release(w);
}

static void masked_rim(void) {
    World *w = empty();
    fill(w, (PropRect){0, 0, 9, 9}, ROCK);
    PropCut thin = {.area = {0, 0, 2, 9}, .shards = 4};
    assert(rigid_cut_into_prop(w, &thin) && !w->rigid && w->transfers.removed == 18);
    for (int y = 0; y < 9; ++y)
        assert(!sim_unit(w, 0, y).material && !sim_unit(w, 1, y).material);

    fill(w, (PropRect){0, 0, 9, 9}, ROCK);
    uint8_t mask[81];
    memset(mask, 1, sizeof mask);
    mask[40] = 0;
    PropCut cut = {.area = {0, 0, 9, 9}, .mask = mask, .mask_size = sizeof mask};
    assert(rigid_cut_into_prop(w, &cut));
    assert(piece(w, 0).pixels == 40 && w->transfers.removed == 18 + 40);
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 9; ++x) {
            bool interior = x && y && x < 8 && y < 8 && (abs(x - 4) > 1 || abs(y - 4) > 1);
            assert(rigid_at(w, x, y) == (interior ? ROCK : AIR));
            assert(sim_unit(w, x, y).material == (x == 4 && y == 4 ? ROCK : AIR));
        }
    release(w);
}

static void transfer(void) {
    World *w = empty();
    PropDef def = {.width = 1, .height = 1, .material = WOOD};
    assert(rigid_spawn_prop(w, &def, 75, 70, 43));
    def.background = true;
    assert(rigid_spawn_prop(w, &def, 76, 70, 44));
    const uint8_t row[] = {ROCK, AIR, ROCK, WOOD, ROCK, AIR, AIR, WATER, GRAIN, SMOKE, EMBER, FUSE};
    for (size_t i = 0; i < sizeof row; ++i)
        sim_write(w, 62 + i, 70, row[i]);
    sim_write(w, 65, 71, ROCK); // Diagonal to both islands.
    TextureId id = demo_id(TEXTURE_GRAIN);
    const Texture *image = texture_get(w->textures, id);
    assert(image && image->pixels[0]);
    art_edit(&w->wall, sim_tile(62, 70))[sim_index(62, 70)] = 'C';
    art_edit(&w->wall, sim_tile(64, 70))[sim_index(64, 70)] = texture_ref(id, 0);
    sim_begin_edits(w);
    PropCut cut = {.area = {61, 69, 17, 4}};
    assert(rigid_cut_into_prop(w, &cut));
    assert(piece(w, 0).instance == 43 && piece(w, 1).instance == 44);
    for (int i = 2; i < 7; ++i) {
        PieceInfo info = piece(w, i);
        assert(info.pixels == 1 && !info.anchored && !info.background);
        assert(info.material == (i == 4 ? WOOD : ROCK));
    }
    PieceInfo info;
    assert(!rigid_piece(w, 7, &info));
    for (int i = 7; i < (int)sizeof row; ++i)
        assert(sim_unit(w, 62 + i, 70).material == row[i]);
    assert(!w->transfers.added && !w->transfers.removed);
    assert(!art_read(&w->wall, sim_tile(62, 70))[sim_index(62, 70)]);
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    memcpy(v->cells, w->cells, CELLS);
    rigid_draw(w, v->cells, &v->overlay);
    assert(texel(v, 62, 70) == 'C' && texel(v, 64, 70) == image->pixels[0]);
    assert(texture_cut(texel(v, 65, 70)) && (uint8_t)texel(v, 65, 70) == WOOD);
    free(v);
    cut.delete_others = true;
    assert(rigid_cut_into_prop(w, &cut));
    assert(w->transfers.removed == 5 && !rigid_piece(w, 7, &info));
    assert(piece(w, 0).instance == 43 && piece(w, 1).instance == 44);
    release(w);
}

static void policies(void) {
    World *w = empty();
    uint8_t soil = game_material_find(demo.lua, w->mat, "soil");
    fill(w, (PropRect){20, 20, 4, 1}, soil);
    sim_write(w, 24, 20, ROCK);
    sim_write(w, 25, 20, WATER);
    PropCut cut = {.area = {19, 19, 8, 3}, .filtered = true};
    material_add(&cut.filter, soil);
    assert(rigid_cut_into_prop(w, &cut) && !w->rigid);
    cut.fallback = WATER;
    assert(!rigid_cut_into_prop(w, &cut));
    cut.fallback = soil;
    assert(!rigid_cut_into_prop(w, &cut));
    cut.fallback = ROCK;
    assert(rigid_cut_into_prop(w, &cut));
    assert(piece(w, 0).material == ROCK && piece(w, 0).pixels == 3);
    // The unselected rock stays in place, with one cell of clearance.
    assert(w->transfers.converted == 3 && w->transfers.removed == 1);
    assert(!sim_unit(w, 23, 20).material && !rigid_at(w, 23, 20));
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    rigid_draw(w, v->cells, &v->overlay);
    assert(texture_cut(texel(v, 20, 20)) && (uint8_t)texel(v, 20, 20) == soil);
    free(v);
    cut.fallback = AIR;
    cut.delete_solids = true;
    sim_write(w, 23, 20, soil);
    assert(rigid_cut_into_prop(w, &cut));
    assert(!sim_unit(w, 23, 20).material && sim_unit(w, 24, 20).material == ROCK);
    assert(sim_unit(w, 25, 20).material == WATER && w->transfers.removed == 2);
    release(w);
}

static void falling_patterns(void) {
    World *w = empty();
    w->origin = (Origin){-128, -128};
    uint8_t soil = game_material_find(demo.lua, w->mat, "soil");
    fill(w, (PropRect){55, 55, 10, 18}, ROCK);
    fill(w, (PropRect){65, 55, 10, 18}, soil);
    art_edit(&w->wall, sim_tile(65, 63))[sim_index(65, 63)] = 'C';
    sim_begin_edits(w);
    PropCut cut = {.area = {-73, -73, 20, 18}, .fallback = ROCK};
    assert(rigid_cut_into_prop(w, &cut));
    // Two adjacent sources stay separate even though both now use rock physics.
    for (int i = 0; i < 2; ++i) {
        PieceInfo p = piece(w, i);
        assert(p.material == ROCK && p.width == 9 && p.height == 16 && p.pixels == 144);
    }
    assert(w->transfers.converted == 144);
    for (int i = 1; i <= 20; ++i)
        assert(sim_step(w, &(Frame){.tick = i}, false));
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    rigid_draw(w, v->cells, &v->overlay);
    uint64_t noise = seed_word(w->seeds.view, 3);
    for (int i = 0; i < 2; ++i) {
        PieceInfo p = piece(w, i);
        assert(p.y > 57 && !p.sine);
        uint8_t id = i ? soil : ROCK;
        for (int y = 0; y < p.height; ++y)
            for (int x = 0; x < p.width; ++x) {
                int wx = -72 + 9 * i + x, wy = -72 + y;
                int shade =
                    texture_pattern(w->mat->cells[id].pattern, wx, wy, seed_xy(noise, wx, wy));
                Texel expected = CUT_INK + (shade - 1) * 256 + id;
                if (wx == -63 && wy == -65)
                    expected = 'C';
                assert(texel(v, (int)(p.x + 0.5f) + x, (int)(p.y + 0.5f) + y) == expected);
            }
    }
    free(v);
    release(w);
}

static void clipping(void) {
    World *w = empty();
    w->origin = (Origin){-64, -64};
    w->activity.limited = true;
    w->activity.remaining[0] = w->activity.remaining[2] = w->activity.remaining[3] = 1;
    w->activity.wait[2] = COLD;
    sim_mark(&w->excluded, 3);
    fill(w, (PropRect){0, 1, 256, 1}, ROCK);
    uint8_t mask[4 * 257] = {0};
    for (int row = 1; row <= 3; ++row)
        memset(mask + row * 257 + 2, 255, 255);
    PropCut cut = {.area = {-65, -65, 257, 4}, .mask = mask, .mask_size = sizeof mask - 1};
    assert(!rigid_cut_into_prop(w, &cut));
    cut.mask_size++;
    assert(rigid_cut_into_prop(w, &cut));
    assert(piece(w, 0).pixels == 61 && sim_unit(w, 0, 1).material == ROCK);
    for (int x = 1; x < 256; ++x) {
        assert(sim_unit(w, x, 1).material == (x < 64 ? AIR : ROCK));
        assert(rigid_at(w, x, 1) == (x > 1 && x < 63 ? ROCK : AIR));
    }
    cut = (PropCut){.area = {INT32_MIN, INT32_MAX, INT32_MAX, 1}};
    assert(rigid_cut_into_prop(w, &cut));
    cut.area.x = 2;
    assert(!rigid_cut_into_prop(w, &cut));
    release(w);
}

static uint64_t split(PropRect area, int shards) {
    World *w = empty();
    int interior = area.width * area.height;
    area.width += 2;
    area.height += 2;
    fill(w, area, ROCK);
    sim_begin_edits(w);
    assert(rigid_cut_into_prop(w, &(PropCut){.area = area, .shards = shards}));
    PieceInfo info;
    int n = 0, sum = 0;
    while (rigid_piece(w, n, &info)) {
        assert(info.width <= PROP_MAX_WIDTH && info.height <= PROP_MAX_HEIGHT);
        assert(info.width * info.height <= PROP_MAX_PIXELS && info.pixels);
        sum += info.pixels;
        ++n;
    }
    assert(n > 1 && sum + w->transfers.removed == (unsigned)(area.width * area.height));
    if (shards) {
        assert(n == shards);
        if (area.height > 3)
            assert(sum < interior);
    } else
        assert(sum == interior); // No extra rims at automatic splits.
    int occupied = 0;
    for (int y = area.y; y < area.y + area.height; ++y)
        for (int x = area.x; x < area.x + area.width; ++x) {
            assert(!sim_unit(w, x, y).material);
            if (x == area.x || x == area.x + area.width - 1 || y == area.y ||
                y == area.y + area.height - 1)
                assert(!rigid_at(w, x, y));
            occupied += rigid_at(w, x, y) == ROCK;
        }
    assert(occupied == sum);
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    uint64_t digest = w->digest;
    release(w);
    return digest;
}

static void host(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    int status = luaL_dostring(
        game.lua, "assert(not pcall(world.cut_into_prop,1,1,1,1))\n"
                  "function game.on_start() world.add_active_zone(64,64,64,64) end\n"
                  "function game.on_tick(t)\n"
                  " if t=='2' then\n"
                  "  for _,bad in ipairs{{mask='x'}, {filter='unknown'}, {fallback='water'},"
                  "   {shards=1},{shards=17},{delete='oops'},{delete='all',fallback='wood'},"
                  "   {extra=1}} do assert(not pcall(world.cut_into_prop,70,70,3,1,bad)) end\n"
                  "  world.spawn_material('rock',70,70)\n"
                  "  world.spawn_material('wood',74,70)\n"
                  "  world.spawn_material('rock',72,70)\n"
                  "  world.spawn_material('water',73,70)\n"
                  "  local mask=string.rep(string.char(1,1,1,0,1,1,1),3)\n"
                  "  world.cut_into_prop(69,69,7,3,{mask=mask,filter='rock'})\n"
                  "  world.cut_into_prop(70,70,4,1,{filter='#wet',delete='all'})\n"
                  "  assert(world.cell(70,70)=='air')\n"
                  " elseif t=='3' then\n"
                  "  assert(world.cell(70,70)=='air' and world.cell(74,70)=='wood')\n"
                  "  assert(world.cell(72,70)=='rock' and world.cell(73,70)=='air')\n"
                  "  local list=world.props(); assert(#list==1 and list[1].pixels==1)\n"
                  " end\nend");
    assert(!status && game_start_world(&game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, false, RESIDENT, true, game.textures));
    game_play_attach(&game, s);
    assert(session_seal(s) && session_seal(s) && session_seal(s));
    TestStream *link = calloc(1, sizeof *link);
    assert(link);
    stream_check(link, s, 0);
    free(link);
    session_close(s);
    free(s);
    game_close(&game);
}

static bool cutter_press(void *queue, Input input) {
    return session_input(queue, 0, input);
}

static void screen_cutter(Game *game, Session *s) {
    World *w = &s->world;
    fill(w, (PropRect){360, 340, 40, 20}, ROCK);
    fill(w, (PropRect){400, 340, 9, 20}, ROCK);
    GameLocal local = {.game = game, .queue = s, .press = cutter_press};
    GameEvent e = {.kind = "key_down",
                   .key = "C",
                   .size = session_viewport(512),
                   .camera = {-112, -110},
                   .x = 200,
                   .y = 10};
    bool quit = false;
    assert(game_local_event(&local, &e, &quit) && !quit);
    e.key = "Tab";
    for (int i = 0; i < 7; ++i)
        assert(game_local_event(&local, &e, &quit) && !quit);
    e.kind = "button_down";
    e.button = 1;
    assert(game_local_event(&local, &e, &quit) && !quit && session_seal(s));
    assert(sim_unit(w, 380, 350).material == ROCK); // The title bar cannot cut.

    e.y = 200;
    e.shift = true;
    assert(game_local_event(&local, &e, &quit) && !quit && session_seal(s));
    assert(sim_unit(w, 360, 340).material == AIR);
    assert(sim_unit(w, 399, 350).material == AIR);
    assert(sim_unit(w, 400, 350).material == ROCK);
    PieceInfo p;
    int shards = 0;
    for (int i = 0; rigid_piece(w, i, &p); ++i)
        if (p.material == ROCK && p.x >= 360 && p.x < 400 && p.y >= 340 && p.y < 360)
            ++shards;
    assert(shards > 1 && shards <= 16);
    Input held;
    assert(game_local_sample(&local, 2, 0, false, true, &held) && held.op == IDLE);
}

// Send the demo's recorded tap format through its actual host callback.
static void cutters(void) {
    Game game = {0};
    assert(game_load("demos/default", GAME_HOST, &game) && game_start_world(&game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
    game_play_attach(&game, s);
    assert(session_input(s, 0, (Input){.radius = 1}) && session_seal(s));
    World *w = &s->world;
    for (int square = 0; square <= 1; ++square) {
        int x = 330 + 30 * square, y = 400;
        fill(w, (PropRect){x - 4, y - 4, 9, 9}, ROCK);
        Input tap = {
            .x = x, .y = y, .op = CUSTOM, .radius = 18 + 16 * square, .action = 1 + square};
        assert(session_input(s, 0, tap) && session_seal(s));
        for (int j = -4; j <= 4; ++j)
            for (int i = -4; i <= 4; ++i) {
                bool selected = square || i * i + j * j <= 16;
                assert(sim_unit(w, x + i, y + j).material == (selected ? AIR : ROCK));
                int dx = abs(i) + 1, dy = abs(j) + 1;
                bool interior = square ? dx <= 4 && dy <= 4 : dx * dx + dy * dy <= 16;
                assert(rigid_at(w, x + i, y + j) == (interior ? ROCK : AIR));
            }
    }
    uint8_t ice = game_material_find(game.lua, w->mat, "ice");
    uint8_t soil = game_material_find(game.lua, w->mat, "soil");
    // Exercise each other tool in palette order with the same square brush.
    enum { CRACK_4, CRACK_16, ROCK_CUT, ICE_CUT, SOIL_CAST, CUT_CLEAR };
    const uint8_t sources[] = {ROCK, ROCK, ROCK, ice, soil, soil};
    const int bodies[] = {4, 16, 1, 1, 1, 0};
    for (int i = CRACK_4; i <= CUT_CLEAR; ++i) {
        int x = 286 + i * 16, y = 378;
        fill(w, (PropRect){x - 4, y - 4, 9, 9}, sources[i]);
        bool filtered = i == ROCK_CUT || i == ICE_CUT;
        if (filtered) {
            sim_write(w, x - 5, y, ROCK); // Hold the unselected wood beside the cut.
            sim_write(w, x - 4, y, WOOD);
        }
        if (i == CUT_CLEAR)
            sim_write(w, x, y, WATER);
        Input tap = {x, y, CUSTOM, 34 + 32 * (i + 1), 3 + i, 0};
        assert(session_input(s, 0, tap) && session_seal(s));
        assert(!sim_unit(w, x, y).material);
        if (filtered)
            assert(sim_unit(w, x - 4, y).material == WOOD);
        PieceInfo p;
        int count = 0;
        for (int j = 0; rigid_piece(w, j, &p); ++j)
            if (p.x >= x - 4 && p.x <= x + 4 && p.y >= y - 4 && p.y <= y + 4) {
                assert(p.material == (i == ICE_CUT ? ice : ROCK));
                ++count;
            }
        assert(count == bodies[i]);
    }
    screen_cutter(&game, s);
    session_close(s);
    free(s);
    game_close(&game);
}

int main(void) {
    Game depths = {0};
    assert(game_load("demos/depths", GAME_HOST, &depths) && game_start_world(&depths, 42));
    nearby_support();
    bridge(demo_textures());
    bridge(depths.textures);
    fragments(depths.textures);
    game_close(&depths);
    clearance();
    masked_rim();
    transfer();
    policies();
    falling_patterns();
    clipping();
    split((PropRect){10, 20, 300, 1}, 0);
    split((PropRect){10, 20, 1, 300}, 0);
    split((PropRect){10, 20, 100, 90}, 0);
    split((PropRect){10, 20, 16, 1}, 16);
    PropRect block = {10, 20, 42, 42};
    uint64_t first = split(block, 4), second = split(block, 4);
    assert(first == second);
    split(block, 16);
    host();
    cutters();
}
