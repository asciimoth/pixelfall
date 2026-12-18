#ifndef PIXELFALL_PLAYER_H
#define PIXELFALL_PLAYER_H

#include "sim.h"

enum { PLAYER_BYTES = 8, PLAYER_SPEED = 24 }; // Walking and flight in subcells per tick.

// Add one point, saturating at the limit. sim_step emits blood for each increase.
void player_damage(Player *player);
// Resolve this tick's horizontal input before movement or a kick.
bool player_faces_left(const Player *player, uint8_t controls);
// Recheck grounding and buoyancy after removing support, without a second movement.
void player_refresh_support(Player *player, const World *world);
// Read an in-bounds cell for movement. Report foreground props as GRAIN
// (solid, with climbable edges). Predict only the pose, never damage.
typedef struct {
    const void *context;
    uint8_t (*at)(const void *context, int x, int y);
} PlayerField;
void player_predict(Player *player, PlayerField field, Input input);
// Run after grid reactions, once per spawned slot. Velocity is in subcells/tick.
// Return true on a hard landing, so the supporting prop can take damage too.
bool player_step(Player *player, const World *world, Input input);
// Canonical little-endian join and digest representation. Return false on
// wrong length or if a decoded position, speed or flag is out of range.
bool player_encode(uint8_t *dst, size_t size, const Player *player);
bool player_decode(Player *player, const uint8_t *src, size_t size);

#endif
