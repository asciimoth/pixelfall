#include "demo.h"
#include "stream_check.h"
#include "regions.h"

#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static Session *open_route(Route route) {
    Session *s = malloc(sizeof *s);
    assert(s);
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(regions_open(s, route));
    return s;
}

static void close_route(Session *s) {
    regions_close(s);
    free(s);
}

static int flames(const World *w) {
    int n = 0;
    for (int t = 0; t < TILES; ++t)
        for (int i = 0; i < TILE * TILE; ++i)
            n += w->cells[t][i] == FIRE;
    return n;
}

static void project_player(void *context, const World *world, Camera camera) {
    const Player *p = &world->players[3];
    if (p->spawned) {
        Player *projected = context;
        assert(!projected->spawned);
        *projected = *p;
        projected->x -= camera.left * SUBCELL;
        projected->y -= camera.top * SUBCELL;
    }
}

// A camera switch must change the crop, leave the verified snapshot
// intact and not change any subsequent simulation decision.
static void camera(Session *s) {
    Snapshot *other = malloc(sizeof *other);
    assert(other);
    const Snapshot *local = session_view(s, UINT64_MAX);
    uint64_t digest = s->world.digest;
    regions_draw(s, other, 3);
    assert(other->players[3].spawned && !other->players[0].spawned);
    assert(local->players[0].spawned && !local->players[3].spawned);
    bool different = false;
    for (int y = 0; y < STATION_H / TILE; ++y)
        different |= memcmp(local->cells[y * COLS], other->cells[y * COLS], STATION_W * TILE) != 0;
    assert(different);
    assert(s->world.digest == digest);
    free(other);
}

static int mass(const World *w) {
    int total = rigid_stats(w).airborne;
    PieceInfo piece;
    for (int i = 0; rigid_piece(w, i, &piece); ++i)
        total += piece.pixels + piece.volume;
    for (int t = 0; t < TILES; ++t)
        for (int j = 0; j < TILE * TILE; ++j)
            total += w->cells[t][j] != AIR;
    return total;
}

static void transfer(void) {
    Session *s = open_route(SHARED);
    const World *room = regions_page(s, -1, -1);
    assert(room && room == regions_page(s, 0, 0) && !regions_page(s, 0, 192));
    // Open a single outlet across the page edge.
    assert(session_input(s, 0, (Input){184, 376, ERASE, 10, 0, 0}));
    int total = 0, units = mass(room);
    for (int i = 1; i <= 50; ++i) {
        assert(session_seal(s));
        RegionStats stats = regions_stats(s);
        total += stats.crossings;
        room = regions_page(s, -1, -1);
        units += (int)room->transfers.added - (int)room->transfers.removed;
        assert(mass(room) + total == units);
        if (!total)
            continue;
        const World *below = regions_page(s, 0, 192);
        assert(below && below->active == total);
        if (below->tick == 1) {
            int top = 0;
            for (int x = 0; x < ROOM_W; ++x)
                top += sim_at(below, x, 0) == WATER;
            assert(top == total);
        }
    }
    assert(total > 0);
    close_route(s);
}

int main(void) {
    assert(regions_tile(-1, -65).x == -1 && regions_tile(-1, -65).y == -2);
    assert(regions_tile(-64, 64).x == -1 && regions_tile(-64, 64).y == 1);
    transfer();
    Session *a = open_route(TRAVEL), *b = open_route(TRAVEL);
    regions_configure(b, true, NULL, NULL);
    TestStream *link = calloc(1, sizeof *link);
    Snapshot *crop = malloc(sizeof *crop);
    assert(link && crop);
    link->client.station = link->base.view.station = true;
    uint64_t frozen = 0, ejected = 0, landed = 0, crossings = 0;
    bool negative = false, crossed = false;
    for (int i = 1; i <= ROUTE_TICKS; ++i) {
        assert(regions_demo(a));
        Frame f = {.tick = i};
        for (int slot = 0; slot < PLAYERS; ++slot)
            f.slots[slot] = a->controls[slot].latest;
        assert(session_seal(a));
        regions_draw(a, crop, 3);
        Player projected = {0};
        Origin origin = regions_visit_view(a, 3, project_player, &projected);
        assert(projected.spawned && projected.x == crop->players[3].x &&
               projected.y == crop->players[3].y);
        Position center = regions_position(a, 3);
        assert(origin.x + projected.x / SUBCELL + PLAYER_W / 2 == center.x);
        assert(origin.y + projected.y / SUBCELL + PLAYER_H / 2 == center.y);
        const StreamView *client = stream_update(link, crop, 3, 0);
        assert(client->state.live.right == VIEW_W / TILE &&
               client->state.live.bottom == VIEW_H / TILE);
        assert(client->state.players[3].spawned);
        assert(regions_step(b, &f, true));
        if (a->world.digest != b->world.digest) {
            fprintf(stderr, "Different at tick %d\n", i);
            abort();
        }
        RegionStats stats = regions_stats(a);
        RegionStats ref = regions_stats(b);
        ejected += stats.ejected;
        landed += stats.landed;
        crossings += stats.crossings;
        assert(stats.changed == ref.changed && stats.tested < ref.tested);
        Position pos = regions_position(a, 0);
        if (pos.x == -1)
            negative = true;
        if (negative && pos.x >= 0)
            crossed = true;
        const World *home = regions_page(a, 0, 0);
        assert(home && home->tick == (uint64_t)i);
        if (i == 1)
            assert(stats.pages == 1);
        if (i == 12)
            assert(rigid_stats(home).bodies == 2);
        if (i == 85) {
            assert(stats.pages == 2);
            for (int slot = 0; slot < PLAYERS; ++slot)
                assert(home->players[slot].spawned == (slot < 2));
        }
        if (i == 198)
            camera(a);
        if (i == 420) {
            // The center can already be smoke. Check the ignition brush's footprint.
            const World *room = regions_page(a, -60 * TILE, -18 * TILE);
            bool burning = false;
            for (int x = 591 - 4; x <= 591 + 4; ++x)
                burning |= sim_at(room, x, 300) == FIRE;
            assert(burning);
        }
        if (i == 169)
            assert(stats.tiles == 700 && stats.pages == 5);
        const World *away = regions_page(a, -60 * TILE, -18 * TILE);
        if (i == 540) {
            assert(away && away->tick == 372);
            assert(flames(away) > 0 && rigid_stats(away).bodies == 7 &&
                   sim_at(away, 400, 28) == ROCK);
            frozen = away->digest;
        }
        if (i > 540 && i < 651) {
            assert(!away && regions_page(b, -60 * TILE, -18 * TILE)->digest == frozen);
            assert(stats.frozen >= 1);
        }
        if (i == 541)
            assert(stats.stored > 0);
        if (i == 651 || i == 701) {
            assert(stats.loaded > 0 && away && away->digest != frozen);
            assert(flames(away) > 0 && rigid_stats(away).bodies == 7 &&
                   sim_at(away, 400, 28) == ROCK);
            const World *resident = regions_page(b, -60 * TILE, -18 * TILE);
            assert(!memcmp(away->cells, resident->cells, CELLS));
            assert(art_equal(&away->wall, &resident->wall));
            assert(rigid_stats(away).masks == rigid_stats(resident).masks);
        }
        if (i == 651)
            assert(away->tick == 373 && !away->players[3].spawned);
        if (i == 701)
            assert(away && away->tick == 423 && away->players[3].spawned);
        if (i == APPROACH) {
            assert(stats.tiles == 290 && rigid_stats(home).bodies == 12);
            assert(rigid_at(home, 319, 12) == WOOD && rigid_at(home, 320, 12) == WOOD);
            assert(sim_at(home, 320, 63) == WATER && sim_at(home, 320, 64) == AIR);
        }
        if (i == APPROACH + 1)
            assert(sim_at(home, 320, 64) == WATER);
        if (i >= APPROACH) {
            for (int slot = 0; slot < PLAYERS; ++slot) {
                assert(home->players[slot].spawned != a->world.players[slot].spawned);
                Position at = regions_position(a, slot);
                // The two groups follow separate paths onto the same
                // walkway, then pass through each other near the center.
                if (i == APPROACH)
                    assert(slot % 2 ? at.x >= 460 : at.x <= -440);
                if (i == ROUTE_TICKS)
                    assert(!a->world.players[slot].spawned && abs(at.x) < 24);
            }
        }
        if (i == ROUTE_TICKS) {
            assert(regions_position(a, 0).x > regions_position(a, 1).x);
            assert(stats.tiles == 150 && rigid_stats(home).bodies == 12);
        }
    }
    printf("travel %016" PRIx64 " ejected %" PRIu64 " landed %" PRIu64 " crossings %" PRIu64 "\n",
           a->world.digest, ejected, landed, crossings);
    assert(crossed && ejected == 63 && landed == ejected && crossings == 8095);
    free(crop);
    free(link);
    close_route(a);
    close_route(b);
    return 0;
}
