#include "scenarios.h"
#include "forecast.h"
#include "stream_check.h"

#include <assert.h>
#include <stdlib.h>

static void deck(const StreamView *v, const Player *p, const Materials *mat) {
    Prediction pending = {0};
    for (unsigned lead = 1; lead <= STREAM_LEAD; ++lead) {
        pending.sent = v->state.sample + lead;
        pending.inputs[pending.sent % STREAM_HISTORY].radius = 1;
        StreamPreview preview = stream_predict(mat, v, 1, &pending, NULL);
        assert(preview.count == lead && preview.player.x == p->x && preview.player.y == p->y);
    }
    if (v->state.frame.tick != 54)
        return;
    assert(v->state.support.moving && v->state.support.vx > 4 * PLAYER_SPEED);
    // Neutral first sample. Relative controls must work on the second.
    pending.sent = v->state.sample + 2;
    Input *in = &pending.inputs[pending.sent % STREAM_HISTORY];
    in->controls = WALK_LEFT;
    StreamPreview step = stream_predict(mat, v, 1, &pending, NULL);
    assert(step.player.x < p->x && step.player.x >= p->x - PLAYER_SPEED);
    *in = (Input){.radius = 1, .op = JUMP, .action = 1};
    StreamPreview jump = stream_predict(mat, v, 1, &pending, NULL);
    assert(jump.player.y < p->y && abs(jump.player.x - p->x) <= PLAYER_SPEED);
}

// Compare both pictures with the same future host tick. Count only the
// foreground changed by prediction. Every other tile contributes equally.
static void compare(const Forecast *f, const StreamView *v, const Snapshot *truth, unsigned *held,
                    unsigned *predicted) {
    TileRect live = v->state.live;
    for (int y = live.top; y < live.bottom; ++y)
        for (int x = live.left; x < live.right; ++x) {
            int i = stream_index(x, y);
            if (!f->changed[i])
                continue;
            const uint64_t *actual = truth->overlay.foreground + (y * COLS + x) * TILE;
            for (int j = 0; j < TILE; ++j) {
                *held += work_count(actual[j] ^ v->tiles[i].foreground[j]);
                *predicted += work_count(actual[j] ^ f->changed[i]->foreground[j]);
            }
        }
}

static void queued_pull(Forecast *f, StreamView *v, const Materials *mat, Input pickup) {
    // The network still retries a kick when the player picks up the box.
    // The next held target should already move the preview. Sending the
    // actual grab after the kick is accepted must not reset the anchor.
    Prediction queued = {.sent = v->state.sample};
    Input kick = {.radius = 1, .op = KICK, .action = 1};
    stream_record(&queued, queued.sent + 1, kick, NULL);
    pickup.action = 2;
    queued.presses[1] = (StreamPress){pickup, queued.sent};
    Origin up = {pickup.x, pickup.y - 100};
    stream_record(&queued, queued.sent + 1, kick, &up);
    stream_record(&queued, queued.sent + 1, kick, &up);
    StreamPreview delayed = stream_predict(mat, v, 1, &queued, NULL);
    assert(delayed.inputs[0].op == KICK && delayed.inputs[1].op == GRAB);
    assert(delayed.inputs[2].op == DRAG && delayed.inputs[2].y == up.y);
    forecast_update(f, v, mat, 1, &delayed);
    assert(f->grips[1].id && f->grips[1].y < pickup.y);
    int lifted = f->grips[1].y;
    stream_record(&queued, queued.sent + 1, pickup, &up);
    delayed = stream_predict(mat, v, 1, &queued, NULL);
    assert(delayed.inputs[3].op == DRAG && delayed.inputs[3].y == up.y);
    forecast_update(f, v, mat, 1, &delayed);
    assert(f->grips[1].y < lifted);

    // A burst acknowledges earlier retries while the box is still at rest.
    // Shortening the list of pending pulls must not drop it back down.
    for (int i = 0; i < 8; ++i)
        stream_record(&queued, queued.sent + 1, pickup, &up);
    delayed = stream_predict(mat, v, 1, &queued, NULL);
    forecast_update(f, v, mat, 1, &delayed);
    lifted = f->grips[1].y;
    StreamState *state = &v->state;
    state->accepted = kick.action;
    state->sample += 3;
    delayed = stream_predict(mat, v, 1, &queued, NULL);
    assert(delayed.count == 9 && delayed.inputs[0].op == GRAB);
    forecast_update(f, v, mat, 1, &delayed);
    assert(f->grips[1].y == lifted);
    state->accepted = pickup.action;
    state->grips[1] = (GripPose){.id = 1, .x = pickup.x, .y = pickup.y};
    state->sample += 4;
    for (int i = 0; i < 2; ++i) {
        delayed = stream_predict(mat, v, 1, &queued, NULL);
        assert(delayed.count == 5 && delayed.inputs[0].op == DRAG);
        forecast_update(f, v, mat, 1, &delayed);
        assert(abs(f->grips[1].y - lifted) <= 1);
    }
    // Changing the target must discard the old reach.
    delayed = (StreamPreview){
        .count = 1, .unconfirmed = 1, .inputs = {{pickup.x, pickup.y - 10, DRAG, 1, 0, 0}}};
    forecast_update(f, v, mat, 1, &delayed);
    assert(f->pull.samples == 1 && f->grips[1].y > lifted);
    state->sample -= 7;
    state->accepted = 0;
    state->grips[1] = (GripPose){0};
}

// A sleeping box under the pointer. Withhold the pickup reply while the
// player pulls up, then compare each draw to the host playing without lag.
static void steering(void) {
    Session *s = calloc(1, sizeof *s);
    TestStream *link = calloc(1, sizeof *link);
    Forecast *f = calloc(1, sizeof *f);
    assert(s && link && f);
    World *w = &s->world;
    if (!demo_restore(w, ROOM_SEED, 0) || !rigid_open(w))
        abort();
    for (int x = MID - 60; x < MID + 60; ++x)
        sim_write(w, x, FLOOR_Y, ROCK);
    Input hover = {MID, FLOOR_Y - 8, IDLE, 1, 0, 0};
    if (!rigid_spawn(w, (Input){MID, FLOOR_Y - 9, SPAWN_BOX(16), 1, 1, 0}))
        abort();
    sim_place_player(w, 1, (Player){.flying = true}, (Origin){MID - 50, FLOOR_Y - 80});
    for (int i = 0; i <= DELAY; ++i)
        art_reset(&s->views[i].overlay.texel);
    session_start(s);
    for (int i = 0; i < 2 * HZ; ++i)
        if (!session_input(s, 1, hover) || !session_seal(s))
            abort();
    const StreamView *v = stream_check(link, s, 1);
    assert(!link->base.forecast && v->state.motion_count == 1);
    const PropMotion *box = v->state.motions;
    assert(!box->vx && !box->vy && !box->spin);
    Prediction pending = {.sent = v->state.sample};
    Input grab = {hover.x, hover.y, GRAB, 1, 1, WALK_RIGHT};
    for (int i = 0; i < STREAM_LEAD; ++i) {
        Origin target = {hover.x, hover.y - i * 6};
        stream_record(&pending, pending.sent + 1, grab, &target);
        StreamPreview preview = stream_predict(w->mat, v, 1, &pending, NULL);
        assert(preview.inputs[0].op == GRAB && preview.inputs[0].y == grab.y);
        Input held = {target.x, target.y, DRAG, 1, 0, WALK_RIGHT};
        if (i)
            assert(preview.inputs[i].op == DRAG && preview.inputs[i].y == target.y);
        forecast_update(f, v, w->mat, 1, &preview);
        if (!session_input(s, 1, i ? held : grab) || !session_seal(s))
            abort();
        GripPose actual = rigid_grip(w, 1);
        assert(f->grips[1].id && actual.id && !v->state.grips[1].id);
        assert(abs(f->grips[1].y - actual.y) <= 2);
        assert(abs(preview.player.x - w->players[1].x) <= SUBCELL);
        if (i == 1)
            assert(f->grips[1].y < hover.y);
    }
    assert(f->grips[1].y < hover.y - 20);

    queued_pull(f, &link->client, w->mat, grab);

    // A rejected pickup cannot be resurrected by an in-flight drag.
    forecast_update(f, v, w->mat, 1,
                    &(StreamPreview){.count = 1,
                                     .unconfirmed = 1,
                                     .inputs = {{MID, FLOOR_Y - 80, DRAG, 1, 0, 0}}});
    assert(!f->grips[1].id && !f->count);

    // Confirm the moving body. One new input must already steer it,
    // including the final release flick, even across a grid rebase.
    v = stream_check(link, s, 1);
    GripPose g = v->state.grips[1];
    assert(g.id && v->state.motion_count == 1);

    // A retried hotkey steers without repeating the tap. The host keeps
    // the grip until a real release, even across several retries.
    pending = (Prediction){.sent = v->state.sample};
    Input jump = {.radius = 1, .op = JUMP, .action = 2};
    for (int i = 0; i < 3; ++i)
        stream_record(&pending, pending.sent + 1, jump, NULL);
    StreamPreview keys = stream_predict(w->mat, v, 1, &pending, NULL);
    assert(keys.count == 3 && keys.inputs[0].op == JUMP && !keys.inputs[1].action);
    forecast_update(f, v, w->mat, 1, &keys);
    assert(f->grips[1].id);
    stream_record(&pending, pending.sent + 1, (Input){.radius = 1}, NULL);
    keys = stream_predict(w->mat, v, 1, &pending, NULL);
    forecast_update(f, v, w->mat, 1, &keys);
    assert(!f->grips[1].id);
    // Switching to a different tool also ends the drag.
    keys.inputs[3].op = ERASE;
    forecast_update(f, v, w->mat, 1, &keys);
    assert(!f->grips[1].id);

    link->client.state.origin.x = -8 * TILE;
    StreamPreview preview = {
        .count = 1, .unconfirmed = 1, .inputs = {{g.x - 8 * TILE - 30, g.y, DRAG, 1, 0, 0}}};
    forecast_update(f, v, w->mat, 1, &preview);
    assert(f->grips[1].x < g.x);
    preview.inputs[0].x += 60;
    forecast_update(f, v, w->mat, 1, &preview);
    assert(f->grips[1].x > g.x);
    preview.inputs[0].op = TOSS;
    preview.inputs[0].action = 2;
    forecast_update(f, v, w->mat, 1, &preview);
    assert(!f->grips[1].id && f->count);
    preview.inputs[0].x = INT32_MAX;
    forecast_update(f, v, w->mat, 1, &preview);
    assert(f->grips[1].x == g.x && !f->count);
    link->client.state.origin.x = 0;
    check_view(v, session_view(s, UINT64_MAX), 1);
    session_close(s);
    free(f);
    free(link);
    free(s);
}

static void scenario(Scenario scene) {
    Session *s = calloc(1, sizeof *s);
    Forecast *f = calloc(1, sizeof *f);
    TestStream *link = calloc(1, sizeof *link);
    if (!s || !f || !link || !scene_open(s, scene, demo_textures()))
        abort();
    link->base.forecast = true;
    bool lifted = false, hit = false, fell = false, bounced = false;
    unsigned held = 0, predicted = 0;
    Player projected = {0};
    // Simulate every third view delivered with six inputs still outstanding.
    for (unsigned t = 1; t <= DURATION; ++t) {
        Input in = scene == SELF ? scene_grab(t, s->controls[1].accepted) : (Input){.radius = 1};
        if (!session_input(s, 1, in) || !scene_step(s, scene, t))
            abort();
        World *w = &s->world;
        Player p = w->players[1];
        GripPose g = rigid_grip(w, scene == SELF ? 1 : 0);
        if (t == EVENT) {
            int bodies = rigid_stats(w).bodies;
            if (scene == CEILING)
                assert(p.flying && !p.vy && bodies >= 16);
            else if (scene != TROLLEY)
                assert(p.grounded && p.y / SUBCELL < 200 && g.id &&
                       bodies >= (scene == STORM ? 100 : 15));
        }
        lifted |= g.id && g.y < FLOOR_Y - 60;
        hit |= p.flying && p.vy > SUBCELL;
        if (scene == TROLLEY) {
            PieceInfo cart;
            assert(rigid_piece(w, 0, &cart));
            fell |= cart.vy > 15 && p.grounded;
            bounced |= fell && cart.vy < 0 && cart.omega > 5 && !p.grounded;
        }
        if (t % 3)
            continue;
        const Snapshot *truth = session_view(s, UINT64_MAX);
        if (f->lead == 3)
            compare(f, &link->client, truth, &held, &predicted);
        if (scene == TROLLEY && t == 57)
            assert(abs(projected.x - p.x) < 2 * SUBCELL && abs(projected.y - p.y) < 2 * SUBCELL);
        const StreamView *v = stream_update(link, truth, 1, s->controls[1].accepted);
        if (scene == TROLLEY && t > 20)
            deck(v, &p, w->mat);
        Prediction input = {.sent = t + 6};
        StreamPreview preview = stream_predict(w->mat, v, 1, &input, NULL);
        forecast_update(f, v, w->mat, 1, &preview);
        projected = preview.player;
        if (scene == TROLLEY && t == 54) {
            assert(f->lead == 3 && projected.x > p.x);
            StreamPreview again = stream_predict(w->mat, v, 1, &input, NULL);
            forecast_update(f, v, w->mat, 1, &again);
            assert(again.player.x == projected.x && again.player.y == projected.y);
        }
        // A forecast must leave even the next delta's baseline intact.
        check_view(v, truth, 1);
    }
    Player p = s->world.players[1];
    if (scene == CEILING)
        assert(hit && p.y / SUBCELL > 240);
    else if (scene == TROLLEY)
        assert(bounced && p.grounded && p.x / SUBCELL > 750 && !link->client.state.carried);
    else
        assert(lifted && p.y / SUBCELL > 220);
    assert(held && predicted < held);
    session_close(s);
    free(link);
    free(f);
    free(s);
}

// The client may never see the jump operation, even on a reliable stream.
// Exercise both cursor filtering and a coalesced jump tick on a moving deck.
static void dismount(bool skip) {
    Session *s = calloc(1, sizeof *s);
    TestStream *link = calloc(1, sizeof *link);
    if (!s || !link || !scene_open(s, TROLLEY, demo_textures()))
        abort();
    for (unsigned t = 1; t <= 56; ++t) {
        Input in = {.radius = 1};
        if (t == 55)
            in = (Input){.radius = 1, .op = JUMP, .action = 1, .controls = HIDE_CURSOR};
        if (!session_input(s, 1, in) || !scene_step(s, TROLLEY, t))
            abort();
        if (t == 54)
            assert(stream_check(link, s, 1)->state.support.moving);
        if (t == 55 && !skip)
            assert(!stream_check(link, s, 1)->state.carried);
    }
    const StreamView *v = stream_check(link, s, 1);
    Player p = v->state.players[1];
    assert(!p.grounded && p.vy < 0 && !v->state.carried);
    Prediction pending = {.sent = v->state.sample + 1};
    assert(stream_predict(s->world.mat, v, 1, &pending, NULL).player.y < p.y);
    session_close(s);
    free(link);
    free(s);
}

// A 4 × 4 mask straddles both tile boundaries. Its top-left corner
// belongs to a second, stationary piece. It must stay put during a forecast.
static void mask(void) {
    TestStream *link = calloc(1, sizeof *link);
    Snapshot *v = calloc(1, sizeof *v);
    Forecast *f = calloc(1, sizeof *f);
    assert(link && v && f);
    art_reset(&v->overlay.texel);
    v->frame.tick = 1;
    v->players[1] = (Player){.spawned = true, .x = 160 * SUBCELL, .y = 96 * SUBCELL};
    v->grips[1] = (GripPose){.id = 5, .x = 63, .y = 64};
    v->overlay.motion_count = 1;
    v->overlay.motions[0] =
        (PropMotion){.bounds = {61, 63, 4, 4}, .vx = 2 * SUBCELL, .rows = {14, 15, 15, 15}};
    for (int y = 63; y < 67; ++y)
        for (int x = 61; x < 65; ++x) {
            int t = sim_tile(x, y);
            work_add(&v->overlay.foreground[t * TILE + y % TILE], x % TILE);
            if (x != 64) // The right edge covers a pickable background prop.
                work_add(&v->overlay.pickable[t * TILE + y % TILE], x % TILE);
            v->cells[t][sim_index(x, y)] = WOOD;
            art_edit(&v->overlay.texel, t)[sim_index(x, y)] = 'W';
        }
    // Cross water, a pickable background prop and an airborne drop.
    int dest = sim_tile(69, 64);
    v->cells[dest][sim_index(69, 64)] = WATER;
    work_add(&v->overlay.background[dest * TILE], 6);
    work_add(&v->overlay.pickable[dest * TILE], 6);
    v->cells[dest][sim_index(70, 65)] = GRAIN;
    work_add(&v->overlay.airborne[dest * TILE + 1], 6);
    link->base.forecast = true;
    size_t n = stream_write(&link->base, v, 1, 0, 0, link->data, STREAM_BYTES);
    enum {
        COUNT = STREAM_HEADER + PLAYER_BYTES + INPUT_BYTES + 8,
        BODY = COUNT + 1,
        ROW = BODY + 11
    };
    assert(n > ROW + 4 && link->data[COUNT] == 1 && link->data[ROW] == 14);
    StreamView *view = &link->client;
    StreamLimits limits = {0};
    for (size_t i = COUNT; i < ROW + 4; ++i)
        assert(!stream_read(view, 1, limits, link->data, i));
    const size_t invalid[] = {COUNT,    BODY + 1, BODY + 4,  BODY + 5,
                              BODY + 7, BODY + 9, BODY + 10, ROW};
    for (unsigned i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        uint8_t *byte = link->data + invalid[i];
        uint8_t saved = *byte;
        *byte = 255;
        assert(!stream_read(view, 1, limits, link->data, n) && !view->state.frame.tick);
        *byte = saved;
    }
    if (!stream_read(view, 1, limits, link->data, n))
        abort();
    StreamPreview preview = {.count = STREAM_LEAD, .unconfirmed = 6};
    forecast_update(f, view, demo_materials(), 1, &preview);
    assert(f->lead == 3 && f->grips[1].x == 69);
    const StreamTile *a = forecast_tile(f, view, stream_index(0, 0));
    assert(a->cells[sim_index(61, 63)] == WOOD && a->cells[sim_index(62, 63)] == AIR);
    const StreamTile *b = forecast_tile(f, view, stream_index(1, 1));
    assert(b->cells[sim_index(69, 64)] == WOOD && stream_texel(b, sim_index(69, 64)) == 'W');
    assert(b->pickable[0] >> (69 % TILE) & 1);
    assert(b->cells[sim_index(70, 64)] == WOOD && !b->background[0] && !(b->pickable[0] >> 6 & 1));
    assert(b->cells[sim_index(70, 65)] == WOOD && !b->airborne[1]);
    check_view(view, v, 1);
    forecast_update(f, view, demo_materials(), 1, &preview);
    assert(f->lead == 3);
    preview.unconfirmed += 2; // Two samples between draws of the same view.
    forecast_update(f, view, demo_materials(), 1, &preview);
    assert(f->lead == 5);
    for (unsigned i = 6; i <= STREAM_LEAD + 2; ++i) {
        ++preview.unconfirmed;
        forecast_update(f, view, demo_materials(), 1, &preview);
        assert(f->lead == (i < FORECAST_PASSIVE ? i : FORECAST_PASSIVE));
    }
    StreamPreview interrupted = {.count = 1, .unconfirmed = preview.unconfirmed};
    forecast_update(f, view, demo_materials(), 1, &interrupted);
    assert(f->lead == 1);
    forecast_update(f, view, demo_materials(), 1, &(StreamPreview){0});
    assert(!f->lead && !f->count && f->grips[1].x == 63);
    check_view(view, v, 1);

    // The shape budget runs out after lifting the prop. The fallback
    // must put every tile and the grip back together for the same draw.
    for (int y = 0; y < 60; ++y)
        for (int x = y % 2; x < 60; x += 2)
            v->cells[0][sim_index(x, y)] = ROCK;
    ++v->frame.tick;
    stream_update(link, v, 1, 0);
    forecast_update(f, view, demo_materials(), 1, &preview);
    assert(!f->lead && !f->count && f->grips[1].x == 63);
    for (int i = 0; i < STREAM_TILES; ++i)
        assert(forecast_tile(f, view, i) == &view->tiles[i]);
    check_view(view, v, 1);

    // Fill the sample budget. The last piece in raster order is held and
    // therefore has first priority. Losing other hints cannot lose pixels.
    ++v->frame.tick;
    v->overlay.motion_count = STREAM_MOTIONS + 1;
    v->overlay.motions[STREAM_MOTIONS] = v->overlay.motions[0];
    for (unsigned i = 0; i < STREAM_MOTIONS; ++i) {
        int x = 128 + i;
        v->overlay.motions[i] = (PropMotion){.bounds = {x, 64, 1, 1}, .vy = SUBCELL, .rows = {1}};
        work_add(&v->overlay.foreground[sim_tile(x, 64) * TILE], x % TILE);
        v->cells[sim_tile(x, 64)][sim_index(x, 64)] = WOOD;
    }
    stream_update(link, v, 1, 0);
    assert(view->state.motion_count == STREAM_MOTIONS && view->state.motions[0].bounds.x == 61);
    free(f);
    free(v);
    free(link);
}

// Each piece straddles a different pair of tiles. The last pair fits
// exactly. One more piece must discard the whole projection, even its grips.
static void tile_budget(void) {
    StreamView *v = calloc(1, sizeof *v);
    Forecast *f = calloc(1, sizeof *f);
    assert(v && f);
    StreamState *s = &v->state;
    s->live = (TileRect){0, 0, 10, 6};
    s->grips[1] = (GripPose){.id = 1, .x = TILE - 1, .y = 10};
    StreamPreview preview = {.count = 6, .unconfirmed = 6};
    for (int i = 0; i <= FORECAST_TILES / 2; ++i) {
        int col = (i % 5) * 2, row = i / 5;
        PropRect box = {(col + 1) * TILE - 1, row * TILE + 10, 2, 1};
        s->motions[i] = (PropMotion){.bounds = box, .vx = SUBCELL, .rows = {3}};
        for (int x = box.x; x < box.x + box.width; ++x) {
            StreamTile *tile = &v->tiles[stream_index(x / TILE, row)];
            work_add(&tile->foreground[10], x % TILE);
            tile->cells[sim_index(x, box.y)] = WOOD;
        }
        ++s->motion_count;
        if (s->motion_count * 2 == FORECAST_TILES) {
            forecast_update(f, v, demo_materials(), 1, &preview);
            assert(f->count == FORECAST_TILES && f->lead == 3 && f->grips[1].x == TILE + 2);
            ++s->frame.tick;
        }
    }
    forecast_update(f, v, demo_materials(), 1, &preview);
    assert(!f->lead && !f->count && f->grips[1].x == TILE - 1);
    for (int i = 0; i < STREAM_TILES; ++i)
        assert(forecast_tile(f, v, i) == &v->tiles[i]);
    free(f);
    free(v);
}

int main(void) {
    steering();
    tile_budget();
    dismount(true);
    dismount(false);
    mask();
    for (Scenario scene = SELF; scene < SCENARIOS; ++scene)
        scenario(scene);
    return 0;
}
