#include "hourglass.h"

#include <stdlib.h>

void hourglass_init(Hourglass *glass) {
    *glass = (Hourglass){0};
    for (int y = 10; y <= HEIGHT - 10; ++y) {
        int radius = abs(y - HEIGHT / 2);
        for (int x = 0; x < WIDTH; ++x) {
            int dx = abs(x - WIDTH / 2);
            if (radius >= 36 && dx <= 40) {
                glass->pixels[y][x] = FRAME;
            } else if (dx == radius + 1) {
                glass->pixels[y][x] = RIM;
            } else if (dx <= radius) {
                glass->pixels[y][x] = GLASS;
                if (y >= 20 && y < HEIGHT / 2)
                    glass->pixels[y][x] = (x + 3 * y) % 7 == 0 ? GOLD : SAND;
            }
        }
    }
}

bool hourglass_step(Hourglass *glass) {
    bool moved = false;
    // Bottom up so a grain cannot move twice in one tick.
    for (int y = HEIGHT - 2; y >= 0; --y) {
        for (int x = 1; x < WIDTH - 1; ++x) {
            uint8_t grain = glass->pixels[y][x];
            if (grain != SAND && grain != GOLD)
                continue;
            // Alternate diagonal preference by row to avoid draining one side first.
            int side = y % 2 ? 1 : -1;
            const int offsets[] = {0, side, -side};
            for (int i = 0; i < 3; ++i) {
                uint8_t *below = &glass->pixels[y + 1][x + offsets[i]];
                if (*below == GLASS) {
                    *below = grain;
                    glass->pixels[y][x] = GLASS;
                    moved = true;
                    break;
                }
            }
        }
    }
    return moved;
}
