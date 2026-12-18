#include "player.h"
#include "rigid.h"

enum { WALK = PLAYER_SPEED, GRAVITY = 4, SPEED_LIMIT = 64, FLOAT_DEPTH = 6 * SUBCELL };
typedef enum { CLEAR, STEP, WALL } Obstacle;

// Check each newly entered row or column, even at terminal speed. Only the
// leading edge blocks motion so players can walk out of newly painted rock.
static Obstacle obstacle(PlayerField w, const Player *p, bool vertical, int sign) {
    int along = vertical ? p->y : p->x;
    int extent = vertical ? PLAYER_H : PLAYER_W;
    int limit = vertical ? ROOM_H : ROOM_W;
    if (along % SUBCELL)
        return CLEAR;
    int edge = along / SUBCELL + (sign > 0 ? extent : -1);
    if (edge < 0 || edge >= limit)
        return WALL;
    int across = vertical ? p->x : p->y;
    int last = (across + SUBCELL - 1) / SUBCELL + (vertical ? PLAYER_W : PLAYER_H) - 1;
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

static int vertical_speed(PlayerField w, const Player *p, Input in) {
    if (p->flying)
        return in.controls & MOVE_UP ? -WALK : in.controls & MOVE_DOWN ? WALK : 0;
    // The tank surface can move a row between ticks. Allow a jump within
    // one buoyancy step of the waterline, even while following a draining pool.
    int depth = submerged(w, p);
    bool surface = depth >= FLOAT_DEPTH - WALK && depth <= FLOAT_DEPTH + WALK;
    if (in.tool == JUMP && (obstacle(w, p, true, 1) || surface))
        return -SPEED_LIMIT;
    int falling = p->vy + GRAVITY;
    if (falling > SPEED_LIMIT)
        falling = SPEED_LIMIT;
    // Keep the impulse of a jump out of the water. Holding down lets gravity
    // pull the player through water all the way to the floor.
    if (depth && !(in.controls & MOVE_DOWN) && p->vy >= -WALK) {
        int correction = FLOAT_DEPTH - depth;
        if (correction > 0 && correction > falling)
            return falling;
        return correction < -WALK ? -WALK : correction > WALK ? WALK : correction;
    }
    return falling;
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
    uint8_t c = sim_at(w, x, y);
    // Walk up a prop's stair-stepped outline like sand. Painted walls still block walking.
    return c == ROCK && w->rigid && rigid_foreground_at(w, x, y) ? GRAIN : c;
}

static void support(Player *p, PlayerField w) {
    p->grounded = obstacle(w, p, true, 1);
    if (p->grounded)
        p->vy = 0;
    p->swimming = !p->flying && !p->grounded && submerged(w, p) >= FLOAT_DEPTH / 2;
}

void player_refresh_support(Player *p, const World *w) {
    support(p, (PlayerField){w, terrain});
}

static bool move(Player *p, PlayerField w, Input in) {
    p->facing_left = player_faces_left(p, in.controls);
    if (in.tool == TOGGLE_FLIGHT) {
        p->flying = !p->flying;
        p->vy = 0;
    }
    int walk = in.controls & WALK_LEFT ? -WALK : in.controls & WALK_RIGHT ? WALK : 0;
    travel(p, w, false, walk);
    // A level jump lands on the first tick at terminal speed. Only a longer
    // fall starts and ends the landing tick at that speed.
    int previous_vy = p->vy;
    p->vy = vertical_speed(w, p, in);
    bool fast = previous_vy == SPEED_LIMIT && p->vy == SPEED_LIMIT;
    travel(p, w, true, p->vy);
    support(p, w);
    return fast;
}

void player_predict(Player *p, PlayerField w, Input in) {
    move(p, w, in);
}

bool player_step(Player *p, const World *w, Input in) {
    PlayerField field = {w, terrain};
    bool fast = move(p, field, in);
    bool hard_landing = fast && p->grounded && submerged(field, p) < FLOAT_DEPTH / 2;
    if (hard_landing)
        player_damage(p);
    p->burning = hot(w, p);
    if (p->burning)
        player_damage(p);
    return hard_landing;
}

_Static_assert(ROOM_W *SUBCELL <= UINT16_MAX && ROOM_H * SUBCELL <= UINT16_MAX,
               "player coordinates must fit in checkpoint records");

bool player_encode(uint8_t *dst, size_t size, const Player *p) {
    if (size != PLAYER_BYTES)
        return false;
    frame_put(dst, p->x, 2);
    frame_put(dst + 2, p->y, 2);
    dst[4] = p->vy + SPEED_LIMIT;
    frame_put(dst + 5, p->damage, 2);
    dst[7] = p->spawned | (p->grounded << 1) | (p->burning << 2) | (p->flying << 3) |
             (p->swimming << 4) | (p->facing_left << 5);
    return true;
}

bool player_decode(Player *p, const uint8_t *src, size_t size) {
    if (size != PLAYER_BYTES)
        return false;
    Player next = {.x = frame_get(src, 2),
                   .y = frame_get(src + 2, 2),
                   .vy = src[4] - SPEED_LIMIT,
                   .damage = frame_get(src + 5, 2),
                   .spawned = src[7] & 1,
                   .grounded = src[7] & 2,
                   .burning = src[7] & 4,
                   .flying = src[7] & 8,
                   .swimming = src[7] & 16,
                   .facing_left = src[7] & 32};
    if (next.x > (ROOM_W - PLAYER_W) * SUBCELL || next.y > (ROOM_H - PLAYER_H) * SUBCELL ||
        next.vy > SPEED_LIMIT || src[7] > 63 || (next.grounded && next.vy) ||
        (next.swimming && (next.grounded || next.flying)) ||
        (!next.spawned && (next.x || next.y || next.vy || next.damage || src[7])))
        return false;
    *p = next;
    return true;
}
