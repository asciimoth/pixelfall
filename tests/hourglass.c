#include "hourglass.h"

#include <assert.h>
#include <stdio.h>

static int count_grains(const Hourglass *glass, int first_row) {
    int count = 0;
    for (int y = first_row; y < HEIGHT; ++y) {
        for (int x = 0; x < WIDTH; ++x) {
            uint8_t pixel = glass->pixels[y][x];
            assert(pixel < PIXEL_COUNT);
            count += pixel == SAND || pixel == GOLD;
        }
    }
    return count;
}

int main(void) {
    Hourglass glass;
    hourglass_init(&glass);
    int total = count_grains(&glass, 0);
    assert(total > 0);
    assert(count_grains(&glass, HEIGHT / 2) == 0);

    int ticks = 0;
    while (hourglass_step(&glass)) {
        ++ticks;
        assert(ticks <= total + HEIGHT);
        assert(count_grains(&glass, 0) == total);
        if (ticks == 1)
            assert(count_grains(&glass, HEIGHT / 2) == 1);
    }
    assert(count_grains(&glass, HEIGHT / 2 + 1) == total);
    printf("Hourglass transferred %d grains in %d ticks\n", total, ticks);
    return 0;
}
