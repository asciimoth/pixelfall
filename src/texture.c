#include "texture.h"
#include <stdbool.h>

static const uint32_t palette[256] = {
    ['#'] = 0x211c33,           ['B'] = 0x46283c,         ['w'] = 0x824038,
    ['b'] = 0xc36a40,           ['r'] = 0x7e293d,         ['R'] = 0xa4373e,
    ['o'] = 0xde5140,           ['a'] = 0xff824a,         ['h'] = 0xffbd68,
    ['Y'] = 0xfff6b0,           ['G'] = 0xffb338,         ['p'] = 0xf6cd96,
    ['s'] = 0xc3866c,           ['t'] = 0xffe5ac,         ['l'] = 0xadb6cc,
    ['m'] = 0x717697,           ['d'] = 0x444263,         ['v'] = 0x235454,
    ['V'] = 0x428269,           ['g'] = 0x96c766,         ['S'] = 0xe1faff,
    ['M'] = 0x85acc9,           ['D'] = 0x475775,         ['W'] = 0xe99542,
    ['P'] = 0xff2685,           ['L'] = 0xff9aca,         ['X'] = 0xc90869,
    [BRUSH_INK] = BRUSH_RGB,    ['N'] = 0x162f42,         ['f'] = 0x50b580,
    ['J'] = 0x89df91,           [BLOOD_INK] = 0xb01031,   [BLOOD_EDGE] = 0x790e29,
    [FLASH_DARK] = 0x48314c,    [FLASH_SMOKE] = 0x86516a, [FLASH_RED] = 0xe13436,
    [FLASH_ORANGE] = 0xff7021,  [FLASH_GOLD] = 0xffcf39,  [FLASH_WHITE] = 0xfffee1,
    [ARROW_FEATHER] = 0xffe5ac, [ARROW_SHAFT] = 0xc36a40, [ARROW_EDGE] = 0xadb6cc,
    [ARROW_POINT] = 0xe1faff,   [ARROW_FLAME] = 0xff7823,
};

uint32_t texture_color(uint8_t texel) {
    return palette[texel];
}

uint8_t texture_flash(int x, int y, int age) {
    // Hold each cel for two ticks. A bright core breaks into a ring of
    // individually cooling puffs, leaving the crater visible through the gaps.
    int t = age / 2, d2 = x * x + y * y;
    unsigned noise = texture_noise((x + FLASH_RADIUS) / 2, (y + FLASH_RADIUS) / 2);
    int edge = d2 + (int)(noise % 85) - 42;
    int radius = t < 3 ? 11 + 6 * t : 35 - 4 * t;
    if (radius > 0 && edge < radius * radius)
        return edge < radius * radius / 2 && t < 5 ? FLASH_WHITE
               : t < 6                             ? FLASH_GOLD
                                                   : FLASH_ORANGE;
    int wave = 15 + t * 4;
    if (t < 8 && d2 >= wave * wave && d2 < (wave + 2) * (wave + 2) && noise % 8 >= (unsigned)t)
        return t < 4 ? FLASH_WHITE : FLASH_GOLD;

    static const int rays[][2] = {{10, 0},  {9, 4},  {7, 7},   {4, 9},   {0, 10},  {-4, 9},
                                  {-7, 7},  {-9, 4}, {-10, 0}, {-9, -4}, {-7, -7}, {-4, -9},
                                  {0, -10}, {4, -9}, {7, -7},  {9, -4}};
    uint8_t ink = 0;
    for (int i = 0; i < 16; ++i) {
        int a = rays[i][0], b = rays[i][1];
        int along = (a * x + b * y) / 10, across = (a * y - b * x) / 10;
        int reach = 10 + 5 * t + i * 7 % 11;
        if (t < 8 && along > reach - 12 && along <= reach && across * across <= (reach - along) / 4)
            return t < 3 ? FLASH_WHITE : FLASH_GOLD;
        int phase = t + (i * 7 % 5);
        int r = (t < 3 ? 4 + 3 * t : 15 - phase) + (i % 3);
        if (r <= 0)
            continue;
        int distance = (t < 4 ? 7 + t * 4 : 21 + t / 2) + i * 3 % 7;
        int u = x - a * distance / 10, v = y - b * distance / 10 + t * t / 16;
        int q = u * u + v * v + (int)(noise % 13) - 6;
        if (q >= r * r)
            continue;
        bool hot = q * 2 < r * r;
        uint8_t color = phase < 7    ? (hot ? FLASH_GOLD : FLASH_ORANGE)
                        : phase < 11 ? (hot ? FLASH_ORANGE : FLASH_RED)
                                     : (hot ? FLASH_SMOKE : FLASH_DARK);
        if (color > ink)
            ink = color;
    }
    return ink;
}

int texture_ridge(int column, int layer) {
    enum { STEP = 48, PEAKS = SKY_W / STEP };
    _Static_assert(SKY_W % STEP == 0, "panorama must contain whole ridge segments");
    // Interpolate back to the first peak at the panorama seam.
    int k = column / STEP, t = column % STEP;
    int a = texture_noise(k, layer) % 70, b = texture_noise((k + 1) % PEAKS, layer) % 70;
    int height = (a * (STEP - t) + b * t) / STEP;
    return 155 + layer * 45 + height + texture_noise(column / 3, layer) % 4;
}

int texture_splatter(int x, int y, int width, int height, StainPixel pixels[STAIN_PIXELS]) {
    int count = 0;
    for (int b = y - STAIN_RADIUS; b <= y + STAIN_RADIUS; ++b) {
        if (b < 0 || b >= height)
            continue;
        for (int a = x - STAIN_RADIUS; a <= x + STAIN_RADIUS; ++a) {
            if (a < 0 || a >= width)
                continue;
            // Give each target pixel a fixed reach. Even overlapping hits
            // along a flat wall leave a ragged edge.
            unsigned distance2 = (a - x) * (a - x) + (b - y) * (b - y);
            if (distance2 && distance2 <= 1 + texture_noise(a, b) % 11)
                pixels[count++] = (StainPixel){a, b};
        }
    }
    return count;
}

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

uint8_t texture_spray(int x, int y) {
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

uint8_t texture_house(int x, int y) {
    return house[y][x] == '.' ? 0 : house[y][x];
}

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

uint8_t texture_prop(PropTexture texture, int x, int y, int width, int height) {
    if (texture == TEXTURE_ARROW) {
        static const char arrow[ARROW_H][ARROW_W + 1] = {"t.....l..", "tbbbbblSS", "t.....l.."};
        return arrow[y][x] == '.' ? 0 : arrow[y][x];
    }
    if (texture == TEXTURE_BOMB) {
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
        return bomb[y][x] == '.' ? 0 : bomb[y][x];
    }
    if (texture == TEXTURE_BARREL) {
        // Nearest neighbor at the local cell center.
        int u = (2 * x + 1) * BARREL_W / (2 * width);
        int v = (2 * y + 1) * BARREL_H / (2 * height);
        return barrel[v][u];
    }
    if (texture == TEXTURE_FIR) {
        enum { FIR_W = sizeof fir[0] - 1, FIR_H = sizeof fir / sizeof fir[0] };
        int u = (2 * x + 1) * FIR_W / (2 * width);
        int v = (2 * y + 1) * FIR_H / (2 * height);
        return fir[v][u] == '.' ? 0 : fir[v][u];
    }
    return GRAIN_BASE + x % 16 + y % 8 * 16;
}
