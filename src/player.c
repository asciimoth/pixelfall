#include "player.h"
#include "rigid.h"

#include <stdlib.h>

enum { WALK = PLAYER_SPEED };
typedef enum { CLEAR, STEP, WALL } Obstacle;

// Check each newly entered row or column, even at terminal speed. Only the
// leading edge blocks motion so players can walk out of newly painted rock.
static Obstacle obstacle(PlayerField w, const Player *p, bool vertical, int sign) {
    int along = vertical ? p->y : p->x;
    int extent = vertical ? PLAYER_H : PLAYER_W;
    int limit = vertical ? ROOM_H : ROOM_W;
    int across = vertical ? p->x : p->y;
    int width = vertical ? PLAYER_W : PLAYER_H;
    // A remote body can stop the preview between grid lines. If the solver
    // left a small overlap, block only deeper motion along the contact normal.
    if (w.players) {
        for (int i = 0; i < PLAYERS; ++i) {
            const Player *q = &w.players[i];
            if (i == w.slot || !q->spawned)
                continue;
            int ahead = sign * ((vertical ? q->y : q->x) - along);
            int depth = extent * SUBCELL - ahead;
            int overlap = width * SUBCELL - abs((vertical ? q->x : q->y) - across);
            if (ahead > 0 && depth >= 0 && depth < overlap)
                return WALL;
        }
    }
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
        if (c == GRAIN)
            result = STEP;
        else if (c == ROCK || c == WOOD)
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

static bool hot(const World *w, const Player *p) {
    for (int y = p->y / SUBCELL; y < PLAYER_H + (p->y + SUBCELL - 1) / SUBCELL; ++y)
        for (int x = p->x / SUBCELL; x < PLAYER_W + (p->x + SUBCELL - 1) / SUBCELL; ++x) {
            uint8_t c = sim_at(w, x, y);
            if (c == EMBER || c >= FIRE || (w->rigid && rigid_foreground_at(w, x, y) >= FIRE))
                return true;
        }
    return false;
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
            water += sim_is_water(w.at(w.context, x, row));
        if (2 * water >= PLAYER_W)
            depth += next - top;
        top = next;
    }
    return depth;
}

const Player *player_at(const Player players[PLAYERS], int x, int y) {
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &players[i];
        if (!p->spawned)
            continue;
        // Measure separation between the cell and the box inside the rounded rim.
        int dx = abs(x * SUBCELL + SUBCELL / 2 - p->x - PLAYER_W * SUBCELL / 2);
        int dy = abs(y * SUBCELL + SUBCELL / 2 - p->y - PLAYER_H * SUBCELL / 2);
        dx -= (PLAYER_W + 1) * SUBCELL / 2 - PLAYER_RADIUS;
        dy -= (PLAYER_H + 1) * SUBCELL / 2 - PLAYER_RADIUS;
        if (dx >= PLAYER_RADIUS || dy >= PLAYER_RADIUS)
            continue;
        if (dx <= 0 || dy <= 0 || dx * dx + dy * dy < PLAYER_RADIUS * PLAYER_RADIUS)
            return p;
    }
    return NULL;
}

bool player_faces_left(const Player *p, uint8_t controls) {
    if (controls & (WALK_LEFT | WALK_RIGHT))
        return (controls & WALK_LEFT) != 0;
    return p->facing_left;
}

void player_damage(Player *p) {
    if (p->damage < UINT16_MAX)
        ++p->damage;
}

static uint8_t terrain(const void *context, int x, int y) {
    const World *w = context;
    return sim_at(w, x, y);
}

// Bound the motor, including braking. A shove faster than walking speed
// must have time to carry even an idle or hovering character away.
static int steer(int speed, int target) {
    int acceleration = speed < -WALK || speed > WALK ? 4 : 12;
    if (target > speed + acceleration)
        return speed + acceleration;
    if (target < speed - acceleration)
        return speed - acceleration;
    return target;
}

static PlayerMotion control(Player *p, PlayerField w, Input in) {
    p->facing_left = player_faces_left(p, in.controls);
    if (in.tool == TOGGLE_FLIGHT)
        p->flying = !p->flying;
    int walk = in.controls & WALK_LEFT ? -WALK : in.controls & WALK_RIGHT ? WALK : 0;
    PlayerMotion m = {.vx = steer(p->vx, walk)};
    if (p->flying) {
        int vertical = in.controls & MOVE_UP ? -WALK : in.controls & MOVE_DOWN ? WALK : 0;
        m.vy = steer(p->vy, vertical);
        return m;
    }
    int depth = submerged(w, p);
    bool surface = depth >= PLAYER_FLOAT - WALK && depth <= PLAYER_FLOAT + WALK;
    if (in.tool == JUMP && (p->grounded || obstacle(w, p, true, 1) || surface)) {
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
    // Help the rounded feet over stair-stepped sand, including wet slopes.
    // Loose sand overhead has no solver contact. Suppress the extra lift
    // there so walking cannot keep pushing a buried player up through it.
    if (walk && p->grounded && m.vy > -SUBCELL && p->vy <= SUBCELL) {
        int x = walk < 0 ? p->x / SUBCELL : (p->x + PLAYER_W * SUBCELL - 1) / SUBCELL;
        int y = (p->y + PLAYER_H * SUBCELL - 1) / SUBCELL;
        int above = p->y / SUBCELL - 1;
        if (above >= 0 && w.at(w.context, x, y) == GRAIN && w.at(w.context, x, y - 2) != GRAIN &&
            w.at(w.context, p->x / SUBCELL + PLAYER_W / 2, above) != GRAIN)
            m.vy = -SUBCELL;
    }
    return m;
}

PlayerMotion player_control(Player *p, const World *w, Input in) {
    return control(p, (PlayerField){.context = w, .at = terrain}, in);
}

bool player_finish(Player *p, const World *w, int incoming_vy) {
    int depth = submerged((PlayerField){.context = w, .at = terrain}, p);
    // CCD can reach the bottom on the previous tick. Count immersion
    // there too, before the buoyancy force starts lifting the body away.
    bool hard = p->grounded && incoming_vy >= PLAYER_HARD_LANDING && !p->swimming &&
                depth < PLAYER_FLOAT / 2;
    p->swimming = !p->flying && !p->grounded && depth >= PLAYER_FLOAT / 2;
    if (hard)
        player_damage(p);
    p->burning = hot(w, p);
    if (p->burning)
        player_damage(p);
    return hard;
}

// Match the solver's four semi-implicit substeps in free space.
static int displacement(int speed, int target) {
    int distance = 3 * speed + 5 * target;
    return (distance + (distance < 0 ? -4 : 4)) / 8;
}

void player_predict(Player *p, PlayerField w, Input in) {
    PlayerMotion m = control(p, w, in);
    int dx = displacement(p->vx, m.vx);
    int dy = m.jump ? m.vy : displacement(p->vy, m.vy);
    p->vx = m.vx;
    p->vy = m.vy;
    travel(p, w, false, dx);
    travel(p, w, true, dy);
    p->grounded = obstacle(w, p, true, 1);
    if (p->grounded && p->vy > 0)
        p->vy = 0;
    p->swimming = !p->flying && !p->grounded && submerged(w, p) >= PLAYER_FLOAT / 2;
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
    frame_put(dst + 8, p->damage, 2);
    dst[10] = p->spawned | (p->grounded << 1) | (p->burning << 2) | (p->flying << 3) |
              (p->swimming << 4) | (p->facing_left << 5);
    return true;
}

bool player_decode(Player *p, const uint8_t *src, size_t size) {
    if (size != PLAYER_BYTES)
        return false;
    Player next = {.x = frame_get(src, 2),
                   .y = frame_get(src + 2, 2),
                   .vx = (int)frame_get(src + 4, 2) - PLAYER_MAX_SPEED,
                   .vy = (int)frame_get(src + 6, 2) - PLAYER_MAX_SPEED,
                   .damage = frame_get(src + 8, 2),
                   .spawned = src[10] & 1,
                   .grounded = src[10] & 2,
                   .burning = src[10] & 4,
                   .flying = src[10] & 8,
                   .swimming = src[10] & 16,
                   .facing_left = src[10] & 32};
    if (next.x > (ROOM_W - PLAYER_W) * SUBCELL || next.y > (ROOM_H - PLAYER_H) * SUBCELL ||
        next.vx > PLAYER_MAX_SPEED || next.vy > PLAYER_MAX_SPEED || src[10] > 63 ||
        (next.swimming && (next.grounded || next.flying)) ||
        (!next.spawned && (next.x || next.y || next.vx || next.vy || next.damage || src[10])))
        return false;
    *p = next;
    return true;
}

uint64_t player_hash(uint64_t hash, const Player *p) {
    uint8_t bytes[PLAYER_BYTES];
    player_encode(bytes, sizeof bytes, p);
    return sim_mix(sim_mix(hash, frame_get(bytes, 8)), frame_get(bytes + 8, PLAYER_BYTES - 8));
}
