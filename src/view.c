#include "view.h"
#include "motion.h"
#include "player.h"
#include "rigid.h"
#include "texture.h"

#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>
#include <inttypes.h>
#include <stdlib.h>

enum {
    TOP = 20,
    PARALLAX = 4,
    UNDERGROUND = SURFACE_Y + STATION_H,
    SKY_TOP = SURFACE_Y / 2,
    BAR_TOP = TOP + VIEW_H,
    HEIGHT_PX = BAR_TOP + 28,
    PALETTE_W = 524,
    LABEL_MAX = (PALETTE_W - 10) / 8,
    SHORTCUTS = 9,
    PREV_X = 526,
    NEXT_X = 614,
    NAV_W = 20,
    NAV_Y = BAR_TOP + 3,
    NAV_H = 12,
    MAP_W = 150,
    MAP_H = 54,
    MAP_PAD = 4,
    MARKER_STEP = 4, // Three pixels of suit color and a one-pixel separator.
    MAP_LEGEND_H = 12,
    MAP_LEFT = VIEW_W - MAP_W - 2 * MAP_PAD - 6,
    MAP_TOP = TOP + 6,
    ARROW_EMBERS = 4096,
    ARROW_EMBER_MAX_MS = 220
};
static const uint32_t players[] = {0x72ffdf, 0xff83c5, 0xffed71, 0xa7a3ff, 0xff995b};
static const struct {
    Tool action;
    const char *label;
    uint32_t color;
} tools[] = {
    {POUR_SAND, "SAND", 0xffcc72},      {POUR_WATER, "WATER", 0x61d4ff},
    {BUILD_ROCK, "ROCK", 0xc0cce0},     {BUILD_WOOD, "WOOD", 0xeea16a},
    {IGNITE, "FIRE", 0xff8264},         {POUR_OIL, "OIL", 0xd6cf69},
    {SPAWN_BEAM, "BEAM", 0xffbd76},     {GRAB, "GRAB", 0x7ce7d6},
    {SPAWN_BOAT, "BOAT", 0xffbd76},     {SPAWN_BOX, "BOX", 0xffbd76},
    {SPAWN_BARREL, "BARREL", 0xffbd76}, {SPRAY, "SPRAY", 0xff83c5},
    {PAINT, "PAINT", BRUSH_RGB},        {POUR_BLOOD, "BLOOD", 0xf34a61},
    {SPAWN_FIR, "FIR", 0x89df91},       {SPAWN_BOMB, "BOMB", 0xff9155},
};
enum { TOOL_COUNT = SDL_arraysize(tools) };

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
    SDL_Texture *texture;
    const TextureCatalog *textures;
    TextureSet *wanted;
    uint32_t pixels[VIEW_H][VIEW_W], sky_tint[SKY_H];
    ToolButton tool_buttons[TOOL_COUNT];
    size_t page_starts[TOOL_COUNT + 1]; // Includes the final exclusive end.
    size_t tool, page, page_count;
    int button;
    Origin origin; // Signed world coordinates of local cell (0, 0).
    Camera camera; // Origin of the last presented frame.
    Motion motion;
    ArrowEmber embers[ARROW_EMBERS];
    size_t ember_count, ember_next;
    uint64_t ember_tick;
    SkyColumn sky_columns[VIEW_W];
    SkyRow sky_rows[VIEW_H];
    const uint8_t *sky_tiles[SKY_TILES];
    SDL_FPoint pointer;
    Tool held_tool;
    bool paint_moved;
    bool stats, hide_map, map_visible, in_room, shift, ctrl;
};

static const SDL_FRect previous_page = {PREV_X, NAV_Y, NAV_W, NAV_H};
static const SDL_FRect next_page = {NEXT_X, NAV_Y, NAV_W, NAV_H};
static const SDL_FRect minimap_panel = {MAP_LEFT, MAP_TOP, MAP_W + 2 * MAP_PAD,
                                        MAP_H + 2 * MAP_PAD + MAP_LEGEND_H};

static void layout_palette(View *v) {
    int left = 0;
    size_t page = 0;
    v->page_starts[page] = 0;
    for (size_t i = 0; i < TOOL_COUNT; ++i) {
        // Size buttons from default labels so Shift never moves them.
        size_t length = SDL_strlen(tools[i].label) + (i < SHORTCUTS ? 2 : 0);
        int width = (int)SDL_min(length, LABEL_MAX) * 8 + 10;
        if (left + width > PALETTE_W) {
            v->page_starts[++page] = i;
            left = 0;
        }
        v->tool_buttons[i] = (ToolButton){{left + 1, BAR_TOP + 4, width - 2, 20}, page};
        left += width;
    }
    v->page_count = page + 1;
    v->page_starts[v->page_count] = TOOL_COUNT;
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
    if (SDL_PointInRectFloat(&v->pointer, &previous_page))
        turn_page(v, false);
    else if (SDL_PointInRectFloat(&v->pointer, &next_page))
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
        const Texture *tile = texture_get(v->textures, TEXTURE_SKY + i);
        v->sky_tiles[i] =
            tile && tile->width == SKY_TILE && tile->height == SKY_TILE ? tile->pixels : NULL;
    }
    int64_t top = (int64_t)v->origin.y + v->camera.top;
    int sky_top = SKY_ORIGIN - SKY_TOP + (station ? SKY_TOP : top / 2);
    int left = pattern_index(((int64_t)v->origin.x + v->camera.left) / PARALLAX, SKY_W);
    for (int x = 0; x < VIEW_W; ++x) {
        int col = (left + x) % SKY_W;
        v->sky_columns[x] = (SkyColumn){col / SKY_TILE, col % SKY_TILE};
    }
    for (int y = 0; y < VIEW_H; ++y) {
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
        texture_mark(v->wanted, TEXTURE_SKY + index);
    }
    return row->fade ? blend(c, 0x090d20, row->fade, TILE) : c;
}

View *view_open(const TextureCatalog *textures, TextureSet *wanted) {
    View *v = calloc(1, sizeof *v);
    if (!v)
        return NULL;
    v->textures = textures;
    v->wanted = wanted;
    if (!SDL_Init(SDL_INIT_VIDEO))
        goto fail;
    v->window = SDL_CreateWindow("Pixelfall", VIEW_W * 2, HEIGHT_PX * 2,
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
                                   SDL_TEXTUREACCESS_STREAMING, VIEW_W, VIEW_H);
    if (!v->texture || !SDL_SetTextureScaleMode(v->texture, SDL_SCALEMODE_NEAREST) ||
        !SDL_SetRenderLogicalPresentation(v->renderer, VIEW_W, HEIGHT_PX,
                                          SDL_LOGICAL_PRESENTATION_LETTERBOX))
        goto fail;
    v->camera.top = SURFACE_Y;
    v->pointer = (SDL_FPoint){-1, -1};
    layout_palette(v);
    for (int row = 0; row < SKY_H; ++row)
        v->sky_tint[row] = sky_color(row - SKY_ORIGIN);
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

static bool in_world(int x, int y) {
    return (unsigned)x < ROOM_W && (unsigned)y < ROOM_H;
}

static bool dragging(const View *v) {
    return v->button && v->held_tool == DRAG;
}

static bool pointer_target(const View *v, Input *in) {
    float x = v->pointer.x, y = v->pointer.y;
    float world_x = v->camera.left + x, world_y = v->camera.top + (y - TOP);
    bool in_room = x >= 0 && x < VIEW_W && y >= TOP && y < BAR_TOP && world_x >= 0 &&
                   world_x < ROOM_W && world_y >= 0 && world_y < ROOM_H &&
                   !(v->map_visible && SDL_PointInRectFloat(&v->pointer, &minimap_panel));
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
    Tool tool = tools[v->tool].action;
    return tool == SPAWN_BEAM && v->shift ? SPAWN_BOX : tool;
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
            bool shortcut = key >= SDLK_1 && key - SDLK_1 < SDL_min(SHORTCUTS, TOOL_COUNT);
            if ((shortcut || e.key.scancode == SDL_SCANCODE_TAB) &&
                !finish_paint(v, *held, stamp, context))
                return false;
            if (shortcut) {
                select_tool(v, key - SDLK_1);
                continue;
            }
            if (e.key.scancode == SDL_SCANCODE_TAB) {
                size_t next = v->shift ? (v->tool == 0 ? TOOL_COUNT - 1 : v->tool - 1)
                                       : (v->tool + 1) % TOOL_COUNT;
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
            if (v->pointer.x >= 0 && v->pointer.x < VIEW_W && v->pointer.y >= BAR_TOP &&
                v->pointer.y < HEIGHT_PX)
                turn_page(v, e.wheel.y < 0);
            else if ((selected(v) != SPRAY && selected(v) != SPAWN_BOMB) ||
                     v->button == SDL_BUTTON_RIGHT)
                held->radius = SDL_clamp(held->radius + (e.wheel.y > 0 ? 1 : -1), 1, MAX_RADIUS);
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
            tap.controls = v->ctrl && frame_places_prop(tap.tool) ? BACKGROUND_PROP : 0;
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
    SDL_Log("Pointer update failed: %s", SDL_GetError());
    return false;
}

// The renderer borrows either a full delayed snapshot or a bounded tile
// cache. Keep all shading, picking and brush tests on the same source.
typedef struct {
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
    uint32_t noise = texture_noise(wx, wy + s->frame.tick);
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
        if ((unsigned)u >= VIEW_W || (unsigned)j >= VIEW_H)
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

static uint32_t wood_color(uint8_t texel, bool surface, int x, int y) {
    if (texel)
        return texture_color(surface && texel >= GRAIN_EDGE && texel <= GRAIN_GOLD ? GRAIN_LIGHT
                                                                                   : texel);
    if (surface)
        return 0xffca80;
    return pattern_index(x, 14) < 2                    ? 0x713640
           : texture_noise(pattern_group(x, 6), y) % 3 ? 0xae5937
                                                       : 0xdd8645;
}

static uint32_t fire_color(const Picture *s, unsigned n) {
    return (uint32_t[]){0xff492e, 0xffce53, 0xff7823}[(n + s->frame.tick / 3) % 3];
}

static uint32_t background_prop(const View *v, const Picture *s, int x, int y, Texel ref) {
    // Only a zero *reference* denotes burning background wood. A cache
    // miss still has its original surface, including under liquid.
    uint8_t texel = texture_resolve(v->textures, ref);
    Pixel above = y ? sample(s, x, y - 1) : (Pixel){0};
    bool surface = !above.background || !above.texel;
    int wx = v->origin.x + x, wy = v->origin.y + y;
    uint32_t rgb = ref ? wood_color(texel, surface, wx, wy) : fire_color(s, texture_noise(wx, wy));
    return blend(rgb, 0x10162c, 1, 3);
}

static uint32_t shade(const View *v, const Picture *s, int x, int y, Pixel cell) {
    uint8_t c = cell.material;
    // Transient inks are always inline. Resolve images only on visible surfaces.
    if (cell.texel >= FLASH_DARK && cell.texel <= ARROW_LAST_INK)
        return texture_color(cell.texel);
    if (!c)
        return cell.background ? background_prop(v, s, x, y, cell.texel) : sky(v, x, y);
    int wx = v->origin.x + x, wy = v->origin.y + y;
    unsigned n = texture_noise(wx, wy);
    uint8_t above = y ? pixel(s, x, y - 1) : AIR;
    bool surface = above != c;
    switch (c) {
    case ROCK: {
        uint8_t wall = texture_resolve(v->textures, cell.texel);
        if (wall == LOADING_INK) {
            if (!(x % TILE) || !(y % TILE))
                return 0x425475;
            return (x + y) % 16 < 4 ? 0x293854 : 0x1d2941;
        }
        if (wall)
            return texture_color(wall);
        if (surface)
            return 0x98a4b8;
        if (!x || pixel(s, x - 1, y) != c)
            return 0x63728a;
        if (((int64_t)wx + 8LL * pattern_group(wy, 7)) % 17 == 0 || wy % 7 == 0)
            return 0x253044;
        return (n % 11 == 0 ? 0x515b75 : 0x3d4962);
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
        return wood_color(texture_resolve(v->textures, cell.texel), surface, wx, wy);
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
            if ((unsigned)(x - v->camera.left) >= VIEW_W || (unsigned)(y - v->camera.top) >= VIEW_H)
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
    const Texture *stencil = spray ? stream_texture(v->textures, v->wanted, TEXTURE_SPRAY) : NULL;
    if (spray && !stencil)
        return;
    int rx = spray ? SPRAY_W / 2 : in.radius, ry = spray ? SPRAY_H / 2 : in.radius;
    for (int j = -ry; j <= ry; ++j)
        for (int i = -rx; i <= rx; ++i) {
            int x = in.x + i, y = in.y + j;
            if (!spray && i * i + j * j > rx * rx)
                continue;
            uint8_t ink = stencil
                              ? stencil->pixels[texture_offset(stencil->width, stencil->height,
                                                               i + rx, j + ry, SPRAY_W, SPRAY_H)]
                              : BRUSH_INK;
            if (!ink || !in_world(x, y) || (unsigned)(x - v->camera.left) >= VIEW_W ||
                (unsigned)(y - v->camera.top) >= VIEW_H)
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
        if (shape.kind == PROP_BARREL) {
            for (int y = 0; y < b.height; ++y) {
                int inset = rigid_barrel_inset(shape, y);
                int left = b.x + inset - d, right = b.x + b.width - inset - 1 + d;
                int row = TOP + b.y + y;
                if (!y || y == b.height - 1) {
                    int cap = row + (y ? d : -d);
                    SDL_RenderLine(r, left, cap, right, cap);
                }
                SDL_RenderPoint(r, left, row);
                SDL_RenderPoint(r, right, row);
            }
            continue;
        }
        if (!shape.rim) {
            SDL_RenderRect(r,
                           &(SDL_FRect){b.x - d, TOP + b.y - d, b.width + 2 * d, b.height + 2 * d});
            continue;
        }
        int left = b.x - d, right = b.x + b.width - 1 + d;
        int top = TOP + b.y - d, bottom = TOP + b.y + b.height - 1 + d;
        int inner_left = b.x + shape.rim - 1 + d, inner_right = b.x + b.width - shape.rim - d;
        int floor = TOP + b.y + shape.rim - d;
        SDL_FPoint hull[] = {{left, top},          {inner_left, top},  {inner_left, floor},
                             {inner_right, floor}, {inner_right, top}, {right, top},
                             {right, bottom},      {left, bottom},     {left, top}};
        SDL_RenderLines(r, hull, SDL_arraysize(hull));
    }
}

static void cursor(SDL_Renderer *r, Input in, int slot, bool automated, Camera camera) {
    int radius = in.tool == CUT ? MAX_RADIUS : in.radius;
    if (in.tool == SPRAY)
        radius = SPRAY_W / 2 + 2;
    if (in.tool == GRAB || in.tool == DRAG || in.tool == TOSS)
        radius = 3;
    if (!radius || (in.controls & HIDE_CURSOR))
        return;
    int x = in.x - camera.left, y = in.y - camera.top + TOP;
    if (x < 0 || x >= VIEW_W || y < TOP || y >= BAR_TOP)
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
    if (left + width >= VIEW_W)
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
static void burning_sparks(SDL_Renderer *r, uint64_t tick, int slot, int x, int y) {
    enum { SPARKS = 20 };
    for (int i = 0; i < SPARKS; ++i) {
        int side = i % 2 ? 1 : -1;
        uint64_t time = tick + 7 * i;
        int age = time % 18 / 2;
        unsigned noise = texture_noise(slot * SPARKS + i, time / 18);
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

static void avatar(SDL_Renderer *r, const Picture *s, int slot, bool local, AvatarPose pose,
                   uint32_t outline) {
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

    // Each row faces right. Mirror about the center of the six-cell body.
    static const char robes[][12] = {
        "  ####     ", " #++++###  ", " #g#d++h+# ", "  #d++++++#", "  #dv####d#", "  #dv#w#w##",
        "   #d####g#", "  #++g+wg# ", " #+dvvggv# ", "#dv#vvgvd# ", "#v#dvvgv#g ", " #d++g++d# ",
    };
    uint32_t shade = ((suit >> 1) & 0x7f7f7f) + 0x100d28;
    static const char symbols[] = "#+dvgwh";
    const uint32_t inks[] = {
        outline, suit, shade, 0x814598, 0xffbd52, 0xffffd9, blend(suit, 0xffffff, 1, 2)};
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
    for (int row = 0; row < (int)SDL_arraysize(robes); ++row)
        for (int col = 0; robes[row][col]; ++col) {
            char ink = robes[row][col];
            if (ink == ' ')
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
            color(r, inks[SDL_strchr(symbols, ink) - symbols]);
            SDL_RenderPoint(r, x + (left ? PLAYER_W - 1 - u : u), y + v);
        }
    if (p->burning)
        burning_sparks(r, tick, slot, x, y);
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

static void draw_palette(const View *v, Tool tool, bool flying) {
    SDL_Renderer *r = v->renderer;
    size_t end = v->page_starts[v->page + 1];
    for (size_t i = v->page_starts[v->page]; i < end; ++i) {
        const SDL_FRect *bounds = &v->tool_buttons[i].bounds;
        bool hover = SDL_PointInRectFloat(&v->pointer, bounds);
        bool active = tool == DRAG ? tools[i].action == GRAB : i == v->tool && tool == selected(v);
        color(r, active ? tools[i].color : hover ? 0x324363 : 0x1b253d);
        SDL_RenderFillRect(r, bounds);
        color(r, active ? 0x10162c : tools[i].color);
        const char *name = tools[i].action == SPAWN_BEAM && v->shift ? "BOX" : tools[i].label;
        char label[LABEL_MAX + 1];
        if (i < SHORTCUTS)
            SDL_snprintf(label, sizeof label, "%zu %s", i + 1, name);
        else
            SDL_strlcpy(label, name, sizeof label);
        int text_width = (int)SDL_strlen(label) * 8;
        SDL_RenderDebugText(r, bounds->x + (bounds->w - text_width) / 2, BAR_TOP + 10, label);
    }
    // Keep contextual hints in the space after the last tool on this page.
    if ((tool == PAINT || tool == SPRAY || tool == SPAWN_FIR) &&
        v->tool_buttons[v->tool].page == v->page) {
        const SDL_FRect *last = &v->tool_buttons[end - 1].bounds;
        int left = (int)(last->x + last->w) + 12;
        const char *verb = tool == PAINT ? "DRAG" : "CLICK";
        const char *message = tool == SPAWN_FIR ? "TO PIN BASE" : "ON ROCK/WOOD/PROPS";
        if (left + 4 + 8 * (SDL_strlen(verb) + SDL_strlen(message)) <= PALETTE_W)
            hint(r, left, BAR_TOP + 10, verb, message);
    }
    page_arrow(v, &previous_page, "<", v->page > 0);
    page_arrow(v, &next_page, ">", v->page + 1 < v->page_count);
    color(r, 0xc2cae0);
    enum { PAGE_LABEL_W = NEXT_X - PREV_X - NAV_W };
    char page[PAGE_LABEL_W / 8 + 1];
    int length = SDL_snprintf(page, sizeof page, "%zu/%zu", v->page + 1, v->page_count);
    if (length >= (int)sizeof page)
        length = SDL_snprintf(page, sizeof page, "%zu", v->page + 1);
    if (length > 0 && length < (int)sizeof page)
        SDL_RenderDebugText(r, PREV_X + NAV_W + (PAGE_LABEL_W - 8 * length) / 2, NAV_Y + 2, page);
    if (tool == DRAG || tool == GRAB)
        hint(r, PREV_X, BAR_TOP + 16, "LMB/MMB", "DRAG");
    else if (tool == SPRAY)
        hint(r, PREV_X, BAR_TOP + 16, "LMB", "STAMP");
    else if (frame_places_prop(tool) && tool != SPAWN_FIR && v->ctrl)
        hint(r, PREV_X, BAR_TOP + 16, "CTRL", "BACK");
    else if (tool == SPAWN_BOMB)
        hint(r, PREV_X, BAR_TOP + 16, "LMB", "3S FUSE");
    else if (frame_places_prop(tool) || tool == PAINT)
        hint(r, PREV_X, BAR_TOP + 16, "WHEEL", "RESIZE");
    else {
        hint(r, PREV_X, BAR_TOP + 16, "WASD", flying ? "FLY" : "MOVE");
        hint(r, VIEW_W - 44, BAR_TOP + 16, "Q", "KICK");
    }
}

// Short flickering tips above exposed fire are cosmetic. Never obscure material.
static void flames(View *v, const Picture *s, int x, int y) {
    unsigned t = s->frame.tick / 5;
    int wx = v->origin.x + x;
    unsigned flicker = texture_noise(pattern_group(wx, 9), t);
    int center = 3 + flicker % 3;
    int peak = 7 + (flicker >> 8) % 10;
    int h = 3 + peak * (5 - abs(pattern_index(wx, 9) - center)) / 5 + texture_noise(wx, t) % 3;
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

// Scroll in whole chunks so the tile grid stays crisp and a simulation
// rebase moves neither the markers nor the camera outline.
static int chart_start(int camera, int view, int extent) {
    return ((camera + view / 2 + TILE / 2) / TILE) * TILE - extent / 2;
}

static Minimap minimap(const Picture *s, Camera *camera) {
    Camera chart = {chart_start(camera->left, VIEW_W, ROOM_W),
                    chart_start(camera->top, VIEW_H, ROOM_H)};
    camera->left -= chart.left;
    camera->top -= chart.top;
    if (s->full)
        return session_minimap(s->full, chart);
    TileSet active = {0}, loaded = {0};
    sim_include(&active, s->local->state.live);
    sim_include(&loaded, s->local->state.cached);
    return session_local_map(&s->frame, s->players, active, loaded, chart);
}

// The strip uses the same projected chunks, viewport and markers as the map.
static void draw_positions(SDL_Renderer *r, const Minimap *m, int camera) {
    color(r, 0x283450);
    SDL_RenderFillRect(r, &(SDL_FRect){0, TOP - 2, VIEW_W, 2});
    color(r, 0x385866);
    for (int col = 0; col < COLS; ++col) {
        int row = 0;
        while (row < ROWS && !sim_marked(&m->active, row * COLS + col))
            ++row;
        if (row == ROWS)
            continue;
        int left = col * VIEW_W / COLS, right = (col + 1) * VIEW_W / COLS;
        SDL_RenderFillRect(r, &(SDL_FRect){left, TOP - 2, right - left, 2});
    }
    color(r, 0x91a6bd);
    int left = camera * VIEW_W / ROOM_W, right = (camera + VIEW_W) * VIEW_W / ROOM_W;
    SDL_RenderFillRect(r, &(SDL_FRect){left, TOP - 2, right - left, 2});
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(m->slots & (1u << i)) || (unsigned)m->centers[i].x >= ROOM_W)
            continue;
        color(r, players[i]);
        SDL_RenderFillRect(r, &(SDL_FRect){m->centers[i].x * VIEW_W / ROOM_W - 1, TOP - 4, 3, 4});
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

static void map_outline(SDL_Renderer *r, SDL_Rect map, float scale, Camera view, int slot) {
    SDL_Rect area = {map.x + (int)SDL_floor(view.left * scale),
                     map.y + (int)SDL_floor(view.top * scale), (int)SDL_ceil(VIEW_W * scale),
                     (int)SDL_ceil(VIEW_H * scale)};
    SDL_Rect visible;
    if (SDL_GetRectIntersection(&area, &map, &visible)) {
        color(r, players[slot]);
        SDL_RenderRect(r, &(SDL_FRect){visible.x, visible.y, visible.w, visible.h});
    }
}

static void map_players(SDL_Renderer *r, const Minimap *m, Camera camera, int slot, SDL_Rect map,
                        float scale) {
    MapMarker markers[PLAYERS];
    int count = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(m->slots & (1u << i)))
            continue;
        if (slot < 0)
            slot = i; // Replay follows the first participating player.
        int x = m->centers[i].x, y = m->centers[i].y;
        if (i != slot)
            map_outline(r, map, scale, (Camera){x - VIEW_W / 2, y - VIEW_H / 2}, i);
        if (!in_world(x, y))
            continue;
        int index = count++;
        while (index > 0 && m->centers[markers[index - 1].slot].x > x) {
            markers[index] = markers[index - 1];
            --index;
        }
        markers[index] = (MapMarker){i, map.x + (int)(x * scale), map.y + (int)(y * scale)};
    }
    // Keep the eased local view on top when several outlines coincide.
    if (slot >= 0 && (m->slots & (1u << slot)))
        map_outline(r, map, scale, camera, slot);
    // The panel padding keeps the entire marker visible even at a world edge.
    space_markers(markers, count, map);
    for (int i = 0; i < count; ++i) {
        int x = markers[i].x, y = markers[i].y;
        color(r, 0x090d20);
        SDL_RenderFillRect(r, &(SDL_FRect){x - 2, y - 2, 5, 5});
        color(r, players[markers[i].slot]);
        SDL_RenderFillRect(r, &(SDL_FRect){x - 1, y - 1, 3, 3});
    }
}

static void draw_minimap(SDL_Renderer *r, const Minimap *m, Camera camera, int slot, bool local) {
    const uint32_t active = 0x418d92, sleeping = 0x283450;
    const float scale = SDL_min((float)MAP_W / ROOM_W, (float)MAP_H / ROOM_H);
    const int width = (int)SDL_round(ROOM_W * scale), height = (int)SDL_round(ROOM_H * scale);
    const int x = MAP_LEFT + MAP_PAD + (MAP_W - width) / 2;
    const int y = MAP_TOP + MAP_PAD + (MAP_H - height) / 2;
    color(r, 0x10162c);
    SDL_RenderFillRect(r, &minimap_panel);
    color(r, 0x60718d);
    SDL_RenderRect(r, &minimap_panel);
    float tile = TILE * scale;
    float gap = tile >= 3 ? 1 : 0;
    for (int t = 0; t < TILES; ++t) {
        if (!sim_marked(&m->loaded, t))
            continue;
        color(r, sim_marked(&m->active, t) ? active : sleeping);
        SDL_RenderFillRect(
            r, &(SDL_FRect){x + t % COLS * tile, y + t / COLS * tile, tile - gap, tile - gap});
    }
    map_players(r, m, camera, slot, (SDL_Rect){x, y, width, height}, scale);
    const int legend_x = MAP_LEFT + MAP_PAD, legend_y = MAP_TOP + MAP_PAD + MAP_H + 3;
    color(r, active);
    SDL_RenderFillRect(r, &(SDL_FRect){legend_x, legend_y, 7, 7});
    color(r, sleeping);
    SDL_RenderFillRect(r, &(SDL_FRect){legend_x + 68, legend_y, 7, 7});
    color(r, 0xc2cae0);
    SDL_RenderDebugText(r, legend_x + 11, legend_y, local ? "LIVE" : "ACTIVE");
    SDL_RenderDebugText(r, legend_x + 79, legend_y, local ? "CACHED" : "SLEEPING");
}

static void follow(View *v, const Stats *stats, const Picture *s) {
    const StreamView *local = s->local;
    Origin origin = local ? local->state.origin : s->full->origin;
    v->origin = origin;
    const Player *confirmed = local && stats->slot >= 0 ? &local->state.players[stats->slot] : NULL;
    uint64_t tick = s->frame.tick + (s->preview ? s->preview->count : 0);
    v->camera =
        motion_update(&v->motion, origin, stats->focus, tick, &s->frame, s->players, confirmed);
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
                                                : tools[in.tool - 1].color;
        for (int j = -radius; j <= radius; ++j)
            for (int i = -radius; i <= radius; ++i) {
                int x = in.x + i, y = in.y + j;
                int u = x - v->camera.left, w = y - v->camera.top;
                if (i * i + j * j > radius * radius || (unsigned)u >= VIEW_W ||
                    (unsigned)w >= VIEW_H || !in_world(x, y))
                    continue;
                Pixel target = sample(s, x, y);
                if (target.texel == LOADING_INK)
                    continue;
                if (erase || in.tool == IGNITE || target.material == AIR)
                    v->pixels[w][u] = blend(tint, v->pixels[w][u], 1, 2);
            }
    }
}

static bool draw(View *v, const Picture *s, Input held, const Stats *stats) {
    SDL_Renderer *r = v->renderer;
    follow(v, stats, s);
    bool station = stats->footprint || (s->local && s->local->station);
    v->map_visible = !v->hide_map && !station && (!stats->waiting || stats->verified);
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
    for (int y = v->camera.top; y < v->camera.top + VIEW_H; ++y)
        for (int x = v->camera.left; x < v->camera.left + VIEW_W; ++x) {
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
    if (placing && v->ctrl)
        in.controls |= BACKGROUND_PROP;
    PropShape shape = placing ? rigid_shape(in) : (PropShape){0};
    TextureId id = placing ? rigid_mask_id(shape) : 0;
    const Texture *mask = id ? stream_texture(v->textures, v->wanted, id) : NULL;
    // Keep just the bounding box while the exact footprint is unknown.
    bool pending = id && !mask;
    bool blocked = placing && in_room && !pending && placement_blocked(v, s, shape, mask);
    color(r, 0x0e1425);
    SDL_FRect room = {0, TOP, VIEW_W, VIEW_H};
    if (!SDL_UpdateTexture(v->texture, NULL, v->pixels, sizeof v->pixels[0]) ||
        !SDL_RenderClear(r) || !SDL_RenderTexture(r, v->texture, NULL, &room))
        return false;
    SDL_SetRenderClipRect(r, &(SDL_Rect){0, TOP, VIEW_W, VIEW_H});
    // Draw the local character last where the cloaks overlap.
    for (int i = 0; i < PLAYERS; ++i)
        if (i != stats->slot && s->players[i].spawned) {
            bool pickable = picking && !(blocked_players & (1u << i));
            avatar(r, s, i, false, v->motion.poses[i], pickable ? players[stats->slot] : 0x171128);
        }
    if (stats->slot >= 0 && s->players[stats->slot].spawned)
        avatar(r, s, stats->slot, true, v->motion.poses[stats->slot], 0x171128);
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
            cursor(r, sample, i, false, v->camera);
        else if (stats->demo && !view_holding(v) && sample.tool >= POUR_SAND &&
                 sample.tool <= POUR_OIL && !sample.action)
            cursor(r, sample, i, true, v->camera);
    }
    // Keep the local outline visible when two players aim at the same cell.
    if (stats->slot >= 0 && in_room) {
        if (placing) {
            shape.bounds.x -= v->camera.left;
            shape.bounds.y -= v->camera.top;
            preview(r, shape, mask, pending ? 0x99abc9 : blocked ? 0xff6356 : players[stats->slot]);
        } else
            cursor(r, in, stats->slot, false, v->camera);
    }
    SDL_SetRenderClipRect(r, NULL);
    color(r, 0x72ffdf);
    SDL_RenderDebugText(r, 8, 6, "PIXELFALL");
    color(r, 0xc2cae0);
    SDL_RenderDebugTextFormat(r, 99, 6, "%s%s   TICK %" PRIu64, stats->mode,
                              stats->demo ? " DEMO" : "", s->frame.tick);
    if (stats->slot >= 0) {
        color(r, players[stats->slot]);
        const char *tool = in.tool == ERASE       ? "ERASE"
                           : in.tool == SPAWN_BOX ? "BOX"
                                                  : tools[v->tool].label;
        const Player *p = &s->players[stats->slot];
        const char *state = p->flying ? "FLY" : p->grounded ? "LAND" : p->swimming ? "SWIM" : "AIR";
        // Reserve twelve characters for "BARREL 14x16" plus a gap before damage.
        enum { TOOL_X = 356 };
        SDL_RenderDebugTextFormat(r, 284, 6, "P%d %s", stats->slot + 1, state);
        color(r, 0xc2cae0);
        if (placing) {
            PropRect b = shape.bounds;
            if (blocked) {
                color(r, 0xff8264);
                SDL_RenderDebugText(r, TOOL_X, 6, "BLOCKED");
            } else
                SDL_RenderDebugTextFormat(r, TOOL_X, 6, "%.6s %dx%d", tool, b.width, b.height);
        } else if (in.tool == SPRAY) {
            SDL_RenderDebugTextFormat(r, TOOL_X, 6, "SPRAY %dx%d", SPRAY_W, SPRAY_H);
        } else if (in.tool == DRAG || in.tool == GRAB) {
            if (ready)
                color(r, players[stats->slot]);
            SDL_RenderDebugText(r, TOOL_X, 6,
                                rigid_holding(s->grips[stats->slot]) ? "HOLDING"
                                : ready                              ? "READY"
                                                                     : "GRAB");
        } else
            SDL_RenderDebugTextFormat(r, TOOL_X, 6, "%.6s R%d", tool, in.radius);
        color(r, p->burning ? 0xff8264 : 0x99abc9);
        SDL_RenderDebugTextFormat(r, 460, 6, "DMG %u", p->damage);
    }
    color(r, stats->waiting ? 0xffc662 : 0x99abc9);
    SDL_RenderDebugText(r, 536, 6,
                        stats->waiting ? "WAITING..."
                        : station      ? "F3  METRICS"
                                       : "M MAP F3 HUD");
    Camera viewport = v->camera;
    Minimap map = station ? (Minimap){0} : minimap(s, &viewport);
    if (!station && (stats->slot >= 0 || sim_count(&map.active)))
        draw_positions(r, &map, viewport.left);
    if (stats->slot >= 0) {
        draw_palette(v, in.tool, s->players[stats->slot].flying);
    } else {
        const char *status = stats->waiting && !stats->verified ? "WAITING FOR PEER" : "READ ONLY";
        color(r, 0xbccbe2);
        SDL_RenderDebugText(r, 8, BAR_TOP + 10, status);
        if (stats->footprint)
            SDL_RenderDebugTextFormat(r, 142, BAR_TOP + 10, "FOOTPRINT %u TILES   FROZEN %u PAGES",
                                      stats->footprint, stats->frozen);
        SDL_RenderDebugText(r, 566, BAR_TOP + 10, "ESC EXIT");
    }
    if (v->map_visible)
        draw_minimap(r, &map, viewport, stats->slot, s->local != NULL);
    if (v->stats) {
        int64_t left = (int64_t)v->origin.x + v->camera.left;
        int64_t world_top = (int64_t)v->origin.y + v->camera.top;
        // Keep a high-flying player and their arrow clear of the metrics.
        int height = stats->footprint ? 29 : 42;
        int top = v->map_visible ? MAP_TOP + (int)minimap_panel.h + 3 : TOP + 3;
        for (int i = 0; i < PLAYERS; ++i) {
            if (!s->frame.slots[i].radius || (stats->slot >= 0 && i != stats->slot))
                continue;
            int x = v->motion.poses[i].x;
            if (x > -PLAYER_W && x < VIEW_W && v->motion.poses[i].y < top - TOP + height + 9)
                top = BAR_TOP - height - 3;
        }
        color(r, 0x10162c);
        SDL_RenderFillRect(r, &(SDL_FRect){4, top, 632, height});
        color(r, 0xeaf1ff);
        if (s->local) {
            TileRect live = s->local->state.live, cache = s->local->state.cached;
            int n = (live.right - live.left) * (live.bottom - live.top);
            int total = (cache.right - cache.left) * (cache.bottom - cache.top);
            SDL_RenderDebugTextFormat(r, 8, top + 4,
                                      "STREAM TICK %" PRIu64 "  LIVE %d  CACHED %d  RTT %u ms",
                                      s->frame.tick, n, total - n, stats->rtt);
            SDL_RenderDebugTextFormat(r, 8, top + 17, "RX %" PRIu64 " B/s   UNCONFIRMED SAMPLES %u",
                                      stats->bytes_sec, s->preview->unconfirmed);
            SDL_RenderDebugTextFormat(r, 8, top + 30,
                                      "VIEW X %" PRId64 "..%" PRId64 " Y %" PRId64 "..%" PRId64,
                                      left, left + VIEW_W - 1, world_top, world_top + VIEW_H - 1);
            return SDL_RenderPresent(r);
        }
        if (stats->hash_state)
            SDL_RenderDebugTextFormat(r, 8, top + 4,
                                      "VERIFIED %" PRIu64 "  VIEW %" PRIu64 "  HASH %016" PRIx64,
                                      stats->verified, s->frame.tick, stats->digest);
        else
            SDL_RenderDebugTextFormat(r, 8, top + 4, "TICK %" PRIu64 "  VIEW %" PRIu64,
                                      stats->verified, s->frame.tick);
        SDL_RenderDebugTextFormat(
            r, 8, top + 17, "ACTIVE CELLS %d  STEP %u us  RTT %u ms  TX %" PRIu64 " B/s",
            s->full->active_cells, stats->step_us, stats->rtt, stats->bytes_sec);
        if (!stats->footprint) {
            unsigned count = sim_count(&s->full->active_tiles);
            SDL_RenderDebugTextFormat(
                r, 8, top + 30,
                "ACTIVE %u   VIEW X %" PRId64 "..%" PRId64 " Y %" PRId64 "..%" PRId64, count, left,
                left + VIEW_W - 1, world_top, world_top + VIEW_H - 1);
        }
    }
    return SDL_RenderPresent(r);
}

bool view_draw(View *v, const Snapshot *s, Input held, const Stats *stats) {
    Picture picture = {
        .full = s, .frame = s->frame, .players = s->players, .kicks = s->kicks, .grips = s->grips};
    return draw(v, &picture, held, stats);
}

bool view_stream(View *v, const StreamView *stream, const Prediction *pending, Input held,
                 const Stats *stats) {
    if (!stats->slot) {
        SDL_Renderer *r = v->renderer;
        color(r, 0x10162c);
        if (!SDL_RenderClear(r))
            return false;
        color(r, 0x72ffdf);
        SDL_RenderDebugText(r, VIEW_W / 2 - 36, HEIGHT_PX / 2 - 19, "PIXELFALL");
        color(r, 0xc2cae0);
        SDL_RenderDebugText(r, VIEW_W / 2 - 84, HEIGHT_PX / 2, "CONNECTING TO HOST...");
        SDL_RenderDebugText(r, VIEW_W / 2 - 32, HEIGHT_PX / 2 + 19, "ESC EXIT");
        return SDL_RenderPresent(r);
    }
    const StreamState *s = &stream->state;
    StreamPreview preview = {0};

    Picture picture = {.local = stream,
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
