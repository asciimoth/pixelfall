#include "builtin.h"
#include "seed.h"

#include <stdio.h>
#include <stdlib.h>

// clang-format off
static const char spray[SPRAY_H][SPRAY_W + 1] = {
    ".P.........C.",
    "...###.###...",
    "..#LLP#LPP#..",
    "P.#LSPPPPP#C.",
    "..#PPPPPPX#C.",
    ".C.#PPPPX#C.P",
    "....#PPX#C...",
    "..P.P#X#C..C.",
    "....P.#C.....",
    "......C..P...",
    "......C......",
};
// clang-format on

uint8_t builtin_spray(int x, int y) {
    return spray[y][x] == '.' ? 0 : spray[y][x];
}

static const char house[HOUSE_H][HOUSE_W + 1] = {
    "...................##################...................",
    "..................#hhhhhhhhhhhhhhhhhh#..#######.........",
    ".................##rRohRooooooRooooooR#.#llllm#.........",
    "................#ho#rRohrrrrrrrrrrrrrrr##mmddB#.........",
    "...............#hoR##rRohooooRaaooooRaao#BBBBB#.........",
    "..............#hoR#BB#rRohooooRooooooRooo#lmdB#.........",
    ".............#hoR#BBBB#rRohrrrrrrrrrrrrrrr#ddB#.........",
    "............#hoR#BBbbBB#rRohoRaaooooRaaoooo#mB#.........",
    "...........#hoR#BBwwwwBB#rRohoRooooooRoooooo#B#.........",
    "..........#hoR#BBwwBBwwBB#rRohrrrrrrrrrrrrrrr##.........",
    ".........#hoR#BBbbbBBbbbBB#rRohaooooRaaooooRaa#.........",
    "........#hoR#BBwww####wwwBB#rRohoooooRooooooRoo#........",
    ".......#hoR#BBwww#bbbb#wwwBB#rRohrrrrrrrrrrrrrrr#.......",
    "......#hoR#BBbbb#bYYbYb#bbbBB#rRohooRaaooooRaaooo#......",
    ".....#hoR#BBBwww#bYYbYb#wwwBBB#rRohooRooooooRooooo#.....",
    "....#hoR#BBBwwww#bwwwww#wwwwBBB#rRohrrrrrrrrrrrrrrr#....",
    "...#hoR#BBBbbbbb#bGGbGb#bbbbbBBB#rRohaaooooRaaooooRa#...",
    "..#hoR#BBBwwwwww#bGGbGb#wwwwwwBBB#rRohRRRRRRrRRRRRRrR#..",
    ".#hoR#BBBwwwwwww#hhhhhh#wwwwwwwBBB#rRohRRRRRRRRRRRRRRR#.",
    "#hoR#BBBbbbbbbbb########bbbbbbbbBBB#rRohRRRrRRRRRRrRRRR#",
    "#bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbBBBBBBBBBBBBBBBB#",
    "###BBB##BBB##BBBBBBBBBBBBBB##BBB##BBB###################",
    "....#bBBwwwBBwwwwwwwwwwwwwwBBwwwBBwwbBB#BBBBBBBBBBB#....",
    "....#bVvhhBhhhBhhhBhhhBhhhBhhhBhvVvBbBB#BbBbbvVbBBB#....",
    "....#bvgVWWWWWWhWhWWWWWWWWWWWWWWvVvWbBW#wwwwwvgVwvV#....",
    "....#bvVvbbbbbbbbbbbbbbbbbbbbbbbvVbbbBb#wwwwwvVwwvgV....",
    "....#bvVvwwwwwwwwww#####wwwwwwwwvwwwbBw#BBBBBBBBBVv#....",
    "....#bVvhhhhhhhhh##hhbhb##hhhhhhvVhhbBh#bbbbbbbbbVv#....",
    "....#bvW######WW#hbBBBBBbb#WW######WbBW#ww######wvVv....",
    "....#bvgVbbbbb#b#bBwwbwwBb#b#bbbbbb#bBb#w#BBBBBB#vVv....",
    "....#bv#wYYwYY##hBwYYbYYwBb##wYYwYY#bBw#B#BGGBGG#BB#....",
    "....#bB#wYYwYY##bBwGGbGGwBw##wYYwYY#bBh#b#BYGBYG#BB#....",
    "....#bB#wYYwYY##hBbbbbbbbBb##wYYwYY#bBWww#BYGBYG#BB#....",
    "....#bB#wwwwww##bBwwwwwwwBw##wwwwww#bBb#w#BBBBBB#BB#....",
    "....#bB#wYGwYG##hBwbwbwbwBb##wYGwYG#bBw#B#BGGBGG#BB#....",
    "....#bB#wGGwGG##bBwbwbwbwBw##wGGwGG#bBh#b#BGGBGG#BB#....",
    "....#bB#wGGwGG##hBbbwbwbwBb##wGGwGG#bBWww#BaaBaa#BB#....",
    "....#bB#hhhhha##bBwwwbw##Bw##hhahhh#bBb#w#babbhb#BB#....",
    "....#bB#gVgV#gV#hBwbwbwY#Bb##gVgV#gVbBw#B##gV#gV#BB#....",
    "....#bBvVvhhhhh#bBwbwbwbwBw#hhhVvhhhbBh#bbbvVvbbbBB#....",
    "....#bBvVhWWWWh#hBwbwbwbwBb#WWWVvWWhbBW#wwwvVvwwwBB#....",
    "....#bBvVvbbbbb#bBwbwbwbwBw#bbbVvbbbbBb#wwwvVwwwwBB#....",
    "....###vgV######bBwbwbwbwBw####vVv#########vV#######....",
    "....#bbbBbbbbbb#wBwwwbwwwBB#bBbbbbbbBbwwwwwBwwwwwwB#....",
    "....#wwwBwwwwww#BBBBBBBBBBB#wBwwwwwwBwBBBBBBBBBBBBB#....",
    "....############bwwwwwwwwwwB########################....",
    "....#BbbbbbbBbbbwwwwwwwwwwwwBbbbbBbbbbwwBwwwwwwBwww#....",
    "....##########bwwwwwwwwwwwwwwB######################....",
};

// The staves extend past the silhouette so resampling never leaves gaps.
// Only the surviving wood mask determines which pixels are displayed.
enum { BARREL_W = 14, BARREL_H = 16 };
// clang-format off
static const char barrel[BARREL_H][BARREL_W + 1] = {
    "BBwhhhhhWWwwBB",
    "BwhWWbbbbwwwBB",
    "BbhhhhhWWbbwwB",
    "DMMSSMMMllmDD#",
    "DmMSMMlMmmDD##",
    "BwbWbwwbwwBwBB",
    "BbhWbwWWwbbwbB",
    "wbhWbwWWwbBbbB",
    "wbWWbwWWwbBbbB",
    "BbhWbwWWwbBbbB",
    "BwbWbwwbwwBwBB",
    "DMMSSMMMllmDD#",
    "DmMSMMlMmmDD##",
    "BwbWbwWWwbBbbB",
    "BBbWwWwWbbwBwB",
    "BBBwwwwwwwwBBB",
};

// All scales keep the boughs connected to the trunk by shared edges.
static const char fir[][26] = {
    "............g............",
    "............J............",
    "...........gJ............",
    "...........JfV...........",
    "..........JfVV...........",
    "..........VvVfJ..........",
    ".........fvfVvvv.........",
    ".........vgJVv.V.........",
    "..........Jfvv...........",
    ".........gJfVVf..........",
    ".........JfVvfV..........",
    "........JfVvVvvf.........",
    "......vgfVvfVvvvVv.......",
    "......vfvvvVvNvvvv.......",
    "......Vv.gJfvvN..v.......",
    "........gJfVVff..........",
    "........JfVvVvfJ.........",
    ".......JfVvvvfVVf........",
    "......gfVvvfVVvvfv.......",
    ".....JfVvVfVvvNvVvv......",
    ".....Vv.vVvvNvvvvvV......",
    "....Vv..vNvvNN.v..v......",
    "....v..gJfVvVvfV.........",
    ".......JfVvfVvvfJ........",
    "......JfVvVfvNvVfV.......",
    ".....gfVvVfVvvvVvfJ......",
    "....JfVvVvvvVvvNvVfv.....",
    "..vvfVvvNvfVvvNNvvvVv....",
    "..vVvv.vVvvvNvv.v..vV....",
    "..fv..vNvvNNvNv.....v....",
    "..v...gJfVvvNvvfV........",
    ".....gJfVvvfVvVffJ.......",
    ".....JfVvVfVvvvfVfV......",
    "....JfVvfVvvfVvNvVfJ.....",
    "...gfVvVVvVfVvvNvvVfV....",
    "..vfVvvvNfVvvNvVvvVvfv...",
    ".vJvv.vNvVvvNvvvNv.vvVv..",
    ".vVv..v.vvNNvNv.vvvvvVv..",
    ".fv..gJfVvNvNNvfVv...vV..",
    ".v...JfVvfVvvNvVfV....v..",
    "....gfVvVfVVvvVvffJ......",
    "...JfVvVfVvvfVvvVvfV.....",
    "...fVvfVvvVfVvvNvVvfJ....",
    "..JvvVvvVfVvvNvfvvVvfV...",
    ".gfVvvNVVvvNvvVvvNvvVfJ..",
    "vfVvvvvVvNvvNvvNv.vvVvfvv",
    "Jvv..vNvv.vvvNvNv..v.vVvv",
    "Vv...vvv..BbBv.vv....vvVv",
    "v.....v...wbbBw.v.....vvf",
    "..........wWbwB........vV",
    "..........wbbwB.........v",
    "..........wWbwB..........",
    "..........wWbwB..........",
    "..........wbbwB..........",
    "..........wbbwB..........",
    "..........wBbwB..........",
    "..........wwbwB..........",
    "..........wbbwB..........",
    "..........bWbwB..........",
    "..........bWbwB..........",
    "..........wbbwB..........",
    "..........wbwwB..........",
    "..........wbbwB..........",
    ".........wbWbwwB.........",
    "........wbWbwwBwB........",
    ".......wbbwwBwbwBB.......",
};
// clang-format on

static const char arrow[ARROW_H][ARROW_W + 1] = {"t.....l..", "tbbbbblSS", "t.....l.."};
// clang-format off
static const char bomb[BOMB_SIZE][BOMB_SIZE + 1] = {
    "...#GYG#...",
    "..#moRoB#..",
    ".#lSmdddB#.",
    "#lSmdddddB#",
    "#mmddoRddB#",
    "#dddGYGoBB#",
    "#dddRoRBBB#",
    "#ddBBBBBBd#",
    ".#BBBBBBd#.",
    "..#Bdddm#..",
    "...#####...",
};
// clang-format on

typedef struct {
    const char *name;
    int width, height;
    const char *rows; // Includes a trailing NUL per row. Grain is generated.
} Source;

#define IMAGE(name, rows)                                                                          \
    {name, sizeof(rows[0]) - 1, sizeof(rows) / sizeof(rows[0]), (const char *)rows}
static const Source sources[TEXTURE_SKY] = {
    [TEXTURE_GRAIN] = {"grain", 16, 8, NULL}, [TEXTURE_BARREL] = IMAGE("barrel", barrel),
    [TEXTURE_FIR] = IMAGE("fir", fir),        [TEXTURE_BOMB] = IMAGE("bomb", bomb),
    [TEXTURE_ARROW] = IMAGE("arrow", arrow),  [TEXTURE_HOUSE] = IMAGE("house", house),
    [TEXTURE_SPRAY] = IMAGE("spray", spray),
};
#undef IMAGE

Texel builtin_prop(TextureId id, int x, int y, int width, int height) {
    if (!id)
        return 0;
    if (id > TEXTURE_BUILTINS)
        return texture_ref(id, y * width + x);
    if (id >= TEXTURE_SKY)
        return texture_ref(id, texture_offset(SKY_TILE, SKY_TILE, x, y, width, height));
    const Source *s = &sources[id];
    if (id == TEXTURE_GRAIN)
        return texture_ref(id, x % 16 + y % 8 * 16);
    return texture_ref(id, texture_offset(s->width, s->height, x, y, width, height));
}

uint8_t builtin_texel(uint64_t art, Texel texel) {
    TextureId id = texture_id(texel);
    if (!id)
        return texel <= UINT8_MAX ? texel : 0;
    if (id >= TEXTURE_SKY)
        return 0;
    const Source *s = &sources[id];
    int offset = (uint16_t)texel;
    if (offset >= s->width * s->height)
        return 0;
    if (id == TEXTURE_GRAIN) {
        int u = offset % s->width, row = offset / s->width;
        if (!u || row == 7)
            return GRAIN_EDGE;
        if (u == 2 && row == 2)
            return GRAIN_LIGHT;
        return seed_xy(seed_word(art, 1), u / 5, row) % 3 ? GRAIN_DARK : GRAIN_GOLD;
    }
    char ink = s->rows[offset + offset / s->width];
    return ink == '.' ? 0 : ink;
}

int builtin_ridge(uint64_t art, int column, int layer) {
    enum { STEP = 48, PEAKS = SKY_W / STEP };
    _Static_assert(SKY_W % STEP == 0, "panorama must contain whole ridge segments");
    // Interpolate back to the first peak at the panorama seam.
    int k = column / STEP, t = column % STEP;
    uint64_t peaks = seed_word(art, 2);
    int a = seed_xy(peaks, k, layer) % 70, b = seed_xy(peaks, (k + 1) % PEAKS, layer) % 70;
    int height = (a * (STEP - t) + b * t) / STEP;
    return 155 + layer * 45 + height + seed_xy(seed_word(art, 3), column / 3, layer) % 4;
}

// Generate one tile at a time. Use panorama coordinates for both ridges
// and trees so branches crossing a tile boundary stay continuous.
static void backdrop(uint64_t art, uint8_t *pixels, int tile) {
    uint64_t stars = seed_word(art, 4), trees = seed_word(art, 5);
    int left = tile % SKY_COLS * SKY_TILE;
    int top = tile / SKY_COLS * SKY_TILE - SKY_ORIGIN;
    for (int i = 0; i < SKY_TILE; ++i) {
        int x = left + i;
        int heights[SKY_LAYERS];
        for (int k = 0; k < SKY_LAYERS; ++k)
            heights[k] = builtin_ridge(art, x, k);
        for (int j = 0; j < SKY_TILE; ++j) {
            int y = top + j;
            uint8_t ink = y < 136 && seed_xy(stars, x, y) % 367 == 0 ? SKY_STAR : 0;
            int a = x - 429, b = y - 160;
            if (a * a + b * b <= 29 * 29 && !(b > 8 && y % 6 == 0))
                ink = SKY_SUN;
            for (int k = 0; k < SKY_LAYERS; ++k)
                if (y >= heights[k])
                    ink = SKY_HILL + k;
            pixels[j * SKY_TILE + i] = ink;
        }
    }
    for (int x = 8; x < SKY_W - 8; x += 5 + seed_xy(trees, x, 0) % 10) {
        int base = builtin_ridge(art, x, 3) + 3, h = 15 + seed_xy(trees, x, 1) % 43;
        for (int i = 0; i < h; ++i) {
            int row = base - h + i - top;
            if ((unsigned)row >= SKY_TILE)
                continue;
            int r = (i % 10 + i / 3) / 4;
            for (int a = -r; a <= r; ++a) {
                int col = x + a - left;
                if ((unsigned)col < SKY_TILE)
                    pixels[row * SKY_TILE + col] = SKY_HILL + 3;
            }
        }
    }
}

TextureCatalog *builtin_catalog(uint64_t art) {
    TextureCatalog *catalog = texture_create();
    if (!catalog)
        return NULL;
    uint8_t *pixels = malloc(TEXTURE_PIXELS);
    if (!pixels)
        goto fail;
    for (TextureId id = 1; id < TEXTURE_SKY; ++id) {
        const Source *s = &sources[id];
        size_t count = s->width * s->height;
        if (count > TEXTURE_PIXELS)
            goto fail;
        for (size_t i = 0; i < count; ++i)
            pixels[i] = builtin_texel(art, texture_ref(id, i));
        if (!texture_register(catalog, id, s->name, s->width, s->height, pixels, count))
            goto fail;
    }
    _Static_assert(SKY_TILE * SKY_TILE <= TEXTURE_PIXELS, "backdrop tile must fit an image");
    for (int i = 0; i < SKY_TILES; ++i) {
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "sky-%d", i);
        backdrop(art, pixels, i);
        if (!texture_register(catalog, TEXTURE_SKY + i, name, SKY_TILE, SKY_TILE, pixels,
                              SKY_TILE * SKY_TILE))
            goto fail;
    }
    free(pixels);
    return catalog;
fail:
    free(pixels);
    texture_destroy(catalog);
    return NULL;
}
