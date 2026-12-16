#ifndef PIXELFALL_HOURGLASS_H
#define PIXELFALL_HOURGLASS_H

#include <stdbool.h>
#include <stdint.h>

enum { WIDTH = 160, HEIGHT = 96 };
enum Pixel { SKY, GLASS, RIM, FRAME, SAND, GOLD, PIXEL_COUNT };

typedef struct {
    uint8_t pixels[HEIGHT][WIDTH];
} Hourglass;

void hourglass_init(Hourglass *glass);
/* Advance one tick. Returns false once all grains have settled. */
bool hourglass_step(Hourglass *glass);

#endif
