#include "motion.h"
#include "player.h"

#include <math.h>
#include <stdlib.h>

Viewport motion_viewport(int width, int height, int margin) {
    if (width <= 0 || height <= 0)
        return session_viewport(VIEW_W);
    // Solve w / (area / w + bars) = drawable aspect, then round once.
    double aspect = (double)width / height;
    double half = aspect * margin / 2;
    double cells = half + sqrt(half * half + VIEW_AREA * aspect);
    return session_viewport((int)round(fmin(VIEW_MAX_W, fmax(VIEW_MIN_W, cells))));
}

// Keep the previous pixel through small reversals around a rounding boundary.
static double snap(double value, double previous, bool reset) {
    // Allow five subcells past the midpoint, always less than a full cell.
    const double threshold = 0.5 + 5.0 / SUBCELL;
    return !reset && fabs(value - previous) < threshold ? previous : floor(value + 0.5);
}

static void follow(CameraAxis *axis, double target, double decay, double travel, bool reset) {
    // Integrate a linearly moving target across skipped ticks. A duplicate
    // draw holds the camera even if prediction corrects the current pose.
    if (reset)
        axis->eased = target;
    else if (decay < 1)
        axis->eased =
            target + (axis->eased - axis->target) * decay - (target - axis->target) * travel;
    axis->target = target;
}

static void project(AvatarPose *pose, const Player *player, uint8_t controls, double left,
                    double top, uint64_t ticks, bool reset) {
    if (!player->spawned) {
        *pose = (AvatarPose){0};
        return;
    }
    // Subtract before rounding. Rounding each world coordinate first
    // can make a constant camera-relative offset alternate by one cell.
    double x = player->x / (double)SUBCELL - left;
    double y = player->y / (double)SUBCELL - top;
    bool fresh = reset || !pose->visible;
    pose->x = (int)snap(x, pose->x, fresh);
    pose->y = (int)snap(y, pose->y, fresh);
    pose->visible = true;

    // Rounded feet briefly lose contact on stair-stepped slopes. Keep
    // the stride through those gaps, but release immediately on a jump.
    enum { GRACE = 8 };
    if (player->grounded)
        pose->airborne = 0;
    else if (fresh || player->flying || player->swimming || abs(player->vy) > PLAYER_SPEED ||
             ticks > GRACE - pose->airborne)
        pose->airborne = GRACE;
    else
        pose->airborne += (unsigned)ticks;
    pose->grounded = pose->airborne < GRACE;
    pose->walking =
        pose->grounded && !player->flying && player->vx && (controls & (WALK_LEFT | WALK_RIGHT));
}

Camera motion_update(Motion *m, Origin origin, int focus, const Frame *frame,
                     const Player players[PLAYERS], const Player *confirmed, Viewport size) {
    uint64_t tick = frame->tick;
    const Player *p = focus >= 0 && focus < PLAYERS ? &players[focus] : NULL;
    Camera target = focus == MOTION_FREE ? m->free_crop
                    : focus < 0          ? (Camera){0}
                                         : session_follow(p);
    double left = (double)origin.x + target.left, top = (double)origin.y + target.top;
    if (p && p->spawned) {
        left += (p->x % SUBCELL) / (double)SUBCELL;
        top += (p->y % SUBCELL) / (double)SUBCELL;
    }
    bool reset = !m->ready || m->focus != focus || tick < m->tick ||
                 fabs(left - m->x.eased) > VIEW_W || fabs(top - m->y.eased) > VIEW_H;
    uint64_t ticks = reset ? 0 : tick - m->tick;
    if (focus == MOTION_FREE) {
        // Apply direct moves even between ticks without resetting avatar movement.
        m->x.eased = left;
        m->y.eased = top;
    } else {
        // 65 ms exponential follow, evaluated on the displayed tick clock.
        const double lag = HZ * 0.065;
        double decay = exp(-(double)ticks / lag);
        double travel = ticks ? lag * (1 - decay) / ticks : 0;
        follow(&m->x, left, decay, travel, reset);
        follow(&m->y, top, decay, travel, reset);
    }
    if (confirmed) {
        // Reserve the rest of the live stream margin for placement previews.
        Camera limit = session_follow(confirmed);
        double x = (double)origin.x + limit.left, y = (double)origin.y + limit.top;
        m->x.eased = fmax(x - 40, fmin(x + 40, m->x.eased));
        m->y.eased = fmax(y - 40, fmin(y + 40, m->y.eased));
    }
    m->x.pixel = snap(m->x.eased, m->x.pixel, reset);
    m->y.pixel = snap(m->y.eased, m->y.pixel, reset);
    m->tick = tick;
    m->focus = focus;
    m->ready = true;

    // Apply the crop after easing so resizing between ticks never pans the camera.
    Camera offset = session_reframe((Camera){0}, size);
    for (int i = 0; i < PLAYERS; ++i) {
        AvatarPose *pose = &m->poses[i];
        // Compare subcell motion against the previous pixel in the new crop.
        pose->x += m->offset.left - offset.left;
        pose->y += m->offset.top - offset.top;
        project(pose, &players[i], frame->slots[i].controls, m->x.eased - origin.x + offset.left,
                m->y.eased - origin.y + offset.top, ticks, reset);
    }
    m->offset = offset;
    return (Camera){(int)(m->x.pixel - origin.x) + offset.left,
                    (int)(m->y.pixel - origin.y) + offset.top};
}
