#ifndef PIXELFALL_PLAYER_H
#define PIXELFALL_PLAYER_H

#include "sim.h"

enum { PLAYER_BYTES = 8 };

// Run after grid reactions, once per spawned slot. Velocity is in subcells/tick.
void player_step(Player *player, const World *world, Input input);
// Canonical little-endian join and digest representation. Return false on
// wrong length or if a decoded position, speed or flag is out of range.
bool player_encode(uint8_t *dst, size_t size, const Player *player);
bool player_decode(Player *player, const uint8_t *src, size_t size);

#endif
