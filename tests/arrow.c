#include "checkpoint.h"
#include "demo.h"
#include "stream_check.h"

#include <math.h>

static World *room(int x, int y, bool limited) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_resume_assets(w, 1, 0, (Activity){.limited = limited}, demo_textures()));
    w->players[0] = (Player){.x = x * SUBCELL, .y = y * SUBCELL, .spawned = true, .flying = true};
    return w;
}

static void close_room(World *w) {
    rigid_close(w);
    free(w);
}

static void step(World *w, Input in) {
    Frame frame = {.tick = w->tick + 1, .slots = {in}};
    assert(sim_step(w, &frame, false));
}

static Input shot(int x, int y, bool burning) {
    return (Input){x, y, burning ? SHOOT_FIRE_ARROW : SHOOT_ARROW, 1, 1, 0};
}

static World *restore(const World *w) {
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *peer = checkpoint_decode(data, size, w->seeds.game, w->tick, true, w->textures);
    free(data);
    assert(peer && peer->digest == w->digest);
    return peer;
}

static bool flying_ink(Texel ink) {
    return ink >= ARROW_FEATHER && ink <= ARROW_LAST_INK;
}

static PropRect ink_bounds(const Snapshot *view, PropRect area, uint8_t ink) {
    int left = area.x + area.width, top = area.y + area.height, right = area.x, bottom = area.y;
    for (int y = area.y; y < area.y + area.height; ++y)
        for (int x = area.x; x < area.x + area.width; ++x) {
            Texel color = session_texel(view, x, y);
            if (ink ? color != ink : !flying_ink(color))
                continue;
            if (x < left)
                left = x;
            if (x >= right)
                right = x + 1;
            if (y < top)
                top = y;
            if (y >= bottom)
                bottom = y + 1;
        }
    return right > left ? (PropRect){left, top, right - left, bottom - top} : (PropRect){0};
}

static void player_hit(bool burning) {
    World *w = room(30, 50, false);
    DemoHits events;
    demo_track_damage(w, &events);
    w->players[1] = w->players[0];
    w->players[1].x = 72 * SUBCELL;
    Input in = shot(140, 55, burning), idle = {0};
    uint8_t wire[INPUT_BYTES];
    assert(frame_write_input(wire, sizeof wire, in) && frame_read_input(&in, wire, sizeof wire));
    in.action = 0;
    assert(!frame_valid_slot(in));
    in.action = 1;
    step(w, in);

    Snapshot *view = calloc(1, sizeof *view);
    TestStream *link = calloc(1, sizeof *link);
    assert(view && link);
    art_reset(&view->overlay.texel);
    TileSet pending = {0};
    sim_include(&pending, (TileRect){0, 0, COLS, ROWS});
    session_capture(w, view, NULL, &pending);
    stream_update(link, view, 0, 1);
    assert(flying_ink(session_texel(view, 44, 55)));
    assert(!rigid_marked(view->overlay.background, 44, 55) && sim_at(w, 44, 55) == AIR);
    if (burning)
        assert(ink_bounds(view, (PropRect){37, 53, 9, 5}, ARROW_FLAME).width);

    World *peer = restore(w);
    for (int tick = 2; tick <= 4; ++tick) {
        step(w, idle);
        step(peer, idle);
        assert(peer->digest == w->digest);
        if (tick < 4)
            assert(!events.players[1]);
    }
    assert(!events.players[0] && events.players[1] == (burning ? 2u : 1u));
    assert(events.player_kinds[DAMAGE_ARROW] == 1 && events.player_kinds[DAMAGE_BURN] == burning);
    assert(w->players[1].burning == burning && !rigid_stats(w).airborne);
    PieceInfo arrow;
    assert(rigid_piece(w, 0, &arrow) && arrow.background && !arrow.anchored && arrow.tmp);
    session_capture(w, view, NULL, &pending);
    stream_update(link, view, 0, 1);
    assert(!flying_ink(session_texel(view, 44, 55)));
    assert(rigid_marked(view->overlay.background, 68, 55));
    step(w, idle);
    step(peer, idle);
    assert(peer->digest == w->digest && events.players[1] == (burning ? 3u : 1u));
    assert(!rigid_stats(w).airborne);
    free(link);
    free(view);
    close_room(peer);
    close_room(w);
}

static void prop_hit(bool burning) {
    World *w = room(30, 50, false);
    demo_damage(w);
    assert(rigid_spawn(w, (Input){45, 55, SPAWN_BOX(4), 4, 1, BACKGROUND_PROP}));
    assert(rigid_spawn(w, (Input){62, 55, SPAWN_BOX(4), 4, 2, 0}));
    step(w, shot(140, 55, burning));
    assert((rigid_at(w, 44, 55) >= FIRE) == burning);
    assert(rigid_stats(w).bodies == 2);
    step(w, (Input){0});
    step(w, (Input){0});
    PieceInfo background, foreground, arrow;
    assert(rigid_piece(w, 0, &background) && background.background && background.pixels == 16);
    assert(rigid_piece(w, 1, &foreground) && !foreground.background && foreground.pixels == 15);
    assert(rigid_piece(w, 2, &arrow) && arrow.background && !arrow.anchored);
    assert((rigid_foreground_at(w, 61, 55) >= FIRE) == burning);
    close_room(w);
}

static void anchor(uint8_t cell, bool diagonal) {
    World *w = room(30, 50, false);
    int x = 41, y = diagonal ? 63 : 55;
    if (cell == GRAIN)
        for (int i = x - 1; i <= x + 1; ++i)
            sim_write(w, i, y + 1, ROCK);
    sim_write(w, x, y, cell);
    step(w, shot(79, diagonal ? 101 : 55, false));
    PieceInfo pinned, after;
    assert(rigid_piece(w, 0, &pinned) && pinned.background && pinned.anchored && pinned.tmp);
    assert(!rigid_piece(w, 1, &after));
    World *peer = restore(w);
    for (int tick = 0; tick < 3; ++tick) {
        step(w, (Input){0});
        step(peer, (Input){0});
        assert(w->digest == peer->digest);
    }
    assert(rigid_piece(w, 0, &after) && after.x == pinned.x && after.y == pinned.y);
    for (int i = 0; i < 2; ++i) {
        World *world = i ? peer : w;
        if (cell == GRAIN)
            sim_write(world, x, y + 1, AIR);
        else
            sim_write(world, x, y, AIR);
        step(world, (Input){0});
        assert(rigid_piece(world, 0, &after) && after.background && !after.anchored);
        if (cell == GRAIN)
            assert(sim_at(world, x, y + 1) == GRAIN);
    }
    assert(w->digest == peer->digest);
    close_room(peer);
    close_room(w);
}

static void burn_wood(void) {
    World *w = room(30, 50, false);
    sim_write(w, 41, 55, WOOD);
    step(w, shot(79, 55, true));
    assert(sim_at(w, 41, 55) == NEW_FIRE);
    PieceInfo arrow;
    assert(rigid_piece(w, 0, &arrow) && arrow.background && !arrow.anchored);
    close_room(w);
}

static void active_edge(void) {
    World *w = room(690, 300, true);
    Input idle = {.radius = 1};
    step(w, shot(ROOM_W - 1, 305, false));
    Snapshot *view = calloc(1, sizeof *view);
    assert(view);
    art_reset(&view->overlay.texel);
    TileSet pending = {0};
    sim_include(&pending, (TileRect){0, 0, COLS, ROWS});
    session_capture(w, view, NULL, &pending);
    assert(ink_bounds(view, (PropRect){696, 303, 12, 5}, 0).width);
    for (int t = 2; t <= 35; ++t)
        step(w, idle);
    session_capture(w, view, NULL, &pending);
    assert(ink_bounds(view, (PropRect){1102, 365, 15, 12}, 0).width);
    for (int t = 36; t <= 43; ++t)
        step(w, idle);
    session_capture(w, view, NULL, &pending);
    assert(!sim_marked(&view->active_tiles, sim_tile(1200, 405)));
    assert(!ink_bounds(view, (PropRect){1095, 365, 130, 60}, 0).width);
    assert(!rigid_stats(w).bodies);
    free(view);
    close_room(w);
}

static void landed_arrow_expires(void) {
    World *w = room(30, 50, true);
    sim_write(w, 41, 55, ROCK);
    assert(rigid_spawn(w, (Input){100, 100, SPAWN_FIR(1), 1, 1, 0}));
    step(w, shot(79, 55, false));
    PieceInfo arrow, tree;
    assert(rigid_piece(w, 1, &arrow) && arrow.anchored && arrow.tmp);

    w->players[0].x = 2000 * SUBCELL;
    Input idle = {.radius = 1};
    for (int tick = 0; tick < GRACE; ++tick)
        step(w, idle);
    assert(rigid_stats(w).bodies == 2);
    step(w, idle);
    assert(w->transfers.removed == arrow.pixels);
    assert(rigid_stats(w).bodies == 1 && rigid_piece(w, 0, &tree) && !tree.tmp);
    assert(rigid_at(w, 38, 55) == AIR);
    w->players[0].x = 30 * SUBCELL;
    step(w, idle);
    assert(rigid_stats(w).bodies == 1);
    close_room(w);
}

static void temporary_limit(void) {
    World *w = room(30, 50, true);
    for (int y = 50; y <= 60; ++y)
        sim_write(w, 41, y, ROCK);
    assert(rigid_spawn(w, (Input){100, 100, SPAWN_FIR(1), 1, 1, 0}));
    Input in = shot(79, 55, false);
    for (int i = 0; i < TMP_PROP_LIMIT; ++i) {
        step(w, in);
        ++in.action;
    }
    PieceInfo first, last, tree;
    assert(rigid_stats(w).bodies == TMP_PROP_LIMIT + 1);
    assert(rigid_piece(w, 1, &first) && first.tmp && first.anchored);
    assert(rigid_piece(w, TMP_PROP_LIMIT, &last) && last.id == first.id + TMP_PROP_LIMIT - 1);

    World *peer = restore(w);
    bool kept_oldest = false, evicted_oldest = false;
    for (int i = 0; i < 8; ++i) {
        PieceInfo oldest, outside;
        assert(rigid_piece(w, 1, &oldest));
        assert(rigid_piece(w, TMP_PROP_EVICTION_CHOICES + 1, &outside));
        unsigned new_id = last.id + 1;
        step(w, in);
        step(peer, in);
        ++in.action;
        assert(peer->digest == w->digest && w->transfers.removed == first.pixels);
        assert(rigid_stats(w).bodies == TMP_PROP_LIMIT + 1);
        assert(rigid_piece(w, 0, &tree) && !tree.tmp);
        assert(rigid_piece(w, TMP_PROP_LIMIT, &last) && last.id == new_id);
        PieceInfo remaining;
        assert(rigid_piece(w, TMP_PROP_EVICTION_CHOICES, &remaining) && remaining.id == outside.id);
        assert(rigid_piece(w, 1, &remaining));
        kept_oldest |= remaining.id == oldest.id;
        evicted_oldest |= remaining.id != oldest.id;
    }
    assert(kept_oldest && evicted_oldest);
    close_room(peer);

    // A younger prop in another grid uses the same cap and eviction pool.
    World *other = room(30, 50, false);
    sim_write(other, 41, 55, ROCK);
    step(other, shot(79, 55, false));
    World *worlds[] = {w, other};
    PieceInfo outside;
    assert(rigid_piece(w, TMP_PROP_EVICTION_CHOICES + 1, &outside));
    assert(rigid_limit_tmp(worlds, 2, seed_word(w->seeds.eviction, w->tick)));
    assert(rigid_stats(w).bodies == TMP_PROP_LIMIT && rigid_stats(other).bodies == 1);
    PieceInfo next;
    assert(rigid_piece(w, TMP_PROP_EVICTION_CHOICES, &next) && next.id == outside.id);
    close_room(other);
    close_room(w);
}

static void ballistics(void) {
    World *w = room(30, 50, false);
    Snapshot *view = calloc(1, sizeof *view);
    assert(view);
    art_reset(&view->overlay.texel);
    TileSet pending = {0};
    sim_include(&pending, (TileRect){0, 0, COLS, ROWS});

    // The launch direction is between a horizontal and a diagonal.
    step(w, shot(250, 120, false));
    session_capture(w, view, NULL, &pending);
    PropRect area = {33, 51, 15, 15};
    PropRect head = ink_bounds(view, area, ARROW_POINT);
    PropRect tail = ink_bounds(view, area, ARROW_FEATHER);
    assert(head.width && tail.width && head.x - tail.x >= 6);
    assert(head.y - tail.y >= 1 && head.y - tail.y <= 4);
    close_room(w);

    w = room(30, 50, false);
    // A nearly level shot clears a short obstacle, then falls onto a taller wall.
    sim_write(w, 225, 55, ROCK);
    for (int y = 50; y <= 110; ++y)
        sim_write(w, 360, y, ROCK);
    step(w, shot(1000, 55, false));
    for (int t = 2; t <= 26; ++t)
        step(w, (Input){0});
    session_capture(w, view, NULL, &pending);
    area = (PropRect){330, 85, 20, 14};
    head = ink_bounds(view, area, ARROW_POINT);
    tail = ink_bounds(view, area, ARROW_FEATHER);
    assert(head.width && tail.width && head.y > tail.y);
    assert(!rigid_stats(w).bodies);
    World *peer = restore(w);
    step(w, (Input){0});
    step(peer, (Input){0});
    assert(w->digest == peer->digest && !rigid_stats(w).bodies);
    step(w, (Input){0});
    step(peer, (Input){0});
    PieceInfo pinned;
    assert(w->digest == peer->digest && rigid_piece(w, 0, &pinned) && pinned.anchored);
    assert(pinned.x > 350 && pinned.y > 88 && pinned.y < 100);
    assert(pinned.sine > .21f && pinned.sine < .27f);
    step(w, (Input){0});
    PieceInfo after;
    assert(rigid_piece(w, 0, &after) && after.sine == pinned.sine);
    close_room(peer);
    close_room(w);
    free(view);
}

static void move_window(void) {
    World *w = room(130, 50, false);
    RigidStore store = {0};
    sim_write(w, 150, 55, ROCK);
    step(w, shot(210, 55, false));
    assert(!rigid_stats(w).bodies && rigid_unload(w, &store));
    close_room(w);

    // Rebase a flying arrow and its target before advancing the tip.
    w = room(130 - TILE, 50, false);
    w->origin.x = TILE;
    w->tick = 1;
    sim_write(w, 150 - TILE, 55, ROCK);
    assert(rigid_reload(w, &store));
    rigid_discard_transients(&store);
    step(w, (Input){0});
    PieceInfo pinned;
    assert(rigid_piece(w, 0, &pinned) && pinned.anchored);
    assert(rigid_unload(w, &store));
    close_room(w);

    // The new window owns the supporting pixel and can dislodge the arrow.
    w = room(130 - 2 * TILE, 50, false);
    w->origin.x = 2 * TILE;
    w->tick = 2;
    sim_write(w, 150 - 2 * TILE, 55, ROCK);
    assert(rigid_reload(w, &store));
    PieceInfo after;
    assert(rigid_piece(w, 0, &after) && after.anchored && after.x == pinned.x - TILE);
    sim_write(w, 150 - 2 * TILE, 55, AIR);
    step(w, (Input){0});
    assert(rigid_piece(w, 0, &after) && !after.anchored && after.tmp);
    assert(rigid_unload(w, &store));
    rigid_discard_transients(&store);
    assert(rigid_reload(w, &store) && !w->rigid);
    rigid_discard(&store);
    close_room(w);
}

static void shot_spread(void) {
    World *w = room(30, 50, false);
    for (int y = 45; y < 110; ++y)
        sim_write(w, 300, y, ROCK);
    Input in = shot(600, 55, false);
    step(w, in);
    ++in.action;
    step(w, in);
    for (int tick = 3; tick <= 25; ++tick)
        step(w, (Input){0});

    PieceInfo first, second;
    assert(rigid_piece(w, 0, &first) && first.anchored);
    assert(rigid_piece(w, 1, &second) && second.anchored);
    // The shots share the same aim and gravity but land a few cells apart.
    float offset = fabsf(first.y - second.y);
    assert(offset > 2 && offset < 15);
    close_room(w);
}

static void custom_projectile(void) {
    World *w = room(30, 50, false);
    TextureCatalog *catalog = texture_create();
    assert(catalog);
    w->textures = catalog;
    Texture *image = texture_image(2, 1, (uint8_t[]){'J', 'P'}, 2);
    Texture *mask = texture_image(1, 3, (uint8_t[]){0, 'J', 0}, 3);
    PropDef d = {.width = ARROW_W,
                 .height = ARROW_H,
                 .image = image,
                 .mask = mask,
                 .tile = true,
                 .speed = 3,
                 .background = true};
    assert(image && mask && rigid_valid_prop(&d) && prop_bind_projectile(catalog, &d));
    texture_release(image);
    texture_release(mask);
    for (int y = 30; y <= 90; ++y)
        sim_write(w, 54, y, ROCK);
    step(w, shot(100, 55, false));
    Snapshot *view = calloc(1, sizeof *view);
    assert(view);
    memcpy(view->cells, w->cells, sizeof view->cells);
    rigid_draw(w, view->cells, &view->overlay);
    // A nearly horizontal shot can skip a pixel as it crosses a row.
    // Both colors should repeat across a single masked stripe.
    int green = 0, pink = 0;
    for (int y = 50; y < 60; ++y)
        for (int x = 20; x < 45; ++x) {
            Texel ink = session_texel(view, x, y);
            if (ink == (OVERLAY_INK | 'J'))
                ++green;
            else if (ink == (OVERLAY_INK | 'P'))
                ++pink;
            else
                assert(!ink);
        }
    assert(green >= 3 && pink >= 3 && abs(green + pink - ARROW_W) <= 1);
    free(view);
    for (int i = 0; i < 3; ++i)
        step(w, (Input){0});
    assert(!rigid_stats(w).bodies);
    for (int i = 0; i < 6; ++i)
        step(w, (Input){0});
    PieceInfo info;
    assert(rigid_piece(w, 0, &info) && !info.anchored && info.pixels == ARROW_W);
    close_room(w);
    texture_destroy(catalog);
}

int main(void) {
    custom_projectile();
    player_hit(false);
    player_hit(true);
    prop_hit(false);
    prop_hit(true);
    anchor(ROCK, true);
    anchor(WOOD, false);
    anchor(GRAIN, false);
    burn_wood();
    active_edge();
    landed_arrow_expires();
    temporary_limit();
    ballistics();
    move_window();
    shot_spread();
}
