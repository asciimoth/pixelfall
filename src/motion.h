#ifndef PIXELFALL_MOTION_H
#define PIXELFALL_MOTION_H

#include "session.h"

typedef struct {
    int x, y; // Top left in viewport cells.
    unsigned airborne;
    bool visible, grounded, walking;
} AvatarPose;

typedef struct {
    double target, eased, pixel; // World cells, independent of the current grid origin.
} CameraAxis;

enum { MOTION_FREE = -2 };

// Zero-initialize once per viewer. Never written back to a snapshot.
typedef struct {
    CameraAxis x, y;
    Camera free_crop; // Reference crop for MOTION_FREE, relative to the grid.
    Camera offset;    // Last crop relative to the reference view, in cells.
    AvatarPose poses[PLAYERS];
    uint64_t tick;
    int focus;
    bool ready;
} Motion;

// Fit the world and the total vertical margin into a drawable measured in pixels.
// Return the reference size for an empty drawable.
Viewport motion_viewport(int width, int height, int margin);

// Project the displayed players and return the integer camera relative to origin.
// Focus is a player slot, MOTION_FREE for a direct crop, -1 for a fixed station
// or PLAYERS for the empty room.
// Tick includes any local prediction. A confirmed stream player bounds camera lag.
Camera motion_update(Motion *motion, Origin origin, int focus, uint64_t tick, const Frame *frame,
                     const Player players[PLAYERS], const Player *confirmed, Viewport size);

#endif
