#include "motion.h"
#include "player.h"

#include <assert.h>
#include <math.h>

enum { CENTER_X = (VIEW_W - PLAYER_W) / 2, CENTER_Y = (VIEW_H - PLAYER_H) / 2 };

static void travel(void) {
    Motion regular = {0}, sparse = {0};
    Origin origin = {-TILE, 0};
    Frame frame = {.slots = {{.controls = WALK_RIGHT}}};
    Player players[PLAYERS] = {{.spawned = true, .flying = true}};
    int last = CENTER_X;
    for (int t = 0; t < 240; ++t) {
        if (t == 80) {
            origin.x += TILE;
            origin.y -= TILE;
        }
        players[0].x = (400 - origin.x) * SUBCELL + t * PLAYER_SPEED;
        players[0].y = (500 - origin.y) * SUBCELL - t * PLAYER_SPEED;
        Camera camera = motion_update(&regular, origin, 0, t, &frame, players, NULL);
        AvatarPose pose = regular.poses[0];
        assert(pose.x >= last);
        last = pose.x;
        if (t >= 30) {
            assert(pose.x == CENTER_X + 6 && pose.y == CENTER_Y - 6);
            assert(fabs(camera.left + origin.x + pose.x - (400 + 1.5 * t)) <= 1);
        }
        if (t % 3 != 1) {
            Camera other = motion_update(&sparse, origin, 0, t, &frame, players, NULL);
            assert(other.left == camera.left && other.top == camera.top);
            double x = sparse.x.eased;
            motion_update(&sparse, origin, 0, t, &frame, players, NULL);
            assert(sparse.x.eased == x);
            assert(fabs(regular.x.eased - x) < 1e-9);
        }
    }
}

static void footing(void) {
    Motion m = {0};
    Frame frame = {0};
    Player players[PLAYERS] = {{.spawned = true, .grounded = true, .vx = PLAYER_SPEED + 1}};
    Player *p = players;
    // A rider moves with the deck, oscillating around a half-cell vertically.
    for (int t = 0; t < 30; ++t) {
        p->x += p->vx;
        p->y = 50 * SUBCELL + SUBCELL / 2 + (t % 2 ? 1 : -1);
        Camera c = motion_update(&m, (Origin){0}, 0, t, &frame, players, NULL);
        assert(c.top == 50 - CENTER_Y && m.poses[0].y == CENTER_Y);
        assert(!m.poses[0].walking && m.poses[0].grounded);
    }
    // Alternate grounded and airborne samples as the feet climb a staircase.
    frame.slots[0].controls = WALK_RIGHT;
    for (int t = 30; t < 90; ++t) {
        p->grounded = t % 8 == 0;
        p->vx = SUBCELL + (t % 2 ? 5 : -5);
        p->vy = -SUBCELL;
        p->x += p->vx;
        p->y += p->vy;
        motion_update(&m, (Origin){0}, 0, t, &frame, players, NULL);
        assert(m.poses[0].walking);
        if (t > 55)
            assert(m.poses[0].x == CENTER_X + 4 && m.poses[0].y == CENTER_Y - 4);
    }
    // Continued loss of contact ends the stride even at low speed.
    p->grounded = false;
    motion_update(&m, (Origin){0}, 0, 96, &frame, players, NULL);
    assert(!m.poses[0].grounded && !m.poses[0].walking);
    p->grounded = true;
    motion_update(&m, (Origin){0}, 0, 97, &frame, players, NULL);
    assert(m.poses[0].walking);
    p->grounded = false;
    p->vy = -PLAYER_JUMP;
    motion_update(&m, (Origin){0}, 0, 98, &frame, players, NULL);
    assert(!m.poses[0].grounded && !m.poses[0].walking);
}

static void corrections(void) {
    Motion m = {0};
    Player players[PLAYERS] = {{.spawned = true}};
    Frame frame = {0};
    motion_update(&m, (Origin){0}, 0, 0, &frame, players, NULL);
    players[0].x = VIEW_W * 2 * SUBCELL;
    motion_update(&m, (Origin){0}, 0, 1, &frame, players, NULL);
    assert(m.poses[0].x == CENTER_X);
    Player confirmed = players[0];
    players[0].x += 80 * SUBCELL;
    Camera c = motion_update(&m, (Origin){0}, 0, 61, &frame, players, &confirmed);
    assert(c.left == session_follow(&confirmed).left + 40);
    c = motion_update(&m, (Origin){0}, -1, 62, &frame, players, NULL);
    assert(!c.left && !c.top);
}

int main(void) {
    travel();
    footing();
    corrections();
}
