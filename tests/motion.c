#include "motion.h"
#include "player.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>

enum { CENTER_X = (VIEW_W - PLAYER_W) / 2, CENTER_Y = (VIEW_H - PLAYER_H) / 2 };

static void resize(void) {
    assert(motion_viewport(1280, 768, 0).width == VIEW_W);
    assert(motion_viewport(0, 720, 48).width == VIEW_W);
    assert(motion_viewport(1280, 0, 48).height == VIEW_H);
    assert(motion_viewport(1, INT_MAX, 48).height == VIEW_MAX_H);
    assert(motion_viewport(INT_MAX, 1, 48).width == VIEW_MAX_W);
    assert(motion_viewport(1280, 864, 48).width == VIEW_W);
    assert(motion_viewport(1920, 1080, 48).width == motion_viewport(1280, 720, 48).width);
    for (int w = 560; w <= 2780; ++w) {
        Viewport size = motion_viewport(w, 1000, 48);
        assert(session_valid_width(size.width));
        double ratio = (double)size.width / (size.height + 48);
        assert(fabs(ratio * 1000 / w - 1) < 0.005);
    }

    // A resize on a repeated tick must immediately shift both projections.
    Motion m = {0};
    Player players[PLAYERS] = {{.spawned = true, .x = 900 * SUBCELL, .y = 510 * SUBCELL}};
    // A nearby avatar at a fractional position must keep its world pixel
    // even when a one-cell change falls inside the rounding dead band.
    players[1] = (Player){.spawned = true, .x = 910 * SUBCELL + 7, .y = 524 * SUBCELL - 7};
    Frame frame = {0};
    for (int w = VIEW_MAX_W; w >= VIEW_MIN_W; --w) {
        Viewport size = session_viewport(w);
        assert(abs(size.width * size.height - VIEW_AREA) <= size.width / 2);
        assert(size.height <= VIEW_MAX_H);
        Camera c = motion_update(&m, (Origin){0}, 0, &frame, players, players, size);
        assert(c.left + size.width / 2 == 900 + PLAYER_W / 2);
        assert(c.top + size.height / 2 == 510 + PLAYER_H / 2);
        assert(m.poses[0].x + c.left == 900 && m.poses[0].y + c.top == 510);
        assert(m.poses[1].x + c.left == 910 && m.poses[1].y + c.top == 524);
    }
}

static void travel(void) {
    Motion regular = {0}, sparse = {0};
    Origin origin = {-TILE, 0};
    Frame frame = {.slots = {{.controls = WALK_RIGHT}}};
    Player players[PLAYERS] = {{.spawned = true, .flying = true}};
    int last = CENTER_X;
    for (int t = 0; t < 240; ++t) {
        frame.tick = t;
        if (t == 80) {
            origin.x += TILE;
            origin.y -= TILE;
        }
        players[0].x = (400 - origin.x) * SUBCELL + t * PLAYER_SPEED;
        players[0].y = (500 - origin.y) * SUBCELL - t * PLAYER_SPEED;
        Camera camera =
            motion_update(&regular, origin, 0, &frame, players, NULL, session_viewport(VIEW_W));
        AvatarPose pose = regular.poses[0];
        assert(pose.x >= last);
        last = pose.x;
        if (t >= 30) {
            assert(pose.x == CENTER_X + 6 && pose.y == CENTER_Y - 6);
            assert(fabs(camera.left + origin.x + pose.x - (400 + 1.5 * t)) <= 1);
        }
        if (t % 3 != 1) {
            Camera other =
                motion_update(&sparse, origin, 0, &frame, players, NULL, session_viewport(VIEW_W));
            assert(other.left == camera.left && other.top == camera.top);
            double x = sparse.x.eased;
            motion_update(&sparse, origin, 0, &frame, players, NULL, session_viewport(VIEW_W));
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
        frame.tick = t;
        p->x += p->vx;
        p->y = 50 * SUBCELL + SUBCELL / 2 + (t % 2 ? 1 : -1);
        Camera c =
            motion_update(&m, (Origin){0}, 0, &frame, players, NULL, session_viewport(VIEW_W));
        assert(c.top == 50 - CENTER_Y && m.poses[0].y == CENTER_Y);
        assert(!m.poses[0].walking && m.poses[0].grounded);
    }
    // Alternate grounded and airborne samples as the feet climb a staircase.
    frame.slots[0].controls = WALK_RIGHT;
    for (int t = 30; t < 90; ++t) {
        frame.tick = t;
        p->grounded = t % 8 == 0;
        p->vx = SUBCELL + (t % 2 ? 5 : -5);
        p->vy = -SUBCELL;
        p->x += p->vx;
        p->y += p->vy;
        motion_update(&m, (Origin){0}, 0, &frame, players, NULL, session_viewport(VIEW_W));
        assert(m.poses[0].walking);
        if (t > 55)
            assert(m.poses[0].x == CENTER_X + 4 && m.poses[0].y == CENTER_Y - 4);
    }
    // Continued loss of contact ends the stride even at low speed.
    p->grounded = false;
    frame.tick = 96;
    motion_update(&m, (Origin){0}, 0, &frame, players, NULL, session_viewport(VIEW_W));
    assert(!m.poses[0].grounded && !m.poses[0].walking);
    p->grounded = true;
    frame.tick = 97;
    motion_update(&m, (Origin){0}, 0, &frame, players, NULL, session_viewport(VIEW_W));
    assert(m.poses[0].walking);
    p->grounded = false;
    p->vy = -PLAYER_JUMP;
    frame.tick = 98;
    motion_update(&m, (Origin){0}, 0, &frame, players, NULL, session_viewport(VIEW_W));
    assert(!m.poses[0].grounded && !m.poses[0].walking);
}

static void corrections(void) {
    Motion m = {0};
    Player players[PLAYERS] = {{.spawned = true}};
    Frame frame = {0};
    motion_update(&m, (Origin){0}, 0, &frame, players, NULL, session_viewport(VIEW_W));
    players[0].x = VIEW_W * 2 * SUBCELL;
    frame.tick = 1;
    motion_update(&m, (Origin){0}, 0, &frame, players, NULL, session_viewport(VIEW_W));
    assert(m.poses[0].x == CENTER_X);
    Player confirmed = players[0];
    players[0].x += 80 * SUBCELL;
    frame.tick = 61;
    Camera c =
        motion_update(&m, (Origin){0}, 0, &frame, players, &confirmed, session_viewport(VIEW_W));
    assert(c.left == session_follow(&confirmed).left + 40);
    frame.tick = 62;
    c = motion_update(&m, (Origin){0}, -1, &frame, players, NULL, session_viewport(VIEW_W));
    assert(!c.left && !c.top);
    Origin origin = {-512, -128};
    players[0].grounded = true;
    m.free_crop = session_free_camera(origin, (Origin){-70, 90});
    c = motion_update(&m, origin, MOTION_FREE, &frame, players, NULL, session_viewport(VIEW_W));
    assert(c.left + VIEW_W / 2 == 442 && c.top + VIEW_H / 2 == 218);
    players[0].grounded = false;
    ++m.free_crop.left;
    c = motion_update(&m, origin, MOTION_FREE, &frame, players, NULL, session_viewport(VIEW_W));
    assert(c.left + VIEW_W / 2 == 443 && m.poses[0].grounded);
    m.free_crop = session_free_camera(origin, (Origin){INT32_MIN, INT32_MAX});
    c = motion_update(&m, origin, MOTION_FREE, &frame, players, NULL, session_viewport(VIEW_W));
    assert(c.left == -VIEW_W / 2 && c.top == ROOM_H - 1 - VIEW_H / 2);
}

int main(void) {
    resize();
    travel();
    footing();
    corrections();
}
