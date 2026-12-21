#include "view.h"
#include "log.h"
#include "minimap.h"
#include "motion.h"
#include "player.h"
#include "rigid.h"
#include "texture.h"

#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>
#include <inttypes.h>
#include <stdlib.h>

enum {
    TOP = HUD_TOP,
    UNDERGROUND = SURFACE_Y + STATION_H,
    SKY_TOP = SURFACE_Y / 2,
    NAV_SPACE = 118,
    SHORTCUTS = 9,
    NAV_W = 20,
    NAV_H = 12,
    MAP_PAD = 4,
    MARKER_STEP = 6, // Five pixels of suit color and a one-pixel separator.
    MAP_TOP = TOP + 6,
    ARROW_EMBERS = 4096,
    ARROW_EMBER_MAX_MS = 220
};
static const uint32_t players[] = {0x72ffdf, 0xff83c5, 0xffed71, 0xa7a3ff, 0xff995b};
typedef struct {
    Tool action;
    const char *label;
    uint32_t color;
} PaletteItem;

static const PaletteItem defaults[] = {
    {POUR_SAND, "SAND", 0xffcc72},  {POUR_WATER, "WATER", 0x61d4ff},
    {BUILD_ROCK, "ROCK", 0xc0cce0}, {BUILD_WOOD, "WOOD", 0xeea16a},
    {IGNITE, "FIRE", 0xff8264},     {POUR_OIL, "OIL", 0xd6cf69},
    {GRAB, "GRAB", 0x7ce7d6},       {SPRAY, "SPRAY", 0xff83c5},
    {PAINT, "PAINT", BRUSH_RGB},    {POUR_BLOOD, "BLOOD", 0xf34a61},
};
enum { TOOL_CAPACITY = SDL_arraysize(defaults) + TOOL_LAST_CUSTOM - TOOL_FIRST_CUSTOM + 1 };

typedef struct {
    SDL_FRect bounds;
    size_t page;
} ToolButton;

typedef struct {
    int64_t x, y;
    uint64_t born;
    uint32_t noise;
} ArrowEmber;

typedef struct {
    int tile, offset;
} SkyColumn;

typedef struct {
    int tile, offset, fade;
    uint32_t tint;
} SkyRow;

struct View {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture, *map_texture;
    Minimap map;
    const TextureCatalog *textures;
    TextureSet *wanted;
    Viewport requested, size; // Desired crop and the one available for presentation.
    int bar_top, palette_width;
    SDL_FRect previous_page, next_page, minimap_panel;
    // Rounding the height to whole cells costs at most half a row.
    uint32_t image[VIEW_AREA + VIEW_MAX_W / 2], sky_tint[SKY_H];
    uint32_t *pixels[VIEW_MAX_H];
    StreamManifest manifest;
    bool received_manifest;
    PaletteItem palette[TOOL_CAPACITY];
    size_t tool_count;
    ToolButton tool_buttons[TOOL_CAPACITY];
    size_t page_starts[TOOL_CAPACITY + 1]; // Includes the final exclusive end.
    size_t tool, page, page_count;
    int button;
    Origin origin; // Signed world coordinates of local cell (0, 0).
    Camera camera; // Origin of the last presented frame.
    Motion motion;
    ArrowEmber embers[ARROW_EMBERS];
    size_t ember_count, ember_next;
    uint64_t ember_tick;
    SkyColumn sky_columns[VIEW_MAX_W];
    SkyRow sky_rows[VIEW_MAX_H];
    const uint8_t *sky_tiles[SKY_TILES];
    SDL_FPoint pointer;
    Tool held_tool;
    bool paint_moved;
    bool stats, hide_map, map_visible, in_room, shift, ctrl;
};

// The action key is stable across the host and clients even for sparse
// bindings. Keyboard cycling and paging use the compact display order.
static void build_palette(View *v) {
    v->tool_count = 0;
    // Positions are one-based. Ties follow the host's numeric tool keys.
    size_t builtin = 0;
    bool placed[TOOL_LAST_CUSTOM + 1] = {0};
    for (size_t position = 1; position <= TOOL_CAPACITY; ++position) {
        int chosen = 0;
        for (int key = TOOL_FIRST_CUSTOM; key <= TOOL_LAST_CUSTOM; ++key) {
            const StreamTool *tool = &v->manifest.tools[key];
            if (!tool->count || placed[key])
                continue;
            if (builtin < SDL_arraysize(defaults) && (!tool->position || tool->position > position))
                continue;
            if (!chosen ||
                (tool->position && (!v->manifest.tools[chosen].position ||
                                    tool->position < v->manifest.tools[chosen].position)))
                chosen = key;
        }
        if (chosen) {
            const StreamTool *tool = &v->manifest.tools[chosen];
            v->palette[v->tool_count++] = (PaletteItem){chosen, tool->label, tool->color};
            placed[chosen] = true;
        } else if (builtin < SDL_arraysize(defaults))
            v->palette[v->tool_count++] = defaults[builtin++];
        else
            break;
    }
}

static const char *tool_label(const View *v, size_t index, bool shift) {
    const PaletteItem *item = &v->palette[index];
    int alternate = v->manifest.tools[item->action].alternate;
    return shift && alternate ? v->manifest.tools[alternate].label : item->label;
}

static void layout_hud(View *v) {
    v->bar_top = TOP + v->size.height;
    v->palette_width = v->size.width - NAV_SPACE;
    v->previous_page = (SDL_FRect){v->palette_width + 2, v->bar_top + 3, NAV_W, NAV_H};
    v->next_page = (SDL_FRect){v->size.width - NAV_W - 6, v->bar_top + 3, NAV_W, NAV_H};
    v->minimap_panel = (SDL_FRect){v->size.width - MAP_W - 2 * MAP_PAD - 6, MAP_TOP,
                                   MAP_W + 2 * MAP_PAD, MAP_H + 2 * MAP_PAD};
    int left = 0;
    size_t page = 0;
    v->page_starts[page] = 0;
    for (size_t i = 0; i < v->tool_count; ++i) {
        // Reserve both labels so Shift never moves the buttons.
        size_t length = SDL_strlen(v->palette[i].label);
        length = SDL_max(length, SDL_strlen(tool_label(v, i, true)));
        if (i < SHORTCUTS)
            length += 2;
        int width = (int)length * 8 + 10;
        if (left + width > v->palette_width) {
            v->page_starts[++page] = i;
            left = 0;
        }
        v->tool_buttons[i] = (ToolButton){{left + 1, v->bar_top + 4, width - 2, 20}, page};
        left += width;
    }
    v->page_count = page + 1;
    v->page = v->tool_buttons[v->tool].page;
    v->page_starts[v->page_count] = v->tool_count;
}

static void turn_page(View *v, bool forward) {
    if (forward) {
        if (v->page + 1 < v->page_count)
            ++v->page;
    } else if (v->page > 0) {
        --v->page;
    }
}

static void select_tool(View *v, size_t tool) {
    v->tool = tool;
    v->page = v->tool_buttons[tool].page;
    if (v->button == SDL_BUTTON_LEFT && v->held_tool != DRAG)
        v->button = 0;
}

static void palette_click(View *v) {
    size_t end = v->page_starts[v->page + 1];
    for (size_t i = v->page_starts[v->page]; i < end; ++i) {
        if (SDL_PointInRectFloat(&v->pointer, &v->tool_buttons[i].bounds)) {
            select_tool(v, i);
            return;
        }
    }
    if (SDL_PointInRectFloat(&v->pointer, &v->previous_page))
        turn_page(v, false);
    else if (SDL_PointInRectFloat(&v->pointer, &v->next_page))
        turn_page(v, true);
}

static uint32_t blend(uint32_t a, uint32_t b, int n, int d) {
    uint32_t c = 0;
    for (int i = 0; i < 24; i += 8)
        c |= ((((a >> i) & 255) * (d - n) + ((b >> i) & 255) * n) / d) << i;
    return c;
}

// C gives a negative remainder for negative coordinates.
static int pattern_index(int x, int period) {
    int index = x % period;
    return index < 0 ? index + period : index;
}

// Base sky shading remains visible behind transparent or pending art.
static uint32_t sky_color(int y) {
    return y < 0     ? blend(0x090d23, 0x111832, SDL_max(y + SKY_TOP, 0), SKY_TOP)
           : y < 135 ? blend(0x111832, 0x674f7a, y, 135)
           : y < 210 ? blend(0x674f7a, 0xffac81, y - 135, 75)
                     : 0xffac81;
}

// Resolve wrapping and the underground fade once per screen column or row.
// Refresh borrowed pixels even when the confirmed tick hasn't changed.
static void prepare_sky(View *v, bool station) {
    for (int i = 0; i < SKY_TILES; ++i) {
        const Texture *tile = texture_get(v->textures, v->manifest.bindings[TEXTURE_SKY + i]);
        v->sky_tiles[i] =
            tile && tile->width == SKY_TILE && tile->height == SKY_TILE ? tile->pixels : NULL;
    }
    int64_t top = (int64_t)v->origin.y + v->camera.top;
    // Parallax follows camera motion only. A resize crops around the same sky pixel.
    Camera offset = v->motion.offset;
    int sky_top = SKY_ORIGIN - SKY_TOP +
                  (station ? SKY_TOP : (top - offset.top) / v->manifest.presentation.parallax_y) +
                  offset.top;
    int64_t x0 = (int64_t)v->origin.x + v->camera.left - offset.left;
    int left = pattern_index(x0 / v->manifest.presentation.parallax_x + offset.left, SKY_W);
    for (int x = 0; x < v->size.width; ++x) {
        int col = (left + x) % SKY_W;
        v->sky_columns[x] = (SkyColumn){col / SKY_TILE, col % SKY_TILE};
    }
    for (int y = 0; y < v->size.height; ++y) {
        int row = SDL_min(sky_top + y, SKY_H - 1);
        uint32_t tint = v->sky_tint[SDL_max(row, 0)];
        if (row < 0)
            row = pattern_index(row, SKY_TILE);
        int fade = SDL_clamp(top + y - (UNDERGROUND - TILE), 0, TILE);
        v->sky_rows[y] = (SkyRow){row / SKY_TILE * SKY_COLS, row % SKY_TILE * SKY_TILE, fade, tint};
    }
}

static uint32_t sky(const View *v, int x, int y) {
    const SkyRow *row = &v->sky_rows[y - v->camera.top];
    if (row->fade == TILE)
        return 0x090d20;
    SkyColumn col = v->sky_columns[x - v->camera.left];
    uint32_t c = row->tint;
    int index = row->tile + col.tile;
    const uint8_t *tile = v->sky_tiles[index];
    if (tile) {
        uint8_t ink = tile[row->offset + col.offset];
        if (ink)
            c = texture_color(ink);
    } else if (v->wanted) {
        texture_mark(v->wanted, v->manifest.bindings[TEXTURE_SKY + index]);
    }
    return row->fade ? blend(c, 0x090d20, row->fade, TILE) : c;
}

int view_width(const View *v) {
    return v->requested.width;
}

static bool resize(View *v, Viewport size) {
    if (size.width == v->size.width)
        return true;
    if (!SDL_SetRenderLogicalPresentation(v->renderer, size.width, TOP + size.height + HUD_BOTTOM,
                                          SDL_LOGICAL_PRESENTATION_LETTERBOX))
        return false;
    v->size = size;
    for (int y = 0; y < size.height; ++y)
        v->pixels[y] = v->image + y * size.width;
    layout_hud(v);
    // A confirmed stream resize can arrive well after the SDL window event.
    if (SDL_GetMouseFocus() == v->window) {
        float x, y;
        SDL_GetMouseState(&x, &y);
        if (!SDL_RenderCoordinatesFromWindow(v->renderer, x, y, &v->pointer.x, &v->pointer.y))
            return false;
    }
    return true;
}

View *view_open(const char *title, const TextureCatalog *textures, TextureSet *wanted) {
    View *v = calloc(1, sizeof *v);
    if (!v)
        return NULL;
    v->textures = textures;
    v->wanted = wanted;
    stream_manifest(&v->manifest, textures);
    build_palette(v);
    if (!SDL_Init(SDL_INIT_VIDEO))
        goto fail;
    v->window = SDL_CreateWindow(title, VIEW_W * 2, (TOP + VIEW_H + HUD_BOTTOM) * 2,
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
    log_write(LOG_INFO, "Vulkan device: %s", properties.deviceName);
    // Allocate once and stream only the active subrectangle on each draw.
    v->texture = SDL_CreateTexture(v->renderer, SDL_PIXELFORMAT_XRGB8888,
                                   SDL_TEXTUREACCESS_STREAMING, VIEW_MAX_W, VIEW_MAX_H);
    if (!v->texture || !SDL_SetTextureScaleMode(v->texture, SDL_SCALEMODE_NEAREST))
        goto fail;
    v->map_texture = SDL_CreateTexture(v->renderer, SDL_PIXELFORMAT_XRGB8888,
                                       SDL_TEXTUREACCESS_STREAMING, MAP_W, MAP_H);
    int width, height;
    if (!v->map_texture || !SDL_SetTextureScaleMode(v->map_texture, SDL_SCALEMODE_NEAREST) ||
        !SDL_GetRenderOutputSize(v->renderer, &width, &height))
        goto fail;
    v->camera.top = SURFACE_Y;
    v->pointer = (SDL_FPoint){-1, -1};
    v->requested = motion_viewport(width, height);
    if (!resize(v, v->requested))
        goto fail;
    for (int row = 0; row < SKY_H; ++row)
        v->sky_tint[row] = sky_color(row - SKY_ORIGIN);
    return v;
fail:
    log_write(LOG_ERROR, "View: %s", SDL_GetError());
    view_close(v);
    return NULL;
}

const char *view_set_title(void *context, const char *title) {
    View *v = context;
    return SDL_SetWindowTitle(v->window, title) ? NULL : SDL_GetError();
}

void view_close(View *v) {
    minimap_close(&v->map);
    SDL_DestroyTexture(v->map_texture);
    SDL_DestroyTexture(v->texture);
    SDL_DestroyRenderer(v->renderer);
    SDL_DestroyWindow(v->window);
    SDL_Quit();
    free(v);
}

static bool in_world(int x, int y) {
    return (unsigned)x < ROOM_W && (unsigned)y < ROOM_H;
}

static bool in_view(const View *v, int x, int y) {
    return x >= 0 && x < v->size.width && y >= 0 && y < v->size.height;
}

static bool dragging(const View *v) {
    return v->button && v->held_tool == DRAG;
}

static bool pointer_target(const View *v, Input *in) {
    float x = v->pointer.x, y = v->pointer.y;
    float world_x = v->camera.left + x, world_y = v->camera.top + (y - TOP);
    bool in_room = x >= 0 && x < v->size.width && y >= TOP && y < v->bar_top && world_x >= 0 &&
                   world_x < ROOM_W && world_y >= 0 && world_y < ROOM_H &&
                   !(v->map_visible && SDL_PointInRectFloat(&v->pointer, &v->minimap_panel));
    if (in_room || dragging(v)) {
        in->x = v->origin.x + (int)SDL_clamp(world_x, 0, ROOM_W - 1);
        in->y = v->origin.y + (int)SDL_clamp(world_y, 0, ROOM_H - 1);
    }
    return in_room;
}

static void aim(View *v, Input *in, float x, float y) {
    v->pointer = (SDL_FPoint){x, y};
    Input previous = *in;
    v->in_room = pointer_target(v, in);
    if (v->in_room && v->button == SDL_BUTTON_LEFT && v->held_tool == PAINT &&
        (in->x != previous.x || in->y != previous.y))
        v->paint_moved = true;
}

// A fast drag may finish between held samples. Even on cancellation, queue
// the last point inside the room before another event can move the cursor.
static bool finish_paint(View *v, Input in, Stamp stamp, void *context) {
    if (!v->paint_moved)
        return true;
    v->paint_moved = false;
    in.tool = PAINT_END;
    in.controls = v->in_room ? 0 : HIDE_CURSOR;
    return stamp(context, in);
}

static bool stop_outside(View *v, Input in, Stamp stamp, void *context) {
    if (v->in_room || !v->button || dragging(v))
        return true;
    v->button = 0;
    return finish_paint(v, in, stamp, context);
}

static Tool selected(const View *v) {
    Tool tool = v->palette[v->tool].action;
    int alternate = v->manifest.tools[tool].alternate;
    return v->shift && alternate ? (Tool)alternate : tool;
}

bool view_holding(const View *v) {
    return v->button != 0;
}

bool view_poll(View *v, Input *held, Stamp stamp, void *context, bool *quit) {
    // A release can arrive while edits are suspended for a checkpoint.
    // Require a fresh press before resuming a brush or drag.
    if (!stamp) {
        v->button = 0;
        v->paint_moved = false;
    }
    // A stationary pointer also moves through the world while scrolling.
    // Stamps queued by earlier polls already have their world coordinates.
    aim(v, held, v->pointer.x, v->pointer.y);
    if (!stop_outside(v, *held, stamp, context))
        return false;
    SDL_Event e;
    while (!*quit && SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT ||
            (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) {
            *quit = true;
            break;
        }
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F3)
            v->stats = !v->stats;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_M)
            v->hide_map = !v->hide_map;
        if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && e.window.data1 > 0 &&
            e.window.data2 > 0)
            v->requested = motion_viewport(e.window.data1, e.window.data2);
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
        if ((e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
             e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_MOUSE_WHEEL) &&
            !SDL_ConvertEventToRenderCoordinates(v->renderer, &e))
            goto fail;
        if (e.type == SDL_EVENT_MOUSE_MOTION)
            aim(v, held, e.motion.x, e.motion.y);
        if (e.type == SDL_EVENT_MOUSE_WHEEL)
            aim(v, held, e.wheel.mouse_x, e.wheel.mouse_y);
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP)
            aim(v, held, e.button.x, e.button.y);
        // SDL's automatic mouse capture delivers motion and release outside the window.
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
            (e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE && !dragging(v))) {
            v->in_room = false;
            v->pointer = (SDL_FPoint){-1, -1};
        }
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            v->button = 0;
            if (!finish_paint(v, *held, stamp, context))
                return false;
        }
        if (!stop_outside(v, *held, stamp, context))
            return false;
        if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP ||
            e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
            SDL_Keymod mods =
                e.type == SDL_EVENT_WINDOW_FOCUS_GAINED ? SDL_GetModState() : e.key.mod;
            v->shift = (mods & SDL_KMOD_SHIFT) != 0;
            v->ctrl = (mods & SDL_KMOD_CTRL) != 0;
        }
        if (!stamp)
            continue;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
            SDL_Keycode key = e.key.key;
            bool shortcut = key >= SDLK_1 && key - SDLK_1 < SHORTCUTS;
            if ((shortcut || e.key.scancode == SDL_SCANCODE_TAB) &&
                !finish_paint(v, *held, stamp, context))
                return false;
            if (shortcut) {
                select_tool(v, key - SDLK_1);
                continue;
            }
            if (e.key.scancode == SDL_SCANCODE_TAB) {
                size_t next = v->shift ? (v->tool == 0 ? v->tool_count - 1 : v->tool - 1)
                                       : (v->tool + 1) % v->tool_count;
                select_tool(v, next);
                continue;
            }
            // Keep one physical layout for both held movement and actions.
            Input action = *held;
            switch (e.key.scancode) {
            case SDL_SCANCODE_SPACE:
                if (!v->in_room)
                    continue;
                action.tool = CUT;
                break;
            case SDL_SCANCODE_W:
                action.tool = JUMP;
                break;
            case SDL_SCANCODE_E:
                action.tool = DIG;
                break;
            case SDL_SCANCODE_Q:
                action.tool = KICK;
                break;
            case SDL_SCANCODE_G:
                if (!v->in_room)
                    continue;
                action.tool = v->shift ? SHOOT_FIRE_ARROW : SHOOT_ARROW;
                break;
            case SDL_SCANCODE_F:
                action.tool = TOGGLE_FLIGHT;
                break;
            case SDL_SCANCODE_R:
                action.tool = RETURN_TO_SPAWN;
                break;
            default:
                continue;
            }
            action.controls = v->in_room ? 0 : HIDE_CURSOR;
            if (!stamp(context, action))
                return false;
        }
        if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y != 0) {
            if (v->pointer.x >= 0 && v->pointer.x < v->size.width && v->pointer.y >= v->bar_top &&
                v->pointer.y < (v->bar_top + HUD_BOTTOM))
                turn_page(v, e.wheel.y < 0);
            else {
                Tool tool = v->button == SDL_BUTTON_RIGHT ? ERASE : selected(v);
                int variants = v->manifest.tools[tool].count;
                // Start from the displayed variant, even if another brush
                // left the shared radius above this tool's largest size.
                if (tool != SPRAY && variants != 1) {
                    int limit = variants ? variants : MAX_RADIUS;
                    if (e.wheel.y < 0)
                        held->radius = SDL_max(1, SDL_min(held->radius, limit) - 1);
                    else if (held->radius < limit)
                        ++held->radius;
                }
            }
        }
        if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == v->button) {
            if (!finish_paint(v, *held, stamp, context))
                return false;
            if (dragging(v)) {
                Input release = *held;
                release.tool = TOSS;
                release.controls = v->in_room ? 0 : HIDE_CURSOR;
                if (!stamp(context, release))
                    return false;
            }
            v->button = 0;
        }
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !dragging(v)) {
            if (!v->in_room) {
                if (e.button.button == SDL_BUTTON_LEFT)
                    palette_click(v);
                continue;
            }
            if (e.button.button != SDL_BUTTON_LEFT && e.button.button != SDL_BUTTON_RIGHT &&
                e.button.button != SDL_BUTTON_MIDDLE)
                continue;
            if (!finish_paint(v, *held, stamp, context))
                return false;
            v->button = e.button.button;
            Input tap = *held;
            tap.tool = v->button == SDL_BUTTON_RIGHT    ? ERASE
                       : v->button == SDL_BUTTON_MIDDLE ? GRAB
                                                        : selected(v);
            tap.controls = v->ctrl && frame_places_prop(tap.tool) &&
                                   v->manifest.tools[tap.tool].allow_background
                               ? BACKGROUND_PROP
                               : 0;
            bool single = frame_places_prop(tap.tool) || tap.tool == SPRAY;
            v->held_tool = tap.tool == GRAB ? DRAG : single ? IDLE : tap.tool;
            if (!stamp(context, tap))
                return false;
        }
    }
    if (*quit) {
        if (!finish_paint(v, *held, stamp, context))
            return false;
        v->button = 0;
    }
    const bool *keys = SDL_GetKeyboardState(NULL);
    held->controls = v->in_room ? 0 : HIDE_CURSOR;
    if (stamp && keys[SDL_SCANCODE_A] != keys[SDL_SCANCODE_D])
        held->controls |= keys[SDL_SCANCODE_A] ? WALK_LEFT : WALK_RIGHT;
    if (stamp && keys[SDL_SCANCODE_W] != keys[SDL_SCANCODE_S])
        held->controls |= keys[SDL_SCANCODE_W] ? MOVE_UP : MOVE_DOWN;
    held->tool = v->button ? v->held_tool : IDLE;
    bool brush = stamp && v->in_room;
    if (brush == SDL_CursorVisible() && !(brush ? SDL_HideCursor() : SDL_ShowCursor()))
        goto fail;
    return true;
fail:
    log_write(LOG_ERROR, "Pointer update failed: %s", SDL_GetError());
    return false;
}

// Derive each effect once per picture, outside the pixel loops.
typedef struct {
    uint64_t embers, wood, material, sparks, flicker, tips;
} ViewSeeds;

static ViewSeeds view_seeds(uint64_t view, uint64_t tick) {
    return (ViewSeeds){
        .embers = seed_word(seed_word(view, 1), tick),
        .wood = seed_word(view, 2),
        .material = seed_word(view, 3),
        .sparks = seed_word(view, 4),
        .flicker = seed_word(view, 5),
        .tips = seed_word(view, 6),
    };
}

// The renderer borrows either a full delayed snapshot or a bounded tile
// cache. Keep all shading, picking and brush tests on the same source.
typedef struct {
    ViewSeeds seeds;
    const Snapshot *full;
    const StreamView *local;
    const StreamPreview *preview;
    Frame frame;
    const Player *players;
    const KickPose *kicks;
    const GripPose *grips;
} Picture;

typedef struct {
    Texel texel;
    uint8_t material;
    bool pickable : 1, airborne : 1, foreground : 1, background : 1;
} Pixel;

static inline const StreamTile *live_tile(const StreamView *view, int x, int y) {
    if (!stream_contains(view->state.live, x / TILE, y / TILE))
        return NULL;
    return &view->tiles[stream_index(x / TILE, y / TILE)];
}

static inline Pixel sample(const Picture *s, int x, int y) {
    int index = sim_index(x, y);
    if (s->local) {
        const StreamTile *t = live_tile(s->local, x, y);
        if (!t)
            return (Pixel){.material = ROCK};
        uint64_t bit = UINT64_C(1) << (x % TILE);
        int row = y % TILE;
        return (Pixel){stream_texel(t, index), t->cells[index],          t->pickable[row] & bit,
                       t->airborne[row] & bit, t->foreground[row] & bit, t->background[row] & bit};
    }
    const RigidOverlay *o = &s->full->overlay;
    int t = sim_tile(x, y);
    return (Pixel){art_read(&o->texel, t)[index],     s->full->cells[t][index],
                   rigid_marked(o->pickable, x, y),   rigid_marked(o->airborne, x, y),
                   rigid_marked(o->foreground, x, y), rigid_marked(o->background, x, y)};
}

// Neighbor shading only needs the material. Skip the art and four hit masks.
static uint8_t pixel(const Picture *s, int x, int y) {
    if (s->local) {
        const StreamTile *t = live_tile(s->local, x, y);
        return t ? t->cells[sim_index(x, y)] : ROCK;
    }
    return s->full->cells[sim_tile(x, y)][sim_index(x, y)];
}

// Use the displayed flame and nearby arrowhead to scatter sparks behind it.
static void emit_arrow_ember(View *v, const Picture *s, int x, int y, uint64_t now) {
    int dx = 0, dy = 0, nearest = 9;
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) {
            int distance = i * i + j * j;
            if (distance < nearest && in_world(x + i, y + j) &&
                sample(s, x + i, y + j).texel == ARROW_POINT) {
                dx = i;
                dy = j;
                nearest = distance;
            }
        }
    int64_t wx = (int64_t)v->origin.x + x, wy = (int64_t)v->origin.y + y;
    uint32_t noise = seed_xy(s->seeds.embers, wx, wy);
    float setback = (2 + noise % 9) / SDL_sqrtf(nearest);
    v->embers[v->ember_next] = (ArrowEmber){wx - (int)SDL_roundf(dx * setback),
                                            wy - (int)SDL_roundf(dy * setback), now, noise};
    v->ember_next = (v->ember_next + 1) % ARROW_EMBERS;
    if (v->ember_count < ARROW_EMBERS)
        ++v->ember_count;
}

static void draw_arrow_embers(View *v, const Picture *s, uint64_t now) {
    // The ring is in birth order, so expired shots need no further rendering work.
    while (v->ember_count) {
        size_t first = (v->ember_next + ARROW_EMBERS - v->ember_count) % ARROW_EMBERS;
        if (now - v->embers[first].born < ARROW_EMBER_MAX_MS)
            break;
        --v->ember_count;
    }
    for (size_t i = 0; i < v->ember_count; ++i) {
        size_t index = (v->ember_next + ARROW_EMBERS - v->ember_count + i) % ARROW_EMBERS;
        const ArrowEmber *e = &v->embers[index];
        uint64_t age_ms = now - e->born;
        int life = 125 + (e->noise >> 8) % (ARROW_EMBER_MAX_MS - 125);
        if (age_ms >= (unsigned)life)
            continue;
        int age = (int)age_ms;
        int drift = (int)((e->noise >> 16) % 11) - 5;
        int lift = 3 + (e->noise >> 24) % 7;
        int64_t x = e->x - v->origin.x + age * drift / life;
        int64_t y = e->y - v->origin.y - age * lift / life;
        if (x < 0 || x >= ROOM_W || y < 0 || y >= ROOM_H)
            continue;
        int u = (int)x - v->camera.left, j = (int)y - v->camera.top;
        if (!in_view(v, u, j))
            continue;
        Pixel cell = sample(s, (int)x, (int)y);
        if (sim_is_solid(cell.material) ||
            (cell.texel >= ARROW_FEATHER && cell.texel <= ARROW_LAST_INK))
            continue;
        uint32_t spark = blend(0xffea91, 0xff4921, age, life);
        v->pixels[j][u] = blend(v->pixels[j][u], spark, life - age, life);
    }
}

static int pattern_group(int x, int period) {
    return x / period - (x % period < 0);
}

static uint32_t wood_color(uint64_t seed, uint8_t texel, bool surface, int x, int y) {
    if (texel)
        return texture_color(surface && texel >= GRAIN_EDGE && texel <= GRAIN_GOLD ? GRAIN_LIGHT
                                                                                   : texel);
    if (surface)
        return 0xffca80;
    return pattern_index(x, 14) < 2                    ? 0x713640
           : seed_xy(seed, pattern_group(x, 6), y) % 3 ? 0xae5937
                                                       : 0xdd8645;
}

static uint32_t fire_color(const Picture *s, unsigned n) {
    return (uint32_t[]){0xff492e, 0xffce53, 0xff7823}[(n + s->frame.tick / 3) % 3];
}

static uint8_t picture_ink(const View *v, const Picture *s, Texel ref) {
    const SkinCache *skins = s->local ? &s->local->skins : &s->full->overlay.skins;
    return skin_resolve(skins, v->textures, ref);
}

static uint32_t rock_color(int x, int y, unsigned noise, bool surface, bool edge) {
    if (surface)
        return 0x98a4b8;
    if (edge)
        return 0x63728a;
    if (((int64_t)x + 8LL * pattern_group(y, 7)) % 17 == 0 || y % 7 == 0)
        return 0x253044;
    return noise % 11 == 0 ? 0x515b75 : 0x3d4962;
}

static uint32_t background_prop(const View *v, const Picture *s, int x, int y, Texel ref) {
    // Only a zero *reference* denotes burning background wood. A cache
    // miss still has its original surface, including under liquid.
    uint8_t texel = picture_ink(v, s, ref);
    Pixel above = y ? sample(s, x, y - 1) : (Pixel){0};
    bool surface = !above.background || !above.texel;
    int wx = v->origin.x + x, wy = v->origin.y + y;
    uint32_t rgb;
    if (!ref)
        rgb = fire_color(s, seed_xy(s->seeds.material, wx, wy));
    else if (ref == BARE_ROCK_INK)
        rgb = rock_color(wx, wy, seed_xy(s->seeds.material, wx, wy), surface,
                         !x || !sample(s, x - 1, y).background);
    else
        rgb = wood_color(s->seeds.wood, texel, surface, wx, wy);
    return blend(rgb, 0x10162c, 1, 3);
}

static uint32_t shade(const View *v, const Picture *s, int x, int y, Pixel cell) {
    uint8_t c = cell.material;
    // Transient inks are always inline. Resolve images only on visible surfaces.
    if ((cell.texel >= ARROW_FEATHER && cell.texel <= ARROW_LAST_INK) ||
        (cell.texel & ~UINT8_MAX) == OVERLAY_INK)
        return texture_color(cell.texel);
    if (!c)
        return cell.background ? background_prop(v, s, x, y, cell.texel) : sky(v, x, y);
    int wx = v->origin.x + x, wy = v->origin.y + y;
    unsigned n = seed_xy(s->seeds.material, wx, wy);
    uint8_t above = y ? pixel(s, x, y - 1) : AIR;
    bool surface = above != c;
    switch (c) {
    case ROCK: {
        uint8_t wall = picture_ink(v, s, cell.texel);
        if (wall == LOADING_INK) {
            if (!(x % TILE) || !(y % TILE))
                return 0x425475;
            return (x + y) % 16 < 4 ? 0x293854 : 0x1d2941;
        }
        if (wall)
            return texture_color(wall);
        return rock_color(wx, wy, n, surface, !x || pixel(s, x - 1, y) != c);
    }
    case GRAIN: {
        if (above == AIR)
            return 0xffec9d;
        uint32_t sand = (uint32_t[]){0xe89d44, 0xffbb4d, 0xffcc62, 0xf9b459}[n % 4];
        if (sim_is_water(above) || (y + 1 < ROOM_H && sim_is_water(pixel(s, x, y + 1))))
            return blend(sand, 0x144a76, 2, 5);
        return sand;
    }
    case BLOOD: {
        if (cell.airborne)
            return 0xff3045;
        uint32_t blood = above == AIR ? 0xf32542 : n % 7 ? 0xab092c : 0xc10f34;
        if (cell.background)
            return blend(background_prop(v, s, x, y, cell.texel), blood, 2, 3);
        return blood;
    }
    case WATER: {
        // Skip waterline highlights under single-cell air bubbles.
        bool waterline = above == AIR && (y < 2 || !sim_is_water(pixel(s, x, y - 2)));
        uint32_t water = (n + s->frame.tick / 4) % 99 == 0 ? 0x59d3ff : 0x118adc;
        if (wy > UNDERGROUND)
            water = blend(water, 0x073b8c, SDL_min(wy, ROOM_H) - UNDERGROUND, ROOM_H - UNDERGROUND);
        if (cell.background) {
            // Retain the wood grain through the blue tint and the bright surface.
            uint32_t prop = background_prop(v, s, x, y, cell.texel);
            return waterline ? blend(prop, 0x90faff, 2, 3) : blend(prop, water, 1, 2);
        }
        return waterline ? 0x90faff : blend(sky(v, x, y), water, 2, 3);
    }
    case OIL:
        return surface ? 0xece274 : n % 7 ? 0x5e5529 : 0x918036;
    case FUSE:
        return 0xfff4ae;
    case WOOD:
        return wood_color(s->seeds.wood, picture_ink(v, s, cell.texel), surface, wx, wy);
    case EMBER:
        return 0xff7530;
    default:
        if (c < FIRE) {
            // Steam rising through water catches the light of the pool.
            if (sim_is_water(above) && y + 1 < ROOM_H && sim_is_water(pixel(s, x, y + 1)))
                return blend(sky(v, x, y), n % 7 ? 0x2798db : 0x72d7ed, 3, 4);
            return blend(sky(v, x, y), 0xb4b2bf, c, 55);
        }
        return fire_color(s, n);
    }
}

static void color(SDL_Renderer *r, uint32_t rgb) {
    SDL_SetRenderDrawColor(r, rgb >> 16, rgb >> 8, rgb, 255);
}

// Mark the cells that prevent placement, leaving open space and the inside
// of a hull visible. Airborne drops only decorate the displayed grid.
static bool placement_blocked(View *v, const Picture *s, PropShape shape, const Texture *mask) {
    PropRect b = shape.bounds;
    if (b.x < 0 || b.y < 0 || b.x + b.width > ROOM_W || b.y + b.height > ROOM_H)
        return true;
    bool blocked = false;
    for (int y = b.y; y < b.y + b.height; ++y)
        for (int x = b.x; x < b.x + b.width; ++x) {
            if (!rigid_footprint(shape, mask, x - b.x, y - b.y))
                continue;
            bool occupied = !shape.background && player_occupies(s->players, x, y);
            Pixel target = sample(s, x, y);
            if (!occupied && (target.airborne || (shape.background && target.foreground) ||
                              rigid_can_place(shape, target.material)))
                continue;
            blocked = true;
            if (!in_view(v, x - v->camera.left, y - v->camera.top))
                continue;
            uint32_t stripe = (x + y) % 4 < 2 ? 0xff8264 : 0x742f46;
            v->pixels[y - v->camera.top][x - v->camera.left] =
                blend(v->pixels[y - v->camera.top][x - v->camera.left], stripe, 3, 4);
        }
    return blocked;
}

// Show only the ink that would land on the displayed surfaces.
static void paint_preview(View *v, const Picture *s, Input in) {
    bool spray = in.tool == SPRAY;
    const Texture *stencil =
        spray ? stream_texture(v->textures, v->wanted, v->manifest.bindings[TEXTURE_SPRAY]) : NULL;
    if (spray && !stencil)
        return;
    int rx = spray ? v->manifest.presentation.spray_w / 2 : in.radius,
        ry = spray ? v->manifest.presentation.spray_h / 2 : in.radius;
    for (int j = -ry; j <= ry; ++j)
        for (int i = -rx; i <= rx; ++i) {
            int x = in.x + i, y = in.y + j;
            if (!spray && i * i + j * j > rx * rx)
                continue;
            uint8_t ink =
                stencil ? texture_sample(stencil, i + rx, j + ry, v->manifest.presentation.spray_w,
                                         v->manifest.presentation.spray_h)
                        : BRUSH_INK;
            if (!ink || !in_world(x, y) || !in_view(v, x - v->camera.left, y - v->camera.top))
                continue;
            Pixel target = sample(s, x, y);
            if (target.texel == LOADING_INK)
                continue;
            if (sim_is_solid(target.material) || (target.background && target.texel))
                v->pixels[y - v->camera.top][x - v->camera.left] = blend(
                    v->pixels[y - v->camera.top][x - v->camera.left], texture_color(ink), 2, 3);
        }
}

static void preview(SDL_Renderer *r, PropShape shape, const Texture *mask, uint32_t outline) {
    PropRect b = shape.bounds;
    for (int d = 1; d >= 0; --d) {
        color(r, d ? 0x111827 : outline);
        if (mask) {
            for (int y = 0; y < b.height; ++y)
                for (int x = 0; x < b.width; ++x) {
                    if (!rigid_footprint(shape, mask, x, y))
                        continue;
                    if (x && y && x + 1 < b.width && y + 1 < b.height &&
                        rigid_footprint(shape, mask, x - 1, y) &&
                        rigid_footprint(shape, mask, x + 1, y) &&
                        rigid_footprint(shape, mask, x, y - 1) &&
                        rigid_footprint(shape, mask, x, y + 1))
                        continue;
                    SDL_RenderFillRect(
                        r, &(SDL_FRect){b.x + x - d, TOP + b.y + y - d, 1 + 2 * d, 1 + 2 * d});
                }
            continue;
        }
        SDL_RenderRect(r, &(SDL_FRect){b.x - d, TOP + b.y - d, b.width + 2 * d, b.height + 2 * d});
    }
}

static void cursor(const View *v, Input in, int slot, bool automated) {
    SDL_Renderer *r = v->renderer;
    Camera camera = v->camera;
    int radius = in.tool == CUT ? MAX_RADIUS : in.radius;
    if (in.tool == SPRAY)
        radius = v->manifest.presentation.spray_w / 2 + 2;
    if (in.tool == GRAB || in.tool == DRAG || in.tool == TOSS)
        radius = 3;
    if (!radius || (in.controls & HIDE_CURSOR))
        return;
    int x = in.x - camera.left, y = in.y - camera.top + TOP;
    if (x < 0 || x >= v->size.width || y < TOP || y >= v->bar_top)
        return;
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
    if (left + width >= v->size.width)
        left = x - radius - width - 2;
    if (top < TOP)
        top = y + radius + 2;
    color(r, 0x111827);
    SDL_RenderDebugText(r, left + 1, top + 1, label);
    color(r, players[slot]);
    SDL_RenderDebugText(r, left, top, label);
}

// The wand sits in the front hand. Tuck it away when another player's
// face is in reach, and raise it clear of the boot during a kick.
static void wand(SDL_Renderer *r, const Picture *s, int slot, int x, int y, bool left, bool raised,
                 uint32_t suit) {
    const Player *p = &s->players[slot];
    int side = left ? -1 : 1;
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *other = &s->players[i];
        int ahead = side * (other->x - p->x);
        if (other->spawned && ahead > 0 && ahead < (PLAYER_W + 3) * SUBCELL &&
            abs(other->y - p->y) < PLAYER_H * SUBCELL)
            return;
    }
    int hand = x + (left ? 0 : PLAYER_W - 1);
    // Draw individual pixels so the shaft stays one cell wide at any scale.
    int length = raised ? 6 : 4;
    for (int j = 0; j < length; ++j) {
        int u = hand + side * (raised ? (j + 1) / 2 : j);
        int v = y + 7 - j;
        color(r, 0x171128);
        SDL_RenderPoint(r, u + side, v);
        color(r, j == 0 || j == length - 1 ? 0xffbd52 : 0xc57c4c);
        SDL_RenderPoint(r, u, v);
    }
    int tip = hand + side * (raised ? 3 : 4);
    int top = y + 7 - length;
    color(r, suit);
    SDL_RenderPoint(r, tip - side, top);
    SDL_RenderPoint(r, tip, top + 1);
    color(r, 0xffffd9);
    SDL_RenderPoint(r, tip, top);
    if (s->frame.tick % 48 < 6)
        SDL_RenderPoint(r, tip + side, top - 1);
}

// Stagger short flames along the cloak and hat. Reconstruct each spark from
// the displayed tick so it follows the drawn pose even during prediction.
static void burning_sparks(SDL_Renderer *r, uint64_t seed, uint64_t tick, int slot, int x, int y) {
    enum { SPARKS = 20 };
    for (int i = 0; i < SPARKS; ++i) {
        int side = i % 2 ? 1 : -1;
        uint64_t time = tick + 7 * i;
        int age = time % 18 / 2;
        unsigned noise = seed_event(seed, time / 18, slot * SPARKS + i);
        int drift = noise % 3 + age / 4;
        int u = x + (side > 0 ? PLAYER_W - 1 : 0) + side * drift;
        int v = y + (i % 4 < 2 ? 8 : 2) - age - (int)((noise >> 8) % 4);
        color(r, blend(0xffef77, 0xff4227, age, 8));
        SDL_RenderPoint(r, u, v);
        if (age < 5) {
            color(r, 0xff8326);
            SDL_RenderPoint(r, u, v - 1);
            color(r, 0xff4227);
            SDL_RenderPoint(r, u + side, v - 2);
        }
    }
}

static void avatar(const View *view, const Picture *s, int slot, bool local, AvatarPose pose,
                   uint32_t outline) {
    SDL_Renderer *r = view->renderer;
    const Player *p = &s->players[slot];
    int x = pose.x, y = pose.y + TOP;
    uint64_t tick = s->frame.tick;
    uint32_t suit = p->burning ? 0xff693b : players[slot];

    // Keep the local marker on screen even when hovering at the ceiling.
    if (local) {
        int clearance = p->burning ? 12 : 6;
        int side = y < TOP + clearance + 2 ? 1 : -1;
        int tip = side > 0 ? y + PLAYER_H + 5 : y - clearance;
        color(r, 0x10162c);
        for (int i = 0; i < 3; ++i)
            SDL_RenderFillRect(r, &(SDL_FRect){x + 1 - i, tip + side * i - 1, 4 + i * 2, 3});
        color(r, players[slot]);
        for (int i = 0; i < 3; ++i)
            SDL_RenderFillRect(r, &(SDL_FRect){x + 2 - i, tip + side * i, 2 + i * 2, 1});
    }

    KickPose kick = local && s->preview ? s->preview->kick : s->kicks[slot];
    bool left = kick.ticks_left ? kick.facing_left : p->facing_left;
    bool thrown = !pose.grounded && abs(p->vx) > PLAYER_SPEED;
    bool walking = pose.walking && !kick.ticks_left;
    int stride = walking ? (int[]){1, 0, -1, 0}[(tick / 4) % 4] : 0;
    int lean = 0;
    if (thrown)
        lean = (p->vx < 0) == left ? -1 : 1;
    if (kick.ticks_left)
        lean = -1;

    // Boots tuck up during a stride. A kick keeps its original direction
    // even when the player turns before the animation finishes.
    for (int foot = 0; foot < 2; ++foot) {
        bool kicking = foot && kick.ticks_left;
        int reach = kicking ? (kick.ticks_left > KICK_POSE_TICKS / 2 ? 6 : 4) : 0;
        int toe = (foot ? 4 + stride : -stride) + reach;
        int lift = kicking || (foot && !pose.grounded);
        if (walking && !stride)
            lift = foot == (int)((tick / 8) % 2);
        int bx = x + (left ? PLAYER_W - toe - 2 : toe);
        color(r, outline);
        SDL_RenderFillRect(r, &(SDL_FRect){bx - (left ? 0 : reach), y + 8 - lift, 2 + reach, 2});
        if (kicking) {
            color(r, 0xffbd52);
            SDL_RenderFillRect(r, &(SDL_FRect){bx, y + 7, 2, 1});
            color(r, 0xffffd9);
            SDL_RenderPoint(r, bx + (left ? -1 : 2), y + 6);
        } else {
            color(r, 0xa46456);
            SDL_RenderPoint(r, bx + !left, y + 9 - lift);
        }
    }
    // Keep the player's position visible while the robe is in transit.
    const Texture *robe =
        stream_texture(view->textures, view->wanted, view->manifest.bindings[TEXTURE_ROBE]);
    if (!robe) {
        color(r, suit);
        SDL_RenderFillRect(r, &(SDL_FRect){x, y, PLAYER_W, PLAYER_H});
    }
    // Each row faces right. Mirror about the center of the six-cell body.
    enum { ROBE_W = 11, ROBE_H = 12 };
    uint32_t shade = ((suit >> 1) & 0x7f7f7f) + 0x100d28;
    for (int row = 0; robe && row < ROBE_H; ++row)
        for (int col = 0; col < ROBE_W; ++col) {
            uint8_t ink = texture_sample(robe, col, row, ROBE_W, ROBE_H);
            if (!ink)
                continue;
            int u = col - 4;
            int v = row - 3;
            if (row < 7)
                u += lean;
            if (col < 4 && row >= 7) {
                if ((tick / 8) % 2)
                    --v;
                if (walking || thrown || p->vy > PLAYER_SPEED)
                    --v;
            }
            color(r, ink == '#'   ? outline
                     : ink == 'C' ? suit
                     : ink == 'd' ? shade
                     : ink == 'S' ? blend(suit, 0xffffff, 1, 2)
                                  : texture_color(ink));
            SDL_RenderPoint(r, x + (left ? PLAYER_W - 1 - u : u), y + v);
        }
    if (p->burning)
        burning_sparks(r, s->seeds.sparks, tick, slot, x, y);
    wand(r, s, slot, x, y, left, kick.ticks_left || thrown || p->vy < -PLAYER_SPEED, suit);
    if (p->flying && !p->grounded) {
        // Short magic trails distinguish hovering players in a replay.
        int length = 1 + (s->frame.tick / 4) % 2;
        color(r, suit);
        SDL_RenderFillRect(r, &(SDL_FRect){x, y + 11, 1, length});
        SDL_RenderFillRect(r, &(SDL_FRect){x + 5, y + 11, 1, length});
    }
}

static void hint(SDL_Renderer *r, int x, int y, const char *key, const char *label) {
    color(r, 0xeaf1ff);
    SDL_RenderDebugText(r, x, y, key);
    color(r, 0x99abc9);
    SDL_RenderDebugText(r, x + 8 * (int)SDL_strlen(key) + 4, y, label);
}

static void page_arrow(const View *v, const SDL_FRect *bounds, const char *label, bool enabled) {
    SDL_Renderer *r = v->renderer;
    bool hover = enabled && SDL_PointInRectFloat(&v->pointer, bounds);
    color(r, hover ? 0x4b6187 : enabled ? 0x324363 : 0x1b253d);
    SDL_RenderFillRect(r, bounds);
    color(r, enabled ? 0xeaf1ff : 0x687897);
    SDL_RenderDebugText(r, bounds->x + (bounds->w - 8) / 2, bounds->y + 2, label);
}

static void draw_palette(const View *v, Input in, bool flying) {
    Tool tool = in.tool;
    SDL_Renderer *r = v->renderer;
    size_t end = v->page_starts[v->page + 1];
    for (size_t i = v->page_starts[v->page]; i < end; ++i) {
        const SDL_FRect *bounds = &v->tool_buttons[i].bounds;
        bool hover = SDL_PointInRectFloat(&v->pointer, bounds);
        bool active =
            tool == DRAG ? v->palette[i].action == GRAB : i == v->tool && tool == selected(v);
        int alternate = v->manifest.tools[v->palette[i].action].alternate;
        uint32_t accent =
            v->shift && alternate ? v->manifest.tools[alternate].color : v->palette[i].color;
        // Dark game colors need light lettering on either button state.
        unsigned brightness =
            299 * (accent >> 16) + 587 * (accent >> 8 & 255) + 114 * (accent & 255);
        color(r, active ? accent : hover ? 0x324363 : 0x1b253d);
        SDL_RenderFillRect(r, bounds);
        bool dark = brightness < 120000;
        color(r, dark ? 0xeaf1ff : active ? 0x10162c : accent);
        if (dark && active)
            SDL_RenderRect(r, bounds);
        const char *name = tool_label(v, i, v->shift);
        char label[16];
        if (i < SHORTCUTS)
            SDL_snprintf(label, sizeof label, "%zu %s", i + 1, name);
        else
            SDL_strlcpy(label, name, sizeof label);
        int text_width = (int)SDL_strlen(label) * 8;
        SDL_RenderDebugText(r, bounds->x + (bounds->w - text_width) / 2, v->bar_top + 10, label);
    }
    // Keep contextual hints in the space after the last tool on this page.
    const StreamTool *binding = &v->manifest.tools[tool];
    bool fixed = binding->count == 1;
    bool bottom = binding->variants[stream_variant(binding, in.radius)].bottom;
    if ((tool == PAINT || tool == SPRAY || bottom) && v->tool_buttons[v->tool].page == v->page) {
        const SDL_FRect *last = &v->tool_buttons[end - 1].bounds;
        int left = (int)(last->x + last->w) + 12;
        const char *verb = tool == PAINT ? "DRAG" : "CLICK";
        const char *message = bottom ? "TO PLACE BASE" : "ON ROCK/WOOD/PROPS";
        if (left + 4 + 8 * (int)(SDL_strlen(verb) + SDL_strlen(message)) <= v->palette_width)
            hint(r, left, v->bar_top + 10, verb, message);
    }
    page_arrow(v, &v->previous_page, "<", v->page > 0);
    page_arrow(v, &v->next_page, ">", v->page + 1 < v->page_count);
    color(r, 0xc2cae0);
    enum { PAGE_LABEL_W = NAV_SPACE - 8 - 2 * NAV_W };
    char page[PAGE_LABEL_W / 8 + 1];
    int length = SDL_snprintf(page, sizeof page, "%zu/%zu", v->page + 1, v->page_count);
    if (length >= (int)sizeof page)
        length = SDL_snprintf(page, sizeof page, "%zu", v->page + 1);
    if (length > 0 && length < (int)sizeof page)
        SDL_RenderDebugText(r, v->previous_page.x + NAV_W + (PAGE_LABEL_W - 8 * length) / 2,
                            v->previous_page.y + 2, page);
    if (tool == DRAG || tool == GRAB)
        hint(r, v->previous_page.x, v->bar_top + 16, "LMB/MMB", "DRAG");
    else if (tool == SPRAY)
        hint(r, v->previous_page.x, v->bar_top + 16, "LMB", "STAMP");
    else if (binding->allow_background && v->ctrl)
        hint(r, v->previous_page.x, v->bar_top + 16, "CTRL", "BACK");
    else if (fixed)
        hint(r, v->previous_page.x, v->bar_top + 16, "LMB", "PLACE");
    else if (frame_places_prop(tool) || tool == PAINT)
        hint(r, v->previous_page.x, v->bar_top + 16, "WHEEL", "RESIZE");
    else {
        hint(r, v->previous_page.x, v->bar_top + 16, "WASD", flying ? "FLY" : "MOVE");
        hint(r, v->size.width - 44, v->bar_top + 16, "Q", "KICK");
    }
}

// Short flickering tips above exposed fire are cosmetic. Never obscure material.
static void flames(View *v, const Picture *s, int x, int y) {
    unsigned t = s->frame.tick / 5;
    int wx = v->origin.x + x;
    unsigned flicker = seed_xy(s->seeds.flicker, pattern_group(wx, 9), t);
    int center = 3 + flicker % 3;
    int peak = 7 + (flicker >> 8) % 10;
    int h =
        3 + peak * (5 - abs(pattern_index(wx, 9) - center)) / 5 + seed_xy(s->seeds.tips, wx, t) % 3;
    for (int i = 1; i <= h && i <= y && i <= y - v->camera.top; ++i) {
        if (pixel(s, x, y - i) != AIR)
            break;
        uint32_t hot = blend(0xffed75, 0xff4227, i, h);
        v->pixels[y - v->camera.top - i][x - v->camera.left] =
            blend(hot, sky(v, x, y - i), i, h * 2);
    }
}

static bool grab_edge(const Picture *s, int x, int y, Pixel cell) {
    if (!cell.pickable)
        return false;
    if (!x || x == ROOM_W - 1 || !y || y == ROOM_H - 1 || !sample(s, x - 1, y).pickable ||
        !sample(s, x + 1, y).pickable || !sample(s, x, y - 1).pickable ||
        !sample(s, x, y + 1).pickable)
        return true;
    // At a shared edge outline the foreground side, which wins the grab.
    return !cell.background && (sample(s, x - 1, y).background || sample(s, x + 1, y).background ||
                                sample(s, x, y - 1).background || sample(s, x, y + 1).background);
}

static unsigned unpickable_players(const Picture *s, int holder) {
    unsigned blocked = 1u << holder;
    for (int i = 0; i < PLAYERS; ++i) {
        unsigned player = s->grips[i].player;
        if (player)
            blocked |= 1u << (player - 1);
        if (player == (unsigned)holder + 1)
            blocked |= 1u << i;
    }
    return blocked;
}

static bool grab_ready(const Picture *s, int holder, unsigned blocked, int x, int y) {
    for (int i = 0; i < PLAYERS; ++i)
        if (i != holder && player_covers(&s->players[i], x, y))
            return !(blocked & (1u << i));
    return sample(s, x, y).pickable;
}

// Keep the wider horizontal strip and the terrain canvas centered on the same map pixel.
static MapPlayers positions(const View *v, const Picture *s, Camera *camera) {
    Camera chart = {(v->map.center.x - MAP_W / 2) * (int64_t)MAP_SCALE - v->origin.x,
                    (v->map.center.y - MAP_H / 2) * (int64_t)MAP_SCALE - v->origin.y};
    camera->left -= chart.left;
    camera->top -= chart.top;
    return s->full ? session_map_players(s->full, chart)
                   : session_local_players(&s->frame, s->players, chart);
}

static void draw_positions(const View *v, const MapPlayers *m, int camera) {
    SDL_Renderer *r = v->renderer;
    color(r, 0x283450);
    SDL_RenderFillRect(r, &(SDL_FRect){0, TOP - 2, v->size.width, 2});
    color(r, 0x91a6bd);
    const int margin = (ROOM_W - MAP_W * MAP_SCALE) / 2;
    camera += margin;
    int left = camera * v->size.width / ROOM_W,
        right = (camera + v->size.width) * v->size.width / ROOM_W;
    SDL_RenderFillRect(r, &(SDL_FRect){left, TOP - 2, right - left, 2});
    for (int i = 0; i < PLAYERS; ++i) {
        int x = m->centers[i].x + margin;
        if (!(m->slots & (1u << i)) || (unsigned)x >= ROOM_W)
            continue;
        color(r, players[i]);
        SDL_RenderFillRect(r, &(SDL_FRect){x * v->size.width / ROOM_W - 1, TOP - 4, 3, 4});
    }
}

typedef struct {
    int slot, x, y;
} MapMarker;

// Spread crowded markers in world order. Average the left- and right-packed
// layouts so a group stays centered over its players, even at the map edges.
static void space_markers(MapMarker markers[], int count, SDL_Rect map) {
    int left[PLAYERS], right[PLAYERS];
    for (int i = 0; i < count; ++i) {
        right[i] = markers[i].x;
        for (int j = 0; j < i; ++j)
            if (abs(markers[i].y - markers[j].y) < MARKER_STEP)
                right[i] = SDL_max(right[i], right[j] + MARKER_STEP);
    }
    for (int i = count - 1; i >= 0; --i) {
        left[i] = markers[i].x;
        right[i] = SDL_min(right[i], map.x + map.w - 1);
        for (int j = i + 1; j < count; ++j) {
            if (abs(markers[i].y - markers[j].y) >= MARKER_STEP)
                continue;
            left[i] = SDL_min(left[i], left[j] - MARKER_STEP);
            right[i] = SDL_min(right[i], right[j] - MARKER_STEP);
        }
    }
    for (int i = 0; i < count; ++i) {
        left[i] = SDL_max(left[i], map.x);
        for (int j = 0; j < i; ++j)
            if (abs(markers[i].y - markers[j].y) < MARKER_STEP)
                left[i] = SDL_max(left[i], left[j] + MARKER_STEP);
        markers[i].x = (left[i] + right[i]) / 2;
    }
}

// Short corner brackets leave the terrain legible where several views overlap.
static void corners(SDL_Renderer *r, SDL_Rect area, int length, uint32_t rgb) {
    color(r, rgb);
    for (int i = 0; i < 4; ++i) {
        int x = area.x + (i & 1 ? area.w - 1 : 0);
        int y = area.y + (i & 2 ? area.h - 1 : 0);
        SDL_RenderFillRect(r, &(SDL_FRect){i & 1 ? x - length + 1 : x, y, length, 1});
        SDL_RenderFillRect(r, &(SDL_FRect){x, i & 2 ? y - length + 1 : y, 1, length});
    }
}

static void map_outline(SDL_Renderer *r, SDL_Rect map, Camera view, Viewport size, int slot) {
    SDL_Rect area = {map.x + view.left / MAP_SCALE, map.y + view.top / MAP_SCALE,
                     (size.width + MAP_SCALE - 1) / MAP_SCALE,
                     (size.height + MAP_SCALE - 1) / MAP_SCALE};
    corners(r, area, 6, players[slot]);
}

static void map_players(const View *v, const MapPlayers *m, Camera camera, const Stats *stats,
                        SDL_Rect map) {
    SDL_Renderer *r = v->renderer;
    int slot = stats->focus;
    MapMarker markers[PLAYERS];
    int count = 0;
    SDL_SetRenderClipRect(r, &map);
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(m->slots & (1u << i)))
            continue;
        int x = m->centers[i].x, y = m->centers[i].y;
        if (i != slot) {
            int width = stats->widths[i];
            Viewport size = session_viewport(width ? width : VIEW_W);
            map_outline(r, map, (Camera){x - size.width / 2, y - size.height / 2}, size, i);
        }
        if ((unsigned)x >= MAP_W * MAP_SCALE || (unsigned)y >= MAP_H * MAP_SCALE)
            continue;
        int index = count++;
        while (index > 0 && m->centers[markers[index - 1].slot].x > x) {
            markers[index] = markers[index - 1];
            --index;
        }
        markers[index] = (MapMarker){i, map.x + x / MAP_SCALE, map.y + y / MAP_SCALE};
    }
    if ((unsigned)slot < PLAYERS && (m->slots & (1u << slot)))
        map_outline(r, map, camera, v->size, slot);
    SDL_SetRenderClipRect(r, NULL);
    space_markers(markers, count, map);
    for (int i = 0; i < count; ++i) {
        int x = markers[i].x, y = markers[i].y;
        for (int radius = 3; radius >= 2; --radius) {
            color(r, radius == 3 ? 0x090d20 : players[markers[i].slot]);
            for (int j = -radius; j <= radius; ++j) {
                int half = radius - abs(j);
                SDL_RenderFillRect(r, &(SDL_FRect){x - half, y + j, 2 * half + 1, 1});
            }
        }
    }
}

static bool draw_minimap(View *v, const MapPlayers *m, Camera camera, const Stats *stats) {
    SDL_Renderer *r = v->renderer;
    if (minimap_render(&v->map) &&
        !SDL_UpdateTexture(v->map_texture, NULL, v->map.pixels, sizeof v->map.pixels[0]))
        return false;
    SDL_FRect panel = v->minimap_panel;
    SDL_Rect map = {(int)panel.x + MAP_PAD, (int)panel.y + MAP_PAD, MAP_W, MAP_H};
    color(r, 0x080d1b);
    SDL_RenderFillRect(r, &panel);
    color(r, 0x526582);
    SDL_RenderRect(r, &(SDL_FRect){panel.x + 1, panel.y + 1, panel.w - 2, panel.h - 2});
    corners(r, (SDL_Rect){map.x - 3, map.y - 3, MAP_W + 6, MAP_H + 6}, 9, 0xffcc72);
    if (!SDL_RenderTexture(r, v->map_texture, NULL, &(SDL_FRect){map.x, map.y, map.w, map.h}))
        return false;
    map_players(v, m, camera, stats, map);
    return true;
}

static void follow(View *v, const Stats *stats, const Picture *s) {
    const StreamView *local = s->local;
    Origin origin = local ? local->state.origin : s->full->origin;
    v->origin = origin;
    const Player *confirmed = local && stats->slot >= 0 ? &local->state.players[stats->slot] : NULL;
    uint64_t tick = s->frame.tick + (s->preview ? s->preview->count : 0);
    v->camera = motion_update(&v->motion, origin, stats->focus, tick, &s->frame, s->players,
                              confirmed, v->size);
    prepare_sky(v, stats->footprint || (local && local->station));
}

// A translucent stamp gives feedback before a round trip. Do not change
// the material, hit tests or any other player's view until confirmation.
static void pending_edits(View *v, const Picture *s, int slot) {
    for (unsigned i = 0; i < s->preview->count; ++i) {
        Input in = s->preview->inputs[i];
        if (in.tool == SPRAY || in.tool == PAINT) {
            paint_preview(v, s, in);
            continue;
        }
        if (in.tool == DIG) {
            const Player *p = &s->local->state.players[slot];
            in.x = p->x / SUBCELL + PLAYER_W / 2;
            in.y = p->y / SUBCELL + PLAYER_H + DIG_DEPTH;
            in.radius = DIG_RADIUS;
            in.tool = ERASE;
        }
        bool erase = in.tool == ERASE || in.tool == CUT;
        if (!erase && (in.tool < POUR_SAND || in.tool > POUR_OIL) && in.tool != POUR_BLOOD)
            continue;
        int radius = in.tool == CUT ? MAX_RADIUS : in.radius;
        uint32_t tint = erase                   ? 0x14213b
                        : in.tool == POUR_BLOOD ? 0xf34a61
                                                : defaults[in.tool - 1].color;
        for (int j = -radius; j <= radius; ++j)
            for (int i = -radius; i <= radius; ++i) {
                int x = in.x + i, y = in.y + j;
                int u = x - v->camera.left, w = y - v->camera.top;
                if (i * i + j * j > radius * radius || !in_view(v, u, w) || !in_world(x, y))
                    continue;
                Pixel target = sample(s, x, y);
                if (target.texel == LOADING_INK)
                    continue;
                if (erase || in.tool == IGNITE || target.material == AIR)
                    v->pixels[w][u] = blend(tint, v->pixels[w][u], 1, 2);
            }
    }
}

static void draw_metrics(const View *v, const Picture *s, const Stats *stats) {
    char text[3][128] = {0};
    if (s->local) {
        TileRect live = s->local->state.live, cache = s->local->state.cached;
        int n = (live.right - live.left) * (live.bottom - live.top);
        int total = (cache.right - cache.left) * (cache.bottom - cache.top);
        SDL_snprintf(text[0], sizeof text[0],
                     "STREAM TICK %" PRIu64 "  LIVE %d  CACHED %d  RTT %u ms", s->frame.tick, n,
                     total - n, stats->rtt);
        SDL_snprintf(text[1], sizeof text[1], "RX %" PRIu64 " B/s  UNCONFIRMED SAMPLES %u",
                     stats->bytes_sec, s->preview->unconfirmed);
    } else {
        if (stats->hash_state)
            SDL_snprintf(text[0], sizeof text[0],
                         "VERIFIED %" PRIu64 "  VIEW %" PRIu64 "  HASH %016" PRIx64,
                         stats->verified, s->frame.tick, stats->digest);
        else
            SDL_snprintf(text[0], sizeof text[0], "TICK %" PRIu64 "  VIEW %" PRIu64,
                         stats->verified, s->frame.tick);
        SDL_snprintf(text[1], sizeof text[1],
                     "ACTIVE CELLS %d  STEP %u us  RTT %u ms  TX %" PRIu64 " B/s",
                     s->full->active_cells, stats->step_us, stats->rtt, stats->bytes_sec);
    }
    if (!stats->footprint) {
        int64_t left = (int64_t)v->origin.x + v->camera.left;
        int64_t top = (int64_t)v->origin.y + v->camera.top;
        char active[24] = "";
        if (s->full)
            SDL_snprintf(active, sizeof active, "ACTIVE %u  ", sim_count(&s->full->active_tiles));
        SDL_snprintf(text[2], sizeof text[2],
                     "%sVIEW %dx%d  X %" PRId64 "..%" PRId64 "  Y %" PRId64 "..%" PRId64, active,
                     v->size.width, v->size.height, left, left + v->size.width - 1, top,
                     top + v->size.height - 1);
    }

    // Wrap only between fields (double spaces), keeping labels with their values.
    int width = SDL_min(v->size.width, VIEW_W) - 8;
    int columns = (width - 8) / 8;
    char *lines[4 * SDL_arraysize(text)]; // At most four fields per row.
    int count = 0;
    for (size_t i = 0; i < SDL_arraysize(text) && text[i][0]; ++i) {
        char *line = text[i];
        while ((int)SDL_strlen(line) > columns) {
            int split = columns;
            while (split > 0 && (line[split] != ' ' || line[split + 1] != ' '))
                --split;
            if (!split)
                break;
            line[split] = 0;
            lines[count++] = line;
            line += split + 2;
        }
        lines[count++] = line;
    }
    // Keep a high-flying player and their arrow clear of the metrics.
    int height = count * 13 + 3;
    int top = v->map_visible ? MAP_TOP + (int)v->minimap_panel.h + 3 : TOP + 3;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!s->frame.slots[i].radius || (stats->slot >= 0 && i != stats->slot))
            continue;
        int x = v->motion.poses[i].x;
        if (x > -PLAYER_W && x < v->size.width && v->motion.poses[i].y < top - TOP + height + 9)
            top = v->bar_top - height - 3;
    }
    SDL_Renderer *r = v->renderer;
    color(r, 0x10162c);
    SDL_RenderFillRect(r, &(SDL_FRect){4, top, width, height});
    color(r, 0xeaf1ff);
    for (int i = 0; i < count; ++i)
        SDL_RenderDebugText(r, 8, top + 4 + i * 13, lines[i]);
}

static bool draw(View *v, const Picture *s, Input held, const Stats *stats) {
    SDL_Renderer *r = v->renderer;
    bool station = stats->focus < 0;
    Viewport size = v->requested;
    if (station)
        size = session_viewport(VIEW_W);
    else if (s->local)
        size = session_viewport(s->local->state.widths[stats->focus]);
    if (!resize(v, size))
        return false;
    follow(v, stats, s);
    bool exploring = !station && (!stats->waiting || stats->verified);
    v->map_visible = exploring && !v->hide_map;
    if (exploring && !minimap_update(&v->map, s->full, s->local, v->camera, v->size))
        return SDL_OutOfMemory();
    bool in_room = pointer_target(v, &held);
    Input in = held;
    in.x = in_room || dragging(v) ? held.x - v->origin.x : 0;
    in.y = in_room || dragging(v) ? held.y - v->origin.y : 0;
    if (in.tool == IDLE)
        in.tool = selected(v);
    bool picking = stats->slot >= 0 && in.tool == GRAB;
    unsigned blocked_players = picking ? unpickable_players(s, stats->slot) : 0;
    bool ready = picking && in_room && grab_ready(s, stats->slot, blocked_players, in.x, in.y);
    uint64_t now = SDL_GetTicks();
    bool emit_embers = s->frame.tick != v->ember_tick;
    if (s->frame.tick < v->ember_tick)
        v->ember_count = v->ember_next = 0;
    v->ember_tick = s->frame.tick;
    for (int y = v->camera.top; y < v->camera.top + v->size.height; ++y)
        for (int x = v->camera.left; x < v->camera.left + v->size.width; ++x) {
            if (!in_world(x, y)) {
                v->pixels[y - v->camera.top][x - v->camera.left] = sky(v, x, y);
                continue;
            }
            Pixel cell = sample(s, x, y);
            v->pixels[y - v->camera.top][x - v->camera.left] = picking && grab_edge(s, x, y, cell)
                                                                   ? players[stats->slot]
                                                                   : shade(v, s, x, y, cell);
            if (cell.material >= FIRE)
                flames(v, s, x, y);
            if (emit_embers && cell.texel == ARROW_FLAME)
                emit_arrow_ember(v, s, x, y, now);
        }
    draw_arrow_embers(v, s, now);
    if (s->local && stats->slot >= 0)
        pending_edits(v, s, stats->slot);
    if ((in.tool == SPRAY || in.tool == PAINT) && stats->slot >= 0 && in_room)
        paint_preview(v, s, in);
    bool placing = stats->slot >= 0 && frame_places_prop(in.tool);
    if (placing && v->ctrl && v->manifest.tools[in.tool].allow_background)
        in.controls |= BACKGROUND_PROP;
    TextureId id = 0;
    PropShape shape = placing ? stream_shape(&v->manifest, in, &id) : (PropShape){0};
    const Texture *mask = id ? stream_texture(v->textures, v->wanted, id) : NULL;
    // Keep just the bounding box while the exact footprint is unknown.
    bool pending = id && !mask;
    bool blocked = placing && in_room && !pending && placement_blocked(v, s, shape, mask);
    color(r, 0x0e1425);
    SDL_FRect room = {0, TOP, v->size.width, v->size.height};
    SDL_Rect upload = {0, 0, v->size.width, v->size.height};
    SDL_FRect source = {0, 0, v->size.width, v->size.height};
    if (!SDL_UpdateTexture(v->texture, &upload, v->image, v->size.width * sizeof *v->image) ||
        !SDL_RenderClear(r) || !SDL_RenderTexture(r, v->texture, &source, &room))
        return false;
    SDL_SetRenderClipRect(r, &(SDL_Rect){0, TOP, v->size.width, v->size.height});
    // Draw the local character last where the cloaks overlap.
    for (int i = 0; i < PLAYERS; ++i)
        if (i != stats->slot && s->players[i].spawned) {
            bool pickable = picking && !(blocked_players & (1u << i));
            avatar(v, s, i, false, v->motion.poses[i], pickable ? players[stats->slot] : 0x171128);
        }
    if (stats->slot >= 0 && s->players[stats->slot].spawned)
        avatar(v, s, stats->slot, true, v->motion.poses[stats->slot], 0x171128);
    for (int i = 0; i < PLAYERS; ++i) {
        Input sample = s->frame.slots[i];
        if (rigid_holding(s->grips[i])) {
            Input target = i == stats->slot ? in : sample;
            int x = s->grips[i].x - v->camera.left, y = TOP + s->grips[i].y - v->camera.top;
            color(r, players[i]);
            if (target.tool == DRAG || target.tool == GRAB)
                SDL_RenderLine(r, x, y, target.x - v->camera.left, TOP + target.y - v->camera.top);
            SDL_RenderFillRect(r, &(SDL_FRect){x - 1, y - 1, 3, 3});
        }
        if (i != stats->slot)
            cursor(v, sample, i, false);
        else if (stats->demo && !view_holding(v) && sample.tool >= POUR_SAND &&
                 sample.tool <= POUR_OIL && !sample.action)
            cursor(v, sample, i, true);
    }
    // Keep the local outline visible when two players aim at the same cell.
    if (stats->slot >= 0 && in_room) {
        if (placing) {
            shape.bounds.x -= v->camera.left;
            shape.bounds.y -= v->camera.top;
            preview(r, shape, mask, pending ? 0x99abc9 : blocked ? 0xff6356 : players[stats->slot]);
        } else
            cursor(v, in, stats->slot, false);
    }
    SDL_SetRenderClipRect(r, NULL);
    bool compact = v->size.width < VIEW_W;
    if (!compact) {
        color(r, 0x72ffdf);
        SDL_RenderDebugText(r, 8, 6, "PIXELFALL");
    }
    // Reserve the right side for the player, tool size and five damage digits.
    int tool_x = compact ? SDL_min(248, v->size.width - 184) : 356;
    int damage_x = tool_x + 104;
    bool hints = v->size.width >= tool_x + 284;
    // Leave room for the full game label and up to " 128x80". Narrow
    // displays keep just the label if the dimensions would crowd damage.
    bool show_size = true;
    if (placing && v->manifest.tools[in.tool].count) {
        int length = (int)SDL_strlen(v->manifest.tools[in.tool].label);
        int extra = length + (shape.bounds.width >= 100) - 6;
        if (extra > 0 && !compact)
            tool_x -= extra * 8;
        else if (extra > 0)
            show_size = false;
    }
    int mode_x = compact ? 8 : 99;
    const char *mode = stats->waiting && !hints ? "WAITING..." : stats->mode;
    color(r, stats->waiting && !hints ? 0xffc662 : 0xc2cae0);
    char title[64];
    int length = SDL_snprintf(title, sizeof title, "%s%s   TICK %" PRIu64, mode,
                              stats->demo ? " DEMO" : "", s->frame.tick);
    if (mode_x + 8 * length > tool_x - 80)
        SDL_snprintf(title, sizeof title, "%s %s", mode, stats->demo ? "DEMO" : "");
    SDL_RenderDebugText(r, mode_x, 6, title);
    if (stats->slot >= 0) {
        color(r, players[stats->slot]);
        const char *tool = in.tool == ERASE ? "ERASE" : tool_label(v, v->tool, v->shift);
        const Player *p = &s->players[stats->slot];
        const char *state = p->flying ? "FLY" : p->grounded ? "LAND" : p->swimming ? "SWIM" : "AIR";
        SDL_RenderDebugTextFormat(r, tool_x - 72, 6, "P%d %s", stats->slot + 1, state);
        color(r, 0xc2cae0);
        if (placing) {
            PropRect b = shape.bounds;
            if (blocked) {
                color(r, 0xff8264);
                SDL_RenderDebugText(r, tool_x, 6, "BLOCKED");
            } else if (show_size)
                SDL_RenderDebugTextFormat(r, tool_x, 6, "%s %dx%d", tool, b.width, b.height);
            else
                SDL_RenderDebugText(r, tool_x, 6, tool);
        } else if (in.tool == SPRAY) {
            SDL_RenderDebugTextFormat(r, tool_x, 6, "SPRAY %dx%d", v->manifest.presentation.spray_w,
                                      v->manifest.presentation.spray_h);
        } else if (in.tool == DRAG || in.tool == GRAB) {
            if (ready)
                color(r, players[stats->slot]);
            SDL_RenderDebugText(r, tool_x, 6,
                                rigid_holding(s->grips[stats->slot]) ? "HOLDING"
                                : ready                              ? "READY"
                                                                     : "GRAB");
        } else
            SDL_RenderDebugTextFormat(r, tool_x, 6, "%.6s R%d", tool, in.radius);
        color(r, p->burning ? 0xff8264 : 0x99abc9);
        SDL_RenderDebugTextFormat(r, damage_x, 6, "DMG %u", p->damage);
    }
    color(r, stats->waiting ? 0xffc662 : 0x99abc9);
    if (hints)
        SDL_RenderDebugText(r, v->size.width - 104, 6,
                            stats->waiting ? "WAITING..."
                            : station      ? "F3  METRICS"
                                           : "M MAP F3 HUD");
    Camera viewport = v->camera;
    MapPlayers map = exploring ? positions(v, s, &viewport) : (MapPlayers){0};
    if (exploring && (stats->slot >= 0 || map.slots))
        draw_positions(v, &map, viewport.left);
    if (stats->slot >= 0) {
        draw_palette(v, in, s->players[stats->slot].flying);
    } else {
        const char *status = stats->waiting && !stats->verified ? "WAITING FOR PEER" : "READ ONLY";
        color(r, 0xbccbe2);
        SDL_RenderDebugText(r, 8, v->bar_top + 10, status);
        if (stats->footprint)
            SDL_RenderDebugTextFormat(r, 142, v->bar_top + 10,
                                      "FOOTPRINT %u TILES   FROZEN %u PAGES", stats->footprint,
                                      stats->frozen);
        SDL_RenderDebugText(r, v->size.width - 74, v->bar_top + 10, "ESC EXIT");
    }
    if (v->map_visible && !draw_minimap(v, &map, viewport, stats))
        return false;
    if (v->stats)
        draw_metrics(v, s, stats);
    return SDL_RenderPresent(r);
}

bool view_draw(View *v, const Snapshot *s, Input held, const Stats *stats) {
    Picture picture = {.seeds = view_seeds(stats->view_seed, s->frame.tick),
                       .full = s,
                       .frame = s->frame,
                       .players = s->players,
                       .kicks = s->kicks,
                       .grips = s->grips};
    return draw(v, &picture, held, stats);
}

bool view_stream(View *v, const StreamView *stream, const Prediction *pending, Input held,
                 const Stats *stats) {
    if (!stats->slot) {
        if (!resize(v, v->requested))
            return false;
        SDL_Renderer *r = v->renderer;
        color(r, 0x10162c);
        if (!SDL_RenderClear(r))
            return false;
        color(r, 0x72ffdf);
        SDL_RenderDebugText(r, v->size.width / 2 - 36, (v->bar_top + HUD_BOTTOM) / 2 - 19,
                            "PIXELFALL");
        color(r, 0xc2cae0);
        SDL_RenderDebugText(r, v->size.width / 2 - 84, (v->bar_top + HUD_BOTTOM) / 2,
                            "CONNECTING TO HOST...");
        SDL_RenderDebugText(r, v->size.width / 2 - 32, (v->bar_top + HUD_BOTTOM) / 2 + 19,
                            "ESC EXIT");
        return SDL_RenderPresent(r);
    }
    if (!v->received_manifest) {
        v->manifest = stream->manifest;
        build_palette(v);
        layout_hud(v);
        v->received_manifest = true;
    }
    const StreamState *s = &stream->state;
    StreamPreview preview = {0};

    Picture picture = {.seeds = view_seeds(stats->view_seed, s->frame.tick),
                       .local = stream,
                       .preview = &preview,
                       .frame = s->frame,
                       .players = s->players,
                       .kicks = s->kicks,
                       .grips = s->grips};
    if (stats->slot < 0)
        return draw(v, &picture, held, stats);
    Player players_here[PLAYERS];
    SDL_memcpy(players_here, s->players, sizeof players_here);
    preview = stream_predict(stream, stats->slot, pending);
    players_here[stats->slot] = preview.player;
    picture.players = players_here;
    // The host expires held input after a short gap. The local avatar and
    // its map marker remain present while the connection catches up.
    Input *input = &picture.frame.slots[stats->slot];
    if (!input->radius && preview.player.spawned)
        *input = (Input){.radius = held.radius, .controls = HIDE_CURSOR};
    if (preview.count)
        input->controls = preview.inputs[preview.count - 1].controls;
    return draw(v, &picture, held, stats);
}
