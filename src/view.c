#include "view.h"

#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>
#include <inttypes.h>
#include <stdlib.h>

enum { TOP = 20, BAR = 28, HEIGHT_PX = TOP + ROOM_H + BAR, BUTTON = 68 };
struct View {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    uint32_t pixels[ROOM_H][ROOM_W], sky[ROOM_H][ROOM_W];
    int tool, button, hover;
    bool stats, in_room;
};

static const uint32_t players[] = {0x72ffdf, 0xff83c5, 0xffed71, 0xa7a3ff, 0xff995b};
static const uint32_t swatch[] = {0, 0xffcc72, 0x61d4ff, 0xc0cce0, 0xeea16a, 0xff8264};
static const char *const tools[] = {"", "1 SAND", "2 WATER", "3 ROCK", "4 WOOD", "5 FIRE"};

static unsigned noise(unsigned x, unsigned y) {
    unsigned v = x * 32531u + y * 9176u;
    v = (v ^ (v >> 13)) * 2654435761u;
    return v ^ (v >> 16);
}

static uint32_t blend(uint32_t a, uint32_t b, int n, int d) {
    uint32_t c = 0;
    for (int i = 0; i < 24; i += 8)
        c |= ((((a >> i) & 255) * (d - n) + ((b >> i) & 255) * n) / d) << i;
    return c;
}

static int ridge(int x, int layer) {
    int k = x / 48;
    int a = noise(k, layer) % 70, b = noise(k + 1, layer) % 70;
    return 155 + layer * 45 + (a * (48 - x % 48) + b * (x % 48)) / 48 + noise(x / 3, layer) % 4;
}

static void backdrop(View *v) {
    const uint32_t hills[] = {0x655479, 0x3e4266, 0x222e50, 0x18213b, 0x11192c};
    for (int x = 0; x < ROOM_W; ++x) {
        for (int y = 0; y < ROOM_H; ++y) {
            uint32_t c = y < 135   ? blend(0x111832, 0x674f7a, y, 135)
                         : y < 210 ? blend(0x674f7a, 0xffac81, y - 135, 75)
                                   : 0xffac81;
            if (y < 136 && noise(x, y) % 367 == 0)
                c = 0xd4c4db;
            int a = x - 429, b = y - 160;
            if (a * a + b * b <= 29 * 29 && !(b > 8 && y % 6 == 0))
                c = 0xffdfa1;
            for (int i = 0; i < 5; ++i)
                if (y >= ridge(x, i))
                    c = hills[i];
            v->sky[y][x] = c;
        }
    }
    for (int x = 8; x < ROOM_W - 8; x += 5 + noise(x, 0) % 10) {
        int base = ridge(x, 3) + 3, h = 15 + noise(x, 1) % 43;
        for (int i = 0; i < h; ++i) {
            int r = (i % 10 + i / 3) / 4;
            for (int a = -r; a <= r; ++a)
                v->sky[base - h + i][x + a] = hills[3];
        }
    }
}

View *view_open(void) {
    View *v = calloc(1, sizeof *v);
    if (!v)
        return NULL;
    if (!SDL_Init(SDL_INIT_VIDEO))
        goto fail;
    v->window = SDL_CreateWindow("Pixelfall", ROOM_W * 2, HEIGHT_PX * 2,
                                 SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!v->window)
        goto fail;
    v->renderer = SDL_CreateRenderer(v->window, "vulkan");
    if (!v->renderer)
        goto fail;
    VkPhysicalDevice device =
        SDL_GetPointerProperty(SDL_GetRendererProperties(v->renderer),
                               SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER, NULL);
    if (!device) {
        SDL_SetError("Missing Vulkan physical device");
        goto fail;
    }
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device, &properties);
    SDL_Log("Vulkan device: %s", properties.deviceName);
    v->texture = SDL_CreateTexture(v->renderer, SDL_PIXELFORMAT_XRGB8888,
                                   SDL_TEXTUREACCESS_STREAMING, ROOM_W, ROOM_H);
    if (!v->texture || !SDL_SetTextureScaleMode(v->texture, SDL_SCALEMODE_NEAREST) ||
        !SDL_SetRenderLogicalPresentation(v->renderer, ROOM_W, HEIGHT_PX,
                                          SDL_LOGICAL_PRESENTATION_LETTERBOX))
        goto fail;
    v->tool = POUR_SAND;
    backdrop(v);
    return v;
fail:
    SDL_Log("View: %s", SDL_GetError());
    view_close(v);
    return NULL;
}

void view_close(View *v) {
    SDL_DestroyTexture(v->texture);
    SDL_DestroyRenderer(v->renderer);
    SDL_DestroyWindow(v->window);
    SDL_Quit();
    free(v);
}

bool view_aiming(const View *v) {
    return v->in_room;
}

static void aim(View *v, Input *in, float x, float y) {
    v->hover =
        y >= TOP + ROOM_H && y < HEIGHT_PX && x >= 0 && x < 5 * BUTTON ? 1 + (int)x / BUTTON : 0;
    v->in_room = x >= 0 && x < ROOM_W && y >= TOP && y < TOP + ROOM_H;
    if (v->in_room) {
        in->x = (int)x;
        in->y = (int)y - TOP;
    } else {
        v->button = 0;
    }
}

bool view_poll(View *v, Input *held, Stamp stamp, void *context, bool *quit) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT ||
            (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) {
            *quit = true;
            break;
        }
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F3)
            v->stats = !v->stats;
        // Resizing or re-entering the window can move a cell beneath a stationary
        // pointer. Refresh the target before processing the next Space press.
        if ((e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
             e.type == SDL_EVENT_WINDOW_MOUSE_ENTER || e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) &&
            SDL_GetMouseFocus() == v->window) {
            float x, y;
            SDL_GetMouseState(&x, &y);
            if (!SDL_RenderCoordinatesFromWindow(v->renderer, x, y, &x, &y))
                goto fail;
            aim(v, held, x, y);
        }
        if ((e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) &&
            !SDL_ConvertEventToRenderCoordinates(v->renderer, &e))
            goto fail;
        if (e.type == SDL_EVENT_MOUSE_MOTION)
            aim(v, held, e.motion.x, e.motion.y);
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST || e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
            v->in_room = false;
            v->hover = v->button = 0;
        }
        if (!stamp)
            continue;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
            SDL_Keycode key = e.key.key;
            if (key >= SDLK_1 && key <= SDLK_5)
                v->tool = key - SDLK_1 + 1;
            if (key == SDLK_SPACE && v->in_room) {
                Input cut = *held;
                cut.tool = CUT;
                if (!stamp(context, cut))
                    return false;
            }
        }
        if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y != 0)
            held->radius = SDL_clamp(held->radius + (e.wheel.y > 0 ? 1 : -1), 1, MAX_RADIUS);
        if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == v->button)
            v->button = 0;
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            aim(v, held, e.button.x, e.button.y);
            if (!v->in_room) {
                if (v->hover && e.button.button == SDL_BUTTON_LEFT)
                    v->tool = v->hover;
                continue;
            }
            if (e.button.button != SDL_BUTTON_LEFT && e.button.button != SDL_BUTTON_RIGHT)
                continue;
            v->button = e.button.button;
            Input tap = *held;
            tap.tool = v->button == SDL_BUTTON_RIGHT ? ERASE : v->tool;
            if (!stamp(context, tap))
                return false;
        }
    }
    held->tool = !v->button ? IDLE : v->button == SDL_BUTTON_RIGHT ? ERASE : v->tool;
    bool brush = stamp && v->in_room;
    if (brush == SDL_CursorVisible() && !(brush ? SDL_HideCursor() : SDL_ShowCursor()))
        goto fail;
    return true;
fail:
    SDL_Log("Pointer update failed: %s", SDL_GetError());
    return false;
}

static uint8_t pixel(const Snapshot *snap, int x, int y) {
    return snap->cells[sim_tile(x, y)][sim_index(x, y)];
}

static uint32_t shade(const View *v, const Snapshot *s, int x, int y) {
    uint8_t c = pixel(s, x, y);
    uint32_t bg = v->sky[y][x];
    if (!c)
        return bg;
    unsigned n = noise(x, y);
    uint8_t above = y ? pixel(s, x, y - 1) : AIR;
    bool surface = above != c;
    switch (c) {
    case ROCK:
        if (surface)
            return 0x98a4b8;
        if (!x || pixel(s, x - 1, y) != c)
            return 0x63728a;
        if ((x + 8 * (y / 7)) % 17 == 0 || y % 7 == 0)
            return 0x253044;
        return (n % 11 == 0 ? 0x515b75 : 0x3d4962);
    case GRAIN: {
        if (above == AIR)
            return 0xffec9d;
        uint32_t sand = (uint32_t[]){0xe89d44, 0xffbb4d, 0xffcc62, 0xf9b459}[n % 4];
        if (above == WATER || (y + 1 < ROOM_H && pixel(s, x, y + 1) == WATER))
            return blend(sand, 0x144a76, 2, 5);
        return sand;
    }
    case WATER:
        // Skip waterline highlights under single-cell air bubbles.
        if (above == AIR && (y < 2 || pixel(s, x, y - 2) != WATER))
            return 0x90faff;
        return blend(bg, (n + s->frame.tick / 4) % 99 == 0 ? 0x59d3ff : 0x118adc, 3, 4);
    case WOOD:
        return surface ? 0xffca80
                       : (x % 14 < 2            ? 0x713640
                          : noise(x / 6, y) % 3 ? 0xae5937
                                                : 0xdd8645);
    case EMBER:
        return 0xff7530;
    default:
        if (c < FIRE) {
            // Steam rising through water catches the light of the pool.
            if (above == WATER && y + 1 < ROOM_H && pixel(s, x, y + 1) == WATER)
                return blend(bg, n % 7 ? 0x2798db : 0x72d7ed, 3, 4);
            return blend(bg, 0xb4b2bf, c, 55);
        }
        return (uint32_t[]){0xff492e, 0xffce53, 0xff7823}[(n + s->frame.tick / 3) % 3];
    }
}

static void color(SDL_Renderer *r, uint32_t rgb) {
    SDL_SetRenderDrawColor(r, rgb >> 16, rgb >> 8, rgb, 255);
}

static void cursor(SDL_Renderer *r, Input in, int slot, bool automated) {
    int radius = in.tool == CUT ? MAX_RADIUS : in.radius;
    if (!radius)
        return;
    int x = in.x, y = in.y + TOP;
    for (int border = 1; border >= 0; --border) {
        color(r, border ? 0x111827 : players[slot]);
        int d = radius + border;
        int b = d;
        for (int a = 0; a <= b; ++a) {
            while (a * a + b * b > d * d)
                --b;
            for (int i = -1; i <= 1; i += 2)
                for (int j = -1; j <= 1; j += 2) {
                    SDL_RenderPoint(r, x + i * a, y + j * b);
                    SDL_RenderPoint(r, x + i * b, y + j * a);
                }
        }
    }
    char label[5] = "AUTO";
    if (!automated)
        SDL_snprintf(label, sizeof label, "P%d", slot + 1);
    int width = automated ? 32 : 16;
    int left = x + radius + 3, top = y - radius - 9;
    if (left + width >= ROOM_W)
        left = x - radius - width - 2;
    if (top < TOP)
        top = y + radius + 2;
    color(r, 0x111827);
    SDL_RenderDebugText(r, left + 1, top + 1, label);
    color(r, players[slot]);
    SDL_RenderDebugText(r, left, top, label);
}

// Short flickering tips above exposed fire are cosmetic. Never obscure material.
static void flames(View *v, const Snapshot *s, int x, int y) {
    unsigned t = s->frame.tick / 5;
    unsigned flicker = noise(x / 9, t);
    int center = 3 + flicker % 3;
    int peak = 7 + (flicker >> 8) % 10;
    int h = 3 + peak * (5 - abs(x % 9 - center)) / 5 + noise(x, t) % 3;
    for (int i = 1; i <= h && i <= y; ++i) {
        if (pixel(s, x, y - i) != AIR)
            break;
        uint32_t hot = blend(0xffed75, 0xff4227, i, h);
        v->pixels[y - i][x] = blend(hot, v->sky[y - i][x], i, h * 2);
    }
}

bool view_draw(View *v, const Snapshot *s, Input in, const Stats *stats) {
    SDL_Renderer *r = v->renderer;
    for (int y = 0; y < ROOM_H; ++y)
        for (int x = 0; x < ROOM_W; ++x) {
            v->pixels[y][x] = shade(v, s, x, y);
            if (pixel(s, x, y) >= FIRE)
                flames(v, s, x, y);
        }
    color(r, 0x0e1425);
    SDL_FRect room = {0, TOP, ROOM_W, ROOM_H};
    if (!SDL_UpdateTexture(v->texture, NULL, v->pixels, sizeof v->pixels[0]) ||
        !SDL_RenderClear(r) || !SDL_RenderTexture(r, v->texture, NULL, &room))
        return false;
    SDL_SetRenderClipRect(r, &(SDL_Rect){0, TOP, ROOM_W, ROOM_H});
    for (int i = 0; i < PLAYERS; ++i) {
        Input sample = s->frame.slots[i];
        if (i != stats->slot)
            cursor(r, sample, i, false);
        else if (stats->demo && in.tool == IDLE && sample.tool != IDLE && !sample.action)
            cursor(r, sample, i, true);
    }
    // Keep the local outline visible when two players aim at the same cell.
    if (stats->slot >= 0 && v->in_room)
        cursor(r, in, stats->slot, false);
    SDL_SetRenderClipRect(r, NULL);
    color(r, 0x72ffdf);
    SDL_RenderDebugText(r, 8, 6, "PIXELFALL");
    color(r, 0xc2cae0);
    SDL_RenderDebugTextFormat(r, 99, 6, "%s%s   TICK %" PRIu64, stats->mode,
                              stats->demo ? " DEMO" : "", s->frame.tick);
    if (stats->slot >= 0) {
        color(r, players[stats->slot]);
        const char *tool = in.tool == ERASE ? "ERASE" : tools[v->tool] + 2;
        SDL_RenderDebugTextFormat(r, 360, 6, "P%d  %s  R%d", stats->slot + 1, tool, in.radius);
    }
    color(r, stats->waiting ? 0xffc662 : 0x99abc9);
    SDL_RenderDebugText(r, 526, 6, stats->waiting ? "WAITING..." : "F3  METRICS");
    int bar = TOP + ROOM_H;
    for (int i = 1; stats->slot >= 0 && i <= 5; ++i) {
        int left = (i - 1) * BUTTON;
        bool selected = i == v->tool && in.tool != ERASE;
        color(r, selected ? swatch[i] : i == v->hover ? 0x324363 : 0x1b253d);
        SDL_RenderFillRect(r, &(SDL_FRect){left + 3, bar + 4, BUTTON - 4, 20});
        color(r, selected ? 0x10162c : swatch[i]);
        SDL_RenderDebugText(r, left + 8, bar + 10, tools[i]);
    }
    color(r, 0xbccbe2);
    if (stats->slot >= 0) {
        SDL_RenderDebugText(r, 349, bar + 10, "RMB ERASE   SPACE CUT   WHEEL SIZE");
    } else {
        SDL_RenderDebugText(r, 8, bar + 10, stats->waiting ? "CONNECTING..." : "READ ONLY");
        SDL_RenderDebugText(r, 566, bar + 10, "ESC EXIT");
    }
    if (v->stats) {
        color(r, 0x10162c);
        SDL_RenderFillRect(r, &(SDL_FRect){4, 23, 632, 29});
        color(r, 0xeaf1ff);
        SDL_RenderDebugTextFormat(
            r, 8, 27, "HOST %" PRIu64 "  VERIFIED %" PRIu64 "  VIEW %" PRIu64 "  HASH %016" PRIx64,
            stats->latest, stats->verified, s->frame.tick, stats->digest);
        SDL_RenderDebugTextFormat(
            r, 8, 40, "ACTIVE %d  STEP %u us  RTT %u ms  MISSED %" PRIu64 "  TX %" PRIu64 " B/s",
            stats->active, stats->step_us, stats->rtt, stats->misses, stats->bytes_sec);
    }
    return SDL_RenderPresent(r);
}
