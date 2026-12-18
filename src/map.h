#ifndef PIXELFALL_MAP_H
#define PIXELFALL_MAP_H

#include "sim.h"

enum { LOAD_TICKS = 2, SLOW_MIN = 3 * HZ, SLOW_MAX = 4 * HZ };
_Static_assert(SLOW_MAX < (int)COLD, "load timers must fit below the sentinel");

// Build the immutable backing image. The station is the separate regions fixture.
void map_build(RoomMap *map, bool station);
// Complete outstanding requests at the start of a tick, before activation.
// False on solver or prop allocation failure. Stop the session.
bool map_complete(World *w);
// Queue cold tiles without resetting outstanding requests or activating the halo.
void map_request(World *w, const TileSet *active, TileSet forecast);

#endif
