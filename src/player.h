#ifndef PIXELFALL_PLAYER_H
#define PIXELFALL_PLAYER_H

#include "sim.h"

enum {
    PLAYER_BYTES = 10,
    PLAYER_OIL_TICKS = 3 * HZ,
    PLAYER_RADIUS = 2 * SUBCELL + SUBCELL / 4, // Rounded box corner radius in subcells
    PLAYER_SPEED = 24,                         // Subcells per tick
    PLAYER_ACCELERATION = 12,
    PLAYER_GRAVITY = 4,
    PLAYER_JUMP = 61,
    PLAYER_HARD_LANDING = 84,
    PLAYER_FALL_SPEED = 88,
    PLAYER_MAX_SPEED = 342, // Box2D's 80 m/s at 16 cells/m, rounded up
    PLAYER_FLOAT = 6 * SUBCELL
};

// Does the spawned player's rounded body overlap this in-bounds cell?
bool player_covers(const Player *player, int x, int y);
// Borrow the first player overlapping this in-bounds cell, or NULL.
// Touching an edge is allowed. The result points into players.
const Player *player_at(const Player players[PLAYERS], int x, int y);
static inline bool player_occupies(const Player players[PLAYERS], int x, int y) {
    return player_at(players, x, y) != NULL;
}
// Resolve this tick's horizontal input before movement or a kick.
bool player_faces_left(const Player *player, uint8_t controls);
// Read an in-bounds cell. Report foreground props as PROP_STEP for prediction.
typedef struct {
    const Materials *mat;
    const void *context;
    uint8_t (*at)(const void *context, int x, int y);
} PlayerField;
// Target velocity for this tick's force and one-shot jump impulse.
typedef struct {
    int vx, vy;
    bool jump, slippery;
} PlayerMotion;
// Update facing, flight and the oil timer for an active slot. The horizontal
// speed underfoot is in subcells per tick.
PlayerMotion player_control(World *world, int slot, Input input, int support_vx);
// After the solve, sample liquid contacts. Return true for a hard landing.
bool player_finish(Player *player, const World *world, int incoming_vy);
// Resolve burning and fire spread for an active player. Return the row-major
// cell to ignite after all players sample their contacts, or -1 for none.
int player_heat(World *world, int slot);
// Predict the local pose at tick against fixed confirmed terrain and foreground props.
void player_predict(Player *player, PlayerField field, int slot, Input input, uint64_t tick);
// Offset a displayed pose by up to dx, dy subcells, stopping at obstacles.
// Only the position changes. Never feed this pose back into the motor.
void player_offset(Player *player, PlayerField field, int dx, int dy);
// Canonical little-endian join and digest representation. Return false on
// wrong length or if a decoded position, speed or flag is out of range.
bool player_encode(uint8_t *dst, size_t size, const Player *player);
bool player_decode(Player *player, const uint8_t *src, size_t size);
uint64_t player_hash(uint64_t hash, const Player *player);

#endif
