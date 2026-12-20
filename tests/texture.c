#include "texture.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>

static void ridge(void) {
    // A ridge slopes at most two cells per column, plus up to three cells
    // of surface noise. The last and first columns are neighbors too.
    for (int layer = 0; layer < SKY_LAYERS; ++layer) {
        int previous = texture_ridge(SKY_W - 1, layer);
        for (int x = 0; x < SKY_W; ++x) {
            int height = texture_ridge(x, layer);
            assert(abs(height - previous) <= 5);
            previous = height;
        }
    }
}

static void flash(void) {
    assert(texture_flash(0, 0, 0) == FLASH_WHITE);
    assert(texture_flash(0, 0, 10) == FLASH_GOLD);
    assert(texture_flash(0, 0, 12) == FLASH_ORANGE);
    assert(!texture_flash(0, 0, FLASH_TICKS - 1));

    for (int age = 0; age < FLASH_TICKS; age += 2)
        for (int y = -FLASH_RADIUS; y <= FLASH_RADIUS; ++y)
            for (int x = -FLASH_RADIUS; x <= FLASH_RADIUS; ++x) {
                uint8_t ink = texture_flash(x, y, age);
                assert(ink == texture_flash(x, y, age + 1));
                assert(!ink || (ink >= FLASH_DARK && ink <= FLASH_WHITE && texture_color(ink)));
            }
}

static void splatter(void) {
    enum { WIDTH = 9, HEIGHT = 7 };
    const StainPixel hits[] = {
        {0, 0}, {WIDTH - 1, 0}, {0, HEIGHT - 1}, {WIDTH - 1, HEIGHT - 1}, {WIDTH / 2, HEIGHT / 2}};
    StainPixel pixels[STAIN_PIXELS];
    assert(texture_splatter(0, 0, 1, 1, pixels) == 0);
    for (size_t i = 0; i < sizeof hits / sizeof hits[0]; ++i) {
        StainPixel hit = hits[i];
        int count = texture_splatter(hit.x, hit.y, WIDTH, HEIGHT, pixels);
        assert(count > 0 && count <= STAIN_PIXELS);
        bool marked[HEIGHT][WIDTH] = {0};
        for (int k = 0; k < count; ++k) {
            StainPixel p = pixels[k];
            assert(p.x >= 0 && p.x < WIDTH && p.y >= 0 && p.y < HEIGHT);
            assert(abs(p.x - hit.x) <= STAIN_RADIUS && abs(p.y - hit.y) <= STAIN_RADIUS);
            assert(!marked[p.y][p.x]);
            marked[p.y][p.x] = true;
        }
        assert(!marked[hit.y][hit.x]);
        // Every adjacent cell is within even the shortest reach.
        if (hit.x > 0)
            assert(marked[hit.y][hit.x - 1]);
        if (hit.x + 1 < WIDTH)
            assert(marked[hit.y][hit.x + 1]);
        if (hit.y > 0)
            assert(marked[hit.y - 1][hit.x]);
        if (hit.y + 1 < HEIGHT)
            assert(marked[hit.y + 1][hit.x]);
    }
}

static void stencils(void) {
    assert(!texture_house(0, 0) && !texture_spray(0, 0));
    assert(texture_house(19, 0) == '#' && texture_spray(1, 0) == 'P');
    for (int y = 0; y < HOUSE_H; ++y)
        for (int x = 0; x < HOUSE_W; ++x) {
            uint8_t ink = texture_house(x, y);
            assert(!ink || texture_color(ink));
        }
    for (int y = 0; y < SPRAY_H; ++y)
        for (int x = 0; x < SPRAY_W; ++x) {
            uint8_t ink = texture_spray(x, y);
            assert(!ink || texture_color(ink));
        }
}

int main(void) {
    ridge();
    flash();
    splatter();
    stencils();
    return 0;
}
