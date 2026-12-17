#include "texture.h"

static const uint32_t palette[256] = {
    ['#'] = 0x211c33,       ['B'] = 0x46283c,        ['w'] = 0x824038, ['b'] = 0xc36a40,
    ['r'] = 0x7e293d,       ['R'] = 0xa4373e,        ['o'] = 0xde5140, ['a'] = 0xff824a,
    ['h'] = 0xffbd68,       ['Y'] = 0xfff6b0,        ['G'] = 0xffb338, ['p'] = 0xf6cd96,
    ['s'] = 0xc3866c,       ['t'] = 0xffe5ac,        ['l'] = 0xadb6cc, ['m'] = 0x717697,
    ['d'] = 0x444263,       ['v'] = 0x235454,        ['V'] = 0x428269, ['g'] = 0x96c766,
    ['S'] = 0xe1faff,       ['M'] = 0x85acc9,        ['D'] = 0x475775, ['W'] = 0xe99542,
    ['P'] = 0xff2685,       ['L'] = 0xff9aca,        ['X'] = 0xc90869, [BRUSH_INK] = BRUSH_RGB,
    [BLOOD_INK] = 0xb01031, [BLOOD_EDGE] = 0x790e29,
};

uint32_t texture_color(uint8_t texel) {
    return palette[texel];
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
    "....#bBBpppBBtpppppppppppppBBpppBBppbBB#ssssBBsssBB#....",
    "....#bVvppBpppBpppBpppBpppBpppBpvVvBbBB#BsBssvVsBBB#....",
    "....#bvgVppppppsptppppppppppppppvVvpbBp#sssssvgVsvV#....",
    "....#bvVvpppppppppppppppppppppppvVppbBp#sssssvVssvgV....",
    "....#bvVvpppppptppp#####ppppppppvpppbBp#ssssmssssVv#....",
    "....#bVvppppppppp##llmlm##ppppppvVppbBp#mssmsssssVv#....",
    "....#bvp######pp#lmBBBBBmm#pp######pbBp#ss######svVv....",
    "....#bvgVbbbbb#p#mBwwbwwBm#p#bbbbbb#bBp#s#BBBBBB#vVv....",
    "....#bv#wYYwYY##lBwYYbYYwBm##wYYwYY#bBp#s#BGGBGG#BB#....",
    "....#bB#wYYwYY##mBwGGbGGwBd##wYYwYY#bBp#s#BYGBYG#BB#....",
    "....#bB#wYYwYY##lBbbbbbbbBm##wYYwYY#bBpms#BYGBYG#BB#....",
    "....#bB#wwwwww##mBwwwwwwwBd##wwwwww#bBp#s#BBBBBB#BB#....",
    "....#bB#wYGwYG##lBwbwbwbwBm##wYGwYG#bBp#s#BGGBGG#BB#....",
    "....#bB#wGGwGG##mBwbwbwbwBd##wGGwGG#bBp#s#BGGBGG#BB#....",
    "....#bB#wGGwGG##lBbbwbwbwBm##wGGwGG#bBpms#BaaBaa#BB#....",
    "....#bB#hhhhha##mBwwwbw##Bd##hhahhh#bBp#s#babbhb#BB#....",
    "....#bB#gVgV#gV#lBwbwbwY#Bm##gVgV#gVbBp#s##gV#gV#BB#....",
    "....#bBvVvppppp#mBwbwbwbwBd#pppVvpppbBp#sssvVvsssBB#....",
    "....#bBvVsppppt#lBwbwbwbwBm#pppVvpptbBp#mssvVvsssBB#....",
    "....#bBvVvpptpp#mBwbwbwbwBd#pppVvpppbBp#sssvVssssBB#....",
    "....###vgV######lBwbwbwbwBm####vVv#########vV#######....",
    "....#lllBllllll#mBwwwbwwwBd#lBllllllBlmmmmmBmmmmmmB#....",
    "....#mmmBmmmmmm#dBBBBBBBBBd#mBmmmmmmBmdddddBddddddB#....",
    "....############lmmmmmmmmmmd########################....",
    "....#BllllllBlllmmmmmmmmmmmmdllllBllllmmBmmmmmmBmmm#....",
    "....##########lmmmmmmmmmmmmmmd######################....",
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
// clang-format on

uint8_t texture_prop(PropTexture texture, int x, int y, int width, int height) {
    if (texture == TEXTURE_BARREL) {
        // Nearest neighbor at the local cell center.
        int u = (2 * x + 1) * BARREL_W / (2 * width);
        int v = (2 * y + 1) * BARREL_H / (2 * height);
        return barrel[v][u];
    }
    return GRAIN_BASE + x % 16 + y % 8 * 16;
}
