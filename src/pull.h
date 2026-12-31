#ifndef PIXELFALL_PULL_H
#define PIXELFALL_PULL_H

#include "rigid.h"

#include <box2d/box2d.h>
#include <math.h>

enum { PULL_SPEED = 32 }; // Maximum target speed in meters per second.

// Both the host and the presentation solver use a body-local point in
// meters and a target in grid cells. Only the host records impact deltas.
// Drive the picked point toward the cursor. Limit the target speed even
// for a one-tick flick across the screen. Correct the tangential impulse
// for rotation about the center so a long lever cannot amplify the pull.
static inline void pull_apply(b2BodyId body, b2Vec2 local, int x, int y, bool drag, bool steady) {
    b2Pos point = b2Body_GetWorldPoint(body, local);
    b2Pos target = {(x + 0.5f) / RIGID_CELLS_PER_METER, (y + 0.5f) / RIGID_CELLS_PER_METER};
    b2Vec2 desired = b2MulSV(20, b2Sub(target, point));
    float speed = b2Length(desired);
    b2Vec2 velocity = b2Body_GetWorldPointVelocity(body, point);
    // CCD can carry the launch speed across a one-cell gap into the next tick.
    // Ramp up a held prop from rest, but keep the full one-tick release flick.
    float limit = drag ? fminf(PULL_SPEED, b2Length(velocity) + 16) : PULL_SPEED;
    if (speed > limit)
        desired = b2MulSV(limit / speed, desired);
    if (steady)
        point = b2Body_GetWorldCenter(body);
    b2Vec2 delta = b2Sub(desired, velocity);
    b2Vec2 tangent = b2LeftPerp(b2Sub(point, b2Body_GetWorldCenter(body)));
    float mass = b2Body_GetMass(body);
    float denom = b2Body_GetRotationalInertia(body) / mass + b2LengthSquared(tangent);
    if (!b2Body_GetMotionLocks(body).angularZ && denom > 0)
        delta = b2MulSub(delta, b2Dot(delta, tangent) / denom, tangent);
    if (steady)
        b2Body_SetAngularVelocity(body, 0.5f * b2Body_GetAngularVelocity(body));
    b2Body_ApplyLinearImpulse(body, b2MulSV(0.5f * mass, delta), point, true);
}

#endif
