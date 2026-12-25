#ifndef PIXELFALL_TEST_MATERIAL_IDS_H
#define PIXELFALL_TEST_MATERIAL_IDS_H

#include "frame.h"
enum { BLOOD_INK = 'K', BLOOD_EDGE = 'k' };

// Declaration order in demos/default/materials.lua and the tests' Lua fixture.
enum { ROCK = 1, WOOD, GRAIN, WATER, BLOOD, OIL, FUSE, EMBER, SMOKE, FIRE, FIRE_TICKS = 60 };
enum { BUILD_ROCK = FILL_FLAG + ROCK, BUILD_WOOD, POUR_SAND, POUR_WATER, POUR_BLOOD, POUR_OIL };

#endif
