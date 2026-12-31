#include "player.h"
#include "rigid.h"

#include <stdlib.h>

enum { WALK = PLAYER_SPEED, IGNITION_ODDS = 50 };
typedef enum { CLEAR, STEP, WALL } Obstacle;

// Check each newly entered row or column, even at terminal speed. Only the
// leading edge blocks motion so players can walk out of newly painted rock.
static Obstacle obstacle(PlayerField w, const Player *p, bool vertical, int sign) {
    int along = vertical ? p->y : p->x;
    int extent = vertical ? PLAYER_H : PLAYER_W;
    int limit = vertical ? ROOM_H : ROOM_W;
    int across = vertical ? p->x : p->y;
    int width = vertical ? PLAYER_W : PLAYER_H;
    if (along % SUBCELL)
        return CLEAR;
    int edge = along / SUBCELL + (sign > 0 ? extent : -1);
    if (edge < 0 || edge >= limit)
        return WALL;
    int last = (across + SUBCELL - 1) / SUBCELL + width - 1;
    Obstacle result = CLEAR;
    for (int i = across / SUBCELL; i <= last; ++i) {
        int x = vertical ? i : edge, y = vertical ? edge : i;
        uint8_t c = w.at(w.context, x, y);
        if (material_powder(w.mat, c))
            result = STEP;
        else if (material_solid(w.mat, c))
            return WALL;
    }
    return result;
}

// Check both head clearance and the raised leading edge before climbing one cell.
static bool step_up(Player *p, PlayerField w, int sign) {
    if (!obstacle(w, p, true, 1) || obstacle(w, p, true, -1))
        return false;
    Player raised = *p;
    raised.y -= SUBCELL;
    if (obstacle(w, &raised, false, sign))
        return false;
    p->y = raised.y;
    return true;
}

static void travel(Player *p, PlayerField w, bool vertical, int distance) {
    int sign = distance > 0 ? 1 : -1;
    int *pos = vertical ? &p->y : &p->x;
    bool walking = !vertical && !p->flying;
    while (distance) {
        Obstacle hit = obstacle(w, p, vertical, sign);
        if (hit && !(walking && hit == STEP && step_up(p, w, sign))) {
            if (vertical)
                p->vy = 0;
            else
                p->vx = 0;
            break;
        }
        // The trailing foot loses support only on a whole-cell boundary.
        bool leaving_step =
            walking && (*pos + sign) % SUBCELL == 0 && obstacle(w, p, true, 1) == STEP;
        *pos += sign;
        distance -= sign;
        if (leaving_step && !obstacle(w, p, true, 1)) {
            Player lower = *p;
            lower.y += SUBCELL;
            if (obstacle(w, &lower, true, 1))
                p->y = lower.y;
        }
    }
}

// Count the submerged height in subcells. Sample column centers, requiring
// half a row of water so stray drops cannot lift the player. Clip the top
// and bottom rows so a fractional approach settles exactly at the surface.
static int submerged(PlayerField w, const Player *p) {
    int left = (p->x + SUBCELL / 2) / SUBCELL;
    int bottom = p->y + PLAYER_H * SUBCELL;
    int depth = 0;
    for (int top = p->y; top < bottom;) {
        int row = top / SUBCELL;
        int next = (row + 1) * SUBCELL;
        if (next > bottom)
            next = bottom;
        int water = 0;
        for (int x = left; x < left + PLAYER_W; ++x)
            water += material_buoyant(w.mat, w.at(w.context, x, row));
        if (2 * water >= PLAYER_W)
            depth += next - top;
        top = next;
    }
    return depth;
}

static inline bool covers(const Player *p, int x, int y, bool include_edge) {
    if (!p->spawned)
        return false;
    // Measure separation between the cell and the box inside the rounded rim.
    int dx = abs(x * SUBCELL + SUBCELL / 2 - p->x - PLAYER_W * SUBCELL / 2);
    int dy = abs(y * SUBCELL + SUBCELL / 2 - p->y - PLAYER_H * SUBCELL / 2);
    dx -= (PLAYER_W + 1) * SUBCELL / 2 - PLAYER_RADIUS;
    dy -= (PLAYER_H + 1) * SUBCELL / 2 - PLAYER_RADIUS;
    if (dx > PLAYER_RADIUS || dy > PLAYER_RADIUS)
        return false;
    int distance = (dx > 0 ? dx * dx : 0) + (dy > 0 ? dy * dy : 0);
    int radius = PLAYER_RADIUS * PLAYER_RADIUS;
    return include_edge ? distance <= radius : distance < radius;
}

bool player_covers(const Player *p, int x, int y) {
    return covers(p, x, y, false);
}

const Player *player_at(const Player players[PLAYERS], int x, int y) {
    for (int i = 0; i < PLAYERS; ++i)
        if (covers(&players[i], x, y, false))
            return &players[i];
    return NULL;
}

bool player_faces_left(const Player *p, uint8_t controls) {
    if (controls & (WALK_LEFT | WALK_RIGHT))
        return (controls & WALK_LEFT) != 0;
    return p->facing_left;
}

static uint8_t terrain(const void *context, int x, int y) {
    const World *w = context;
    return sim_at(w, x, y);
}

// Sample the rounded body including its rim. Oil wins over simultaneous
// water contact, independent of traversal order. Only active ticks age it.
static void coating(PlayerField w, Player *p) {
    if (!w.mat->slippery)
        return;
    uint64_t liquids = 0;
    int right = p->x / SUBCELL + PLAYER_W, bottom = p->y / SUBCELL + PLAYER_H;
    for (int y = p->y / SUBCELL - 1; y <= bottom; ++y)
        for (int x = p->x / SUBCELL - 1; x <= right; ++x) {
            if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H || !covers(p, x, y, true))
                continue;
            uint8_t c = w.at(w.context, x, y);
            if (material_liquid(w.mat, c))
                liquids |= w.mat->tags[c];
        }
    if (liquids & w.mat->slippery)
        p->oil_ticks = PLAYER_OIL_TICKS;
    else if (liquids & w.mat->wash)
        p->oil_ticks = 0;
}

// On a new or predicted contact there may be no solver manifold yet.
// Check the flat part of the feet, excluding the rounded corners.
static bool slippery_floor(PlayerField w, const Player *p) {
    int y = (p->y + SUBCELL / 2) / SUBCELL + PLAYER_H;
    if (!w.mat->slippery || y >= ROOM_H || (!p->grounded && p->y % SUBCELL))
        return false;
    int left = (p->x + PLAYER_RADIUS) / SUBCELL;
    int right = (p->x + PLAYER_W * SUBCELL - PLAYER_RADIUS) / SUBCELL;
    for (int x = left; x <= right; ++x) {
        uint8_t c = w.at(w.context, x, y);
        if (material_blocks(w.mat, c) && material_slippery(w.mat, c))
            return true;
    }
    return false;
}

// Bound the motor, including braking. A shove faster than walking speed
// must have time to carry even an idle or hovering character away.
static int steer(int speed, int target, int acceleration) {
    if ((speed < -WALK || speed > WALK) && acceleration > 4)
        acceleration = 4;
    if (target > speed + acceleration)
        return speed + acceleration;
    if (target < speed - acceleration)
        return speed - acceleration;
    return target;
}

// Crossing a seam between terrain colliders can lift the rounded feet by
// half a cell for a few ticks. Require actual support beneath that gap.
static bool jump_support(PlayerField w, const Player *p) {
    if (p->grounded || obstacle(w, p, true, 1))
        return true;
    int gap = SUBCELL - p->y % SUBCELL;
    if (gap > SUBCELL / 2 || abs(p->vy) > 2 * PLAYER_GRAVITY)
        return false;
    Player feet = *p;
    feet.y += gap;
    return obstacle(w, &feet, true, 1);
}

static PlayerMotion control(Player *p, PlayerField w, int slot, Input in, int support_vx,
                            uint64_t tick) {
    coating(w, p);
    bool coated = p->oil_ticks || (w.mat->players[slot] & w.mat->slippery);
    bool slippery = p->slippery_support || slippery_floor(w, p) ||
                    (coated && (p->grounded || obstacle(w, p, true, 1)));
    if (p->oil_ticks)
        --p->oil_ticks;
    p->facing_left = player_faces_left(p, in.controls);
    if (in.op == TOGGLE_FLIGHT)
        p->flying = !p->flying;
    int walk = in.controls & WALK_LEFT ? -WALK : in.controls & WALK_RIGHT ? WALK : 0;
    if (p->flying) {
        int vertical = in.controls & MOVE_UP ? -WALK : in.controls & MOVE_DOWN ? WALK : 0;
        return (PlayerMotion){.vx = steer(p->vx, walk, PLAYER_ACCELERATION),
                              .vy = steer(p->vy, vertical, PLAYER_ACCELERATION)};
    }
    // Walking into a load needs the full motor force. Low grip limits
    // braking and reversals. Coast by one subcell per two simulation ticks.
    int relative = p->vx - support_vx;
    int acceleration = PLAYER_ACCELERATION;
    if (slippery && !walk)
        acceleration = tick % 2;
    else if (slippery && (relative * walk < 0 || abs(relative) > WALK))
        acceleration = 1;
    PlayerMotion m = {.vx = support_vx + steer(relative, walk, acceleration), .slippery = slippery};
    int depth = submerged(w, p);
    bool surface = depth >= PLAYER_FLOAT - WALK && depth <= PLAYER_FLOAT + WALK;
    if (in.op == JUMP && (surface || jump_support(w, p))) {
        m.jump = true;
        m.vy = -PLAYER_JUMP;
        return m;
    }
    m.vy = p->vy + PLAYER_GRAVITY;
    if (m.vy > PLAYER_FALL_SPEED)
        m.vy = p->vy > PLAYER_FALL_SPEED ? p->vy : PLAYER_FALL_SPEED;
    // Keep the impulse of a jump out of the water. Dive to disable lift.
    if (depth && !(in.controls & MOVE_DOWN) && p->vy >= -WALK) {
        int correction = PLAYER_FLOAT - depth;
        if (correction < m.vy || (p->vy < 0 && correction <= 0)) {
            int target = correction < -WALK ? -WALK : correction > WALK ? WALK : correction;
            int delta = target - p->vy;
            m.vy = p->vy + (delta < -16 ? -16 : delta > 16 ? 16 : delta);
        }
    }
    return m;
}

PlayerMotion player_control(World *w, int slot, Input in, int support_vx) {
    return control(&w->players[slot], (PlayerField){w->mat, w, terrain}, slot, in, support_vx,
                   w->tick);
}

bool player_finish(Player *p, const World *w, int incoming_vy) {
    PlayerField field = {w->mat, w, terrain};
    coating(field, p);
    int depth = submerged(field, p);
    // CCD can reach the bottom on the previous tick. Count immersion
    // there too, before the buoyancy force starts lifting the body away.
    bool hard = p->grounded && incoming_vy >= PLAYER_HARD_LANDING && !p->swimming &&
                depth < PLAYER_FLOAT / 2;
    p->swimming = !p->flying && !p->grounded && depth >= PLAYER_FLOAT / 2;
    return hard;
}

int player_heat(World *w, int slot) {
    Player *p = &w->players[slot];
    // One roll per player, even when surrounded by a whole pool of oil.
    uint64_t roll = seed_event(w->seeds.player, w->tick, slot);
    int fuel[(PLAYER_W + 2) * (PLAYER_H + 2)], count = 0;
    int right = p->x / SUBCELL + PLAYER_W, bottom = p->y / SUBCELL + PLAYER_H;
    for (int y = p->y / SUBCELL - 1; y <= bottom; ++y)
        for (int x = p->x / SUBCELL - 1; x <= right; ++x) {
            if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H || sim_blocked(w, x, y) ||
                !covers(p, x, y, true))
                continue;
            uint8_t c = sim_at(w, x, y);
            if (c == BARRIER && w->rigid)
                c = rigid_foreground_at(w, x, y);
            // A single wet contact wins over every heat source and fuel.
            ContactEffect effect =
                sim_contact(w, c, w->mat->players[slot], true, sim_cell_key(w, x, y));
            if (effect == CONTACT_QUENCH) {
                p->burning = false;
                return -1;
            }
            if (effect == CONTACT_BURN)
                p->burning = true;
            if (w->mat->cells[c].burn)
                fuel[count++] = y * ROOM_W + x;
        }
    if (!p->burning)
        return -1;
    return count && roll % IGNITION_ODDS == 0 ? fuel[(roll / IGNITION_ODDS) % count] : -1;
}

// Match the solver's four semi-implicit substeps in free space.
static int displacement(int speed, int target) {
    int distance = 3 * speed + 5 * target;
    return (distance + (distance < 0 ? -4 : 4)) / 8;
}

void player_predict(Player *p, PlayerField w, int slot, Input in, uint64_t tick) {
    PlayerMotion m = control(p, w, slot, in, 0, tick);
    int dx = displacement(p->vx, m.vx);
    int dy = m.jump ? m.vy : displacement(p->vy, m.vy);
    p->vx = m.vx;
    p->vy = m.vy;
    travel(p, w, false, dx);
    travel(p, w, true, dy);
    p->grounded = obstacle(w, p, true, 1);
    if (p->slippery_support) {
        int x = p->x / SUBCELL + PLAYER_W / 2, y = p->y / SUBCELL + PLAYER_H;
        p->slippery_support = p->grounded && y < ROOM_H && w.at(w.context, x, y) == PROP_STEP;
    }
    coating(w, p);
    if (p->grounded && p->vy > 0)
        p->vy = 0;
    p->swimming = !p->flying && !p->grounded && submerged(w, p) >= PLAYER_FLOAT / 2;
}

void player_offset(Player *p, PlayerField w, int dx, int dy) {
    Player probe = *p;
    probe.flying = true; // A visual correction should never climb a step.
    travel(&probe, w, false, dx);
    travel(&probe, w, true, dy);
    p->x = probe.x;
    p->y = probe.y;
}

_Static_assert(ROOM_W *SUBCELL <= UINT16_MAX && ROOM_H * SUBCELL <= UINT16_MAX,
               "player coordinates must fit in checkpoint records");

bool player_encode(uint8_t *dst, size_t size, const Player *p) {
    if (size != PLAYER_BYTES)
        return false;
    frame_put(dst, p->x, 2);
    frame_put(dst + 2, p->y, 2);
    frame_put(dst + 4, p->vx + PLAYER_MAX_SPEED, 2);
    frame_put(dst + 6, p->vy + PLAYER_MAX_SPEED, 2);
    dst[8] = p->spawned | (p->grounded << 1) | (p->burning << 2) | (p->flying << 3) |
             (p->swimming << 4) | (p->facing_left << 5) | (p->slippery_support << 6);
    dst[9] = p->oil_ticks;
    return true;
}

bool player_decode(Player *p, const uint8_t *src, size_t size) {
    if (size != PLAYER_BYTES)
        return false;
    Player next = {.x = frame_get(src, 2),
                   .y = frame_get(src + 2, 2),
                   .vx = (int)frame_get(src + 4, 2) - PLAYER_MAX_SPEED,
                   .vy = (int)frame_get(src + 6, 2) - PLAYER_MAX_SPEED,
                   .spawned = src[8] & 1,
                   .grounded = src[8] & 2,
                   .burning = src[8] & 4,
                   .flying = src[8] & 8,
                   .swimming = src[8] & 16,
                   .facing_left = src[8] & 32,
                   .slippery_support = src[8] & 64,
                   .oil_ticks = src[9]};
    if (next.x > (ROOM_W - PLAYER_W) * SUBCELL || next.y > (ROOM_H - PLAYER_H) * SUBCELL ||
        next.vx > PLAYER_MAX_SPEED || next.vy > PLAYER_MAX_SPEED || src[8] > 127 ||
        next.oil_ticks > PLAYER_OIL_TICKS || (next.slippery_support && !next.grounded) ||
        (next.swimming && (next.grounded || next.flying)) ||
        (!next.spawned && (next.x || next.y || next.vx || next.vy || src[8] || next.oil_ticks)))
        return false;
    *p = next;
    return true;
}

uint64_t player_hash(uint64_t hash, const Player *p) {
    uint8_t bytes[PLAYER_BYTES];
    player_encode(bytes, sizeof bytes, p);
    return sim_mix(sim_mix(hash, frame_get(bytes, 8)), frame_get(bytes + 8, 2));
}
