#include "view.h"
#include "lobby.h"
#include "forecast.h"
#include "view_text.h"
#include "view_image.h"
#include "view_console.h"
#include "view_debug.h"
#include "game_input.h"
#include "game_helpers.h"
#include "game_play.h"
#include "log.h"
#include "minimap.h"
#include "motion.h"
#include "player.h"
#include "rigid.h"
#include "texture.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include <inttypes.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

enum {
    UNDERGROUND = SURFACE_Y + STATION_H,
    SKY_TOP = SURFACE_Y / 2,
    MAP_PAD = 4,
    MARKER_STEP = 6, // Five pixels of suit color and a one-pixel separator.
    ARROW_EMBERS = 4096,
    ARROW_EMBER_MAX_MS = 220
};
static const uint32_t players[] = {0x72ffdf, 0xff83c5, 0xffed71, 0xa7a3ff, 0xff995b};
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

typedef struct {
    SDL_Cursor *handle;
    int radius, size;
    uint32_t color, border;
    bool square;
} BrushCursor;

struct View {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture, *map_texture;
    Minimap map;
    const Materials *mat;
    const TextureCatalog *textures;
    TextureSet *wanted;
    Viewport requested, size; // Desired crop and the one available for presentation.
    Game *game;
    SDL_Keymod mods;
    const bool *keys; // SDL updates this array in place until SDL_Quit.
    int key_count;
    SDL_Cursor *cursors[SDL_SYSTEM_CURSOR_COUNT];
    BrushCursor brush;
    int cursor;
    size_t clip_capacity;
    SDL_Rect *clips; // Active prefix belongs to the current draw callback.
    SDL_Rect ime_area;
    int ime_cursor;
    ViewText text;
    ViewImages images;
    ViewConsole *panel; // Allocated on first F8. Scroll position survives closing.
    int captured_keys;
    bool captured[SDL_SCANCODE_COUNT], suppress_text, cursor_visible;
    SDL_MouseButtonFlags captured_buttons;
    SDL_Rect console_caret;
    // Rounding the height to whole cells costs at most half a row.
    uint32_t image[VIEW_AREA + VIEW_MAX_W / 2], sky_tint[SKY_H];
    uint32_t *pixels[VIEW_MAX_H];
    StreamManifest manifest;
    bool received_manifest;
    Origin origin; // Signed world coordinates of local cell (0, 0).
    Camera camera; // Origin of the last presented frame.
    Motion motion;
    StreamCorrection correction;
    Forecast *forecast;
    ArrowEmber embers[ARROW_EMBERS];
    size_t ember_count, ember_next;
    uint64_t ember_tick;
    SkyColumn sky_columns[VIEW_MAX_W];
    SkyRow sky_rows[VIEW_MAX_H];
    const uint8_t *sky_tiles[SKY_TILES];
    SDL_FPoint pointer;
    // Optionally refresh hit tests after presentation. Always report control changes
    // between frames. Network polling can run much faster than drawing.
    bool invalidated;
    bool refreshed, editable, flying;
    int slot;
    unsigned pending;
};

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

static bool refresh_pointer(View *v) {
    if (v->game->console_open)
        return true;
    float x, y;
    SDL_GetMouseState(&x, &y);
    return SDL_RenderCoordinatesFromWindow(v->renderer, x, y, &v->pointer.x, &v->pointer.y);
}

static View *local_view(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (!game->window || (!game->window_callback && !game->draw))
        luaL_error(L, "expected a local window callback");
    return game->window;
}

static const char *set_text_input(void *context, bool active) {
    View *v = context;
    if (v->game->console_open)
        return NULL;
    bool ok = active ? SDL_StartTextInput(v->window) : SDL_StopTextInput(v->window);
    return ok ? NULL : SDL_GetError();
}

static int window_result(lua_State *L, bool ok) {
    return ok ? 0 : luaL_error(L, "window: %s", SDL_GetError());
}

static int coordinate(lua_State *L, int i) {
    return game_play_integer(L, i, INT32_MIN, INT32_MAX);
}

static SDL_Rect rectangle(lua_State *L, int minimum) {
    return (SDL_Rect){coordinate(L, 1), coordinate(L, 2),
                      game_play_integer(L, 3, minimum, INT32_MAX),
                      game_play_integer(L, 4, minimum, INT32_MAX)};
}

static bool fits_int(float value) {
    return value >= INT32_MIN && (double)value <= INT32_MAX;
}

// SDL expects window coordinates, including letterboxing and display scaling.
static bool position_ime(View *v, SDL_Rect area, int offset, bool apply) {
    if (!area.w)
        return !apply || SDL_SetTextInputArea(v->window, NULL, 0);
    float left, top, right, bottom, cursor, cursor_y;
    if (!SDL_RenderCoordinatesToWindow(v->renderer, area.x, area.y, &left, &top) ||
        !SDL_RenderCoordinatesToWindow(v->renderer, (int64_t)area.x + area.w,
                                       (int64_t)area.y + area.h, &right, &bottom) ||
        !SDL_RenderCoordinatesToWindow(v->renderer, (int64_t)area.x + offset, area.y, &cursor,
                                       &cursor_y))
        return false;
    if (!fits_int(left) || !fits_int(top) || !fits_int(right) || !fits_int(bottom) ||
        !fits_int(right - left) || !fits_int(bottom - top) || !fits_int(cursor - left))
        return SDL_SetError("text input area out of range");
    SDL_Rect rect = {SDL_roundf(left), SDL_roundf(top), SDL_max(1, SDL_roundf(right - left)),
                     SDL_max(1, SDL_roundf(bottom - top))};
    return !apply || SDL_SetTextInputArea(v->window, &rect, SDL_roundf(cursor - left));
}

static int text_area(lua_State *L) {
    View *v = local_view(L);
    SDL_Rect area = {0};
    int offset = 0;
    if (lua_gettop(L)) {
        if (lua_gettop(L) != 5)
            return luaL_error(L, "expected x, y, width, height and cursor offset");
        area = rectangle(L, 1);
        offset = game_play_integer(L, 5, 0, area.w);
    }
    if (SDL_RectsEqual(&v->ime_area, &area) && v->ime_cursor == offset)
        return 0;
    // Validate even while the game field is hidden. A bad area must fail here,
    // while the script can handle the error, instead of when the console closes.
    if (!position_ime(v, area, offset, !v->game->console_open))
        return window_result(L, false);
    v->ime_area = area;
    v->ime_cursor = offset;
    return 0;
}

static int clear_composition(lua_State *L) {
    View *v = local_view(L);
    return window_result(L, v->game->console_open || SDL_ClearComposition(v->window));
}

static int copy_string(lua_State *L) {
    lua_pushstring(L, lua_touserdata(L, 1));
    return 1;
}

static int read_clipboard(lua_State *L) {
    // Protect the Lua allocation so the SDL-owned string is released even on error.
    lua_pushcfunction(L, copy_string);
    SDL_ClearError();
    char *text = SDL_GetClipboardText();
    if (!text || (!*text && *SDL_GetError())) {
        SDL_free(text);
        return window_result(L, false);
    }
    lua_pushlightuserdata(L, text);
    int status = lua_pcall(L, 1, 1, 0);
    SDL_free(text);
    return status ? lua_error(L) : 1;
}

static int key_down(lua_State *L) {
    View *v = local_view(L);
    SDL_Scancode key = SDL_GetScancodeFromName(game_text_string(L, 2, SIZE_MAX));
    luaL_argcheck(L, key != SDL_SCANCODE_UNKNOWN && (int)key < v->key_count, 2, "unknown scancode");
    lua_pushboolean(L, !v->game->console_open && key != SDL_SCANCODE_F8 && !v->captured[key] &&
                           v->keys[key] && SDL_GetKeyboardFocus() == v->window);
    return 1;
}

static int mouse_down(lua_State *L) {
    View *v = local_view(L);
    int button = game_play_integer(L, 2, 1, 32);
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(NULL, NULL);
    lua_pushboolean(L, !v->game->console_open &&
                           (buttons & ~v->captured_buttons & SDL_BUTTON_MASK(button)) &&
                           SDL_GetMouseFocus() == v->window);
    return 1;
}

static const char *const cursor_shapes[] = {
    "default",   "text",      "wait",      "crosshair",   "progress",  "nwse_resize", "nesw_resize",
    "ew_resize", "ns_resize", "move",      "not_allowed", "pointer",   "nw_resize",   "n_resize",
    "ne_resize", "e_resize",  "se_resize", "s_resize",    "sw_resize", "w_resize",    NULL};

static int read_window(lua_State *L) {
    const char *key = game_helpers_string(L, 2);
    // Missing optional callbacks and settings still read as nil outside a window callback.
    if (!key)
        return 0;
    if (!strcmp(key, "cursor")) {
        lua_pushstring(L, cursor_shapes[local_view(L)->cursor]);
    } else if (!strcmp(key, "cursor_visible")) {
        View *v = local_view(L);
        lua_pushboolean(L, v->game->console_open ? v->cursor_visible : SDL_CursorVisible());
    } else if (!strcmp(key, "capture_mouse")) {
        View *v = local_view(L);
        lua_pushboolean(L, !v->game->console_open &&
                               (SDL_GetWindowFlags(v->window) & SDL_WINDOW_MOUSE_CAPTURE));
    } else if (!strcmp(key, "clipboard")) {
        local_view(L);
        return read_clipboard(L);
    } else if (!strcmp(key, "has_clipboard_text")) {
        local_view(L);
        lua_pushboolean(L, SDL_HasClipboardText());
    } else {
        return 0;
    }
    return 1;
}

static int write_window(lua_State *L) {
    View *v = local_view(L);
    const char *key = game_helpers_string(L, 2);
    if (!key)
        return luaL_error(L, "expected a window field name");
    if (!strcmp(key, "cursor_visible")) {
        luaL_checktype(L, 3, LUA_TBOOLEAN);
        bool visible = lua_toboolean(L, 3);
        if (v->game->console_open) {
            v->cursor_visible = visible;
            return 0;
        }
        return window_result(L, visible == SDL_CursorVisible() ||
                                    (visible ? SDL_ShowCursor() : SDL_HideCursor()));
    }
    if (!strcmp(key, "capture_mouse")) {
        luaL_checktype(L, 3, LUA_TBOOLEAN);
        return window_result(L, v->game->console_open || SDL_CaptureMouse(lua_toboolean(L, 3)));
    }
    if (!strcmp(key, "clipboard"))
        return window_result(L, SDL_SetClipboardText(game_text_string(L, 3, SIZE_MAX)));
    if (strcmp(key, "cursor"))
        return luaL_error(L, "unknown or read-only window field '%s'", key);
    game_text_string(L, 3, SIZE_MAX);
    int shape = luaL_checkoption(L, 3, NULL, cursor_shapes);
    if (shape == v->cursor)
        return 0;
    if (!v->cursors[shape])
        v->cursors[shape] = SDL_CreateSystemCursor(shape);
    if (!v->cursors[shape] || (!v->game->console_open && !SDL_SetCursor(v->cursors[shape])))
        return window_result(L, false);
    v->cursor = shape;
    return 0;
}

static int register_window(lua_State *L) {
    Game *game = lua_touserdata(L, 1);
    static const luaL_Reg keys[] = {{"__index", key_down}, {NULL, NULL}};
    static const luaL_Reg buttons[] = {{"__index", mouse_down}, {NULL, NULL}};
    static const luaL_Reg functions[] = {
        {"text_area", text_area}, {"clear_composition", clear_composition}, {NULL, NULL}};
    game_push_namespace(L, "window");
    // Extend the startup namespace in place, including references held by scripts.
    if (!luaL_getmetafield(L, -1, "__index") || !lua_istable(L, -1))
        return luaL_error(L, "expected the window namespace");
    game_helpers_indexed(L, game, "key_down", keys);
    game_helpers_indexed(L, game, "mouse_down", buttons);
    lua_pushvalue(L, 1);
    luaL_setfuncs(L, functions, 1);
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_pushcclosure(L, read_window, 1);
    lua_setfield(L, -2, "__index");
    lua_pushvalue(L, 1);
    lua_pushcclosure(L, write_window, 1);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    return 0;
}

static bool resize(View *v, Viewport size) {
    if (size.width == v->size.width)
        return true;
    if (!SDL_SetRenderLogicalPresentation(v->renderer, size.width,
                                          v->game->top + size.height + v->game->bottom,
                                          SDL_LOGICAL_PRESENTATION_LETTERBOX))
        return false;
    v->console_caret = (SDL_Rect){0};
    if (!v->game->console_open && v->ime_area.w &&
        !position_ime(v, v->ime_area, v->ime_cursor, true))
        return false;
    v->size = size;
    for (int y = 0; y < size.height; ++y)
        v->pixels[y] = v->image + y * size.width;
    // A stream resize is applied only once the new crop is available.
    return SDL_GetMouseFocus() != v->window || refresh_pointer(v);
}

static View *open_window(const Game *game) {
    View *v = calloc(1, sizeof *v);
    if (!v)
        return NULL;
    if (!SDL_Init(SDL_INIT_VIDEO))
        goto fail;
    int width = VIEW_W * 2, height = VIEW_H * 2;
    if (game)
        height += (game->top + game->bottom) * 2;
    else {
        SDL_Rect bounds = {0, 0, 1152, 648};
        SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &bounds);
        width = SDL_min(1152, bounds.w);
        height = SDL_min(648, bounds.h);
    }
    v->window = SDL_CreateWindow(game ? game->title : "Pixelfall", width, height,
                                 SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!v->window)
        goto fail;
    v->renderer = SDL_CreateRenderer(v->window, "vulkan");
    if (!v->renderer)
        goto fail;
    SDL_PropertiesID properties_id = SDL_GetRendererProperties(v->renderer);
    VkInstance instance =
        SDL_GetPointerProperty(properties_id, SDL_PROP_RENDERER_VULKAN_INSTANCE_POINTER, NULL);
    VkPhysicalDevice device = SDL_GetPointerProperty(
        properties_id, SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER, NULL);
    PFN_vkGetInstanceProcAddr get_proc =
        (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!instance || !device || !get_proc) {
        SDL_SetError("Missing Vulkan instance, physical device or loader");
        goto fail;
    }
    PFN_vkGetPhysicalDeviceProperties get_properties =
        (PFN_vkGetPhysicalDeviceProperties)get_proc(instance, "vkGetPhysicalDeviceProperties");
    if (!get_properties) {
        SDL_SetError("Missing vkGetPhysicalDeviceProperties");
        goto fail;
    }
    VkPhysicalDeviceProperties properties;
    get_properties(device, &properties);
    log_write(LOG_INFO, "Vulkan device: %s", properties.deviceName);
    return v;
fail:
    log_write(LOG_ERROR, "View: %s", SDL_GetError());
    view_close(v);
    return NULL;
}

View *view_open_launcher(SDL_Renderer **renderer) {
    View *view = open_window(NULL);
    *renderer = view ? view->renderer : NULL;
    return view;
}

static const char *set_title(void *context, const char *title) {
    View *v = context;
    return SDL_SetWindowTitle(v->window, title) ? NULL : SDL_GetError();
}

// Keep keys and buttons held in the launcher or console private until release.
static void capture_held(View *v) {
    v->captured_keys = 0;
    for (int i = 0; i < v->key_count; ++i) {
        v->captured[i] = v->keys[i];
        v->captured_keys += v->captured[i];
    }
    v->captured_buttons = SDL_GetMouseState(NULL, NULL);
}

bool view_start(View **view, Game *game) {
    if (!game->interactive) {
        log_write(LOG_ERROR, "View requires an interactive game");
        return false;
    }
    const char *ime = game->draw_candidates    ? "composition,candidates"
                      : game->draw_composition ? "composition"
                                               : "none";
    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, ime);
    bool from_launcher = *view != NULL;
    if (!from_launcher && !(*view = open_window(game)))
        return false;
    View *v = *view;
    v->game = game;
    if (game->role == GAME_CLIENT && game->render_world) {
        v->forecast = calloc(1, sizeof *v->forecast);
        if (!v->forecast)
            return false;
    }
    v->textures = game->textures;
    v->mat = material_catalog(v->textures);
    v->wanted = game->role == GAME_CLIENT ? &game->wanted : NULL;
    stream_manifest(&v->manifest, v->textures);
    if (from_launcher &&
        (!SDL_SetWindowMinimumSize(v->window, 0, 0) || !SDL_SetWindowTitle(v->window, game->title)))
        goto fail;
    if (game->text_input && !SDL_StartTextInput(v->window))
        goto fail;
    if (game->render_world) {
        // Allocate once and stream only the active subrectangle on each draw.
        v->texture = SDL_CreateTexture(v->renderer, SDL_PIXELFORMAT_XRGB8888,
                                       SDL_TEXTUREACCESS_STREAMING, VIEW_MAX_W, VIEW_MAX_H);
        if (!v->texture || !SDL_SetTextureScaleMode(v->texture, SDL_SCALEMODE_NEAREST))
            goto fail;
    }
    v->map_texture = SDL_CreateTexture(v->renderer, SDL_PIXELFORMAT_XRGB8888,
                                       SDL_TEXTUREACCESS_STREAMING, MAP_W, MAP_H);
    int width, height;
    if (!v->map_texture || !SDL_SetTextureScaleMode(v->map_texture, SDL_SCALEMODE_NEAREST) ||
        !SDL_GetRenderOutputSize(v->renderer, &width, &height))
        goto fail;
    v->keys = SDL_GetKeyboardState(&v->key_count);
    v->key_count = SDL_min(v->key_count, SDL_SCANCODE_COUNT);
    if (from_launcher)
        capture_held(v);
    v->camera.top = SURFACE_Y;
    v->pointer = (SDL_FPoint){-1, -1};
    v->requested = motion_viewport(width, height, game->top + game->bottom);
    if (!resize(v, v->requested))
        goto fail;
    for (int row = 0; row < SKY_H; ++row)
        v->sky_tint[row] = sky_color(row - SKY_ORIGIN);
    if (!game_local_call(game, register_window, game))
        return false;
    game->set_text_input = set_text_input;
    return game_bind_window(game, set_title, v);
fail:
    log_write(LOG_ERROR, "View: %s", SDL_GetError());
    return false;
}

void view_detach(View *v) {
    if (!v->game)
        return;
    v->game->console_open = false;
    v->game->set_title = NULL;
    v->game->set_text_input = NULL;
    v->game->window = NULL;
    free(v->forecast);
    free(v->clips);
    if (v->panel) {
        view_console_close(v->panel);
        free(v->panel);
    }
    view_text_close(&v->text);
    view_image_close(&v->images);
    if (v->cursors[v->cursor] || v->brush.handle)
        SDL_SetCursor(SDL_GetDefaultCursor());
    if (v->brush.handle)
        SDL_DestroyCursor(v->brush.handle);
    for (int i = 0; i < SDL_SYSTEM_CURSOR_COUNT; ++i)
        if (v->cursors[i])
            SDL_DestroyCursor(v->cursors[i]);
    minimap_close(&v->map);
    SDL_DestroyTexture(v->map_texture);
    SDL_DestroyTexture(v->texture);
    if (v->window && SDL_TextInputActive(v->window))
        SDL_StopTextInput(v->window);
    SDL_CaptureMouse(false);
    SDL_ShowCursor();
    SDL_Window *window = v->window;
    SDL_Renderer *renderer = v->renderer;
    memset(v, 0, sizeof *v);
    v->window = window;
    v->renderer = renderer;
}

void view_close(View *v) {
    view_detach(v);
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

static bool event(View *v, GameLocal *local, GameEvent e, bool *quit) {
    e.time_ms = SDL_GetTicks();
    e.focused = !v->game->console_open && SDL_GetKeyboardFocus() == v->window;
    e.caps_lock = v->mods & SDL_KMOD_CAPS;
    e.num_lock = v->mods & SDL_KMOD_NUM;
    e.shift = v->mods & SDL_KMOD_SHIFT;
    e.ctrl = v->mods & SDL_KMOD_CTRL;
    e.alt = v->mods & SDL_KMOD_ALT;
    e.gui = v->mods & SDL_KMOD_GUI;
    e.x = v->pointer.x;
    e.y = v->pointer.y;
    e.camera = v->camera;
    e.origin = v->origin;
    e.size = v->size;
    return game_local_event(local, &e, quit);
}

static bool toggle_console(View *v, GameLocal *local, bool *quit) {
    if (!v->panel) {
        if (!console_get(v->game))
            return SDL_OutOfMemory();
        v->panel = calloc(1, sizeof *v->panel);
        if (!v->panel)
            return SDL_OutOfMemory();
    }
    if (SDL_TextInputActive(v->window) && !SDL_ClearComposition(v->window))
        return false;
    v->game->console_open = !v->game->console_open;
    v->panel->blink = SDL_GetTicks();
    v->panel->composition[0] = 0;
    v->panel->dragging = false;
    v->console_caret = (SDL_Rect){0};
    v->mods = 0;
    if (v->game->console_open) {
        // The blur releases any previous game controls. Do not reintroduce
        // them via polling or repeats when the panel closes.
        capture_held(v);
        v->pointer = (SDL_FPoint){-1, -1};
        v->cursor_visible = SDL_CursorVisible();
        if (((SDL_GetWindowFlags(v->window) & SDL_WINDOW_MOUSE_CAPTURE) &&
             !SDL_CaptureMouse(false)) ||
            !SDL_ShowCursor() || !SDL_SetCursor(SDL_GetDefaultCursor()) ||
            !SDL_StartTextInput(v->window))
            return false;
        return event(v, local, (GameEvent){.kind = "blur"}, quit);
    }
    view_console_close(v->panel);
    if ((!v->game->text_input && !SDL_StopTextInput(v->window)) ||
        !position_ime(v, v->ime_area, v->ime_cursor, true) ||
        !SDL_SetCursor(v->cursors[v->cursor] ? v->cursors[v->cursor] : SDL_GetDefaultCursor()) ||
        (!v->cursor_visible && !SDL_HideCursor()) ||
        (SDL_GetMouseFocus() == v->window && !refresh_pointer(v)))
        return false;
    v->refreshed = false;
    return event(v, local, (GameEvent){.kind = "focus"}, quit);
}

// A press owned by the console stays private through repeat and release,
// even when the user closes the panel before letting go.
static bool captured(View *v, const SDL_Event *e) {
    bool open = v->game->console_open;
    if (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP) {
        SDL_Scancode key = e->key.scancode;
        if ((unsigned)key >= SDL_SCANCODE_COUNT)
            return false;
        v->captured_keys -= v->captured[key];
        if (e->key.down && !e->key.repeat)
            v->captured[key] = open;
        bool held = v->captured[key];
        if (!e->key.down)
            v->captured[key] = false;
        v->captured_keys += v->captured[key];
        v->suppress_text = held && e->key.down && e->key.repeat;
        return held;
    }
    if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_UP) {
        if (!e->button.button || e->button.button > 32)
            return false;
        SDL_MouseButtonFlags bit = SDL_BUTTON_MASK(e->button.button);
        if (e->button.down) {
            v->captured_buttons &= ~bit;
            if (open)
                v->captured_buttons |= bit;
        }
        bool held = v->captured_buttons & bit;
        if (!e->button.down)
            v->captured_buttons &= ~bit;
        return held;
    }
    return v->suppress_text && e->type == SDL_EVENT_TEXT_INPUT;
}

static SDL_Keymod game_modifiers(const View *v, SDL_Keymod mods) {
    if (!v->captured_keys)
        return mods;
    static const SDL_Keymod flags[] = {SDL_KMOD_LCTRL, SDL_KMOD_LSHIFT, SDL_KMOD_LALT,
                                       SDL_KMOD_LGUI,  SDL_KMOD_RCTRL,  SDL_KMOD_RSHIFT,
                                       SDL_KMOD_RALT,  SDL_KMOD_RGUI};
    for (size_t i = 0; i < SDL_arraysize(flags); ++i)
        if (v->captured[SDL_SCANCODE_LCTRL + i])
            mods &= ~flags[i];
    return mods;
}

bool view_poll(View *v, GameLocal local, bool *quit) {
    // A stream can arrive while the connecting screen is still visible.
    // Wait for a displayed camera before accepting edits from window events.
    // Sampling can begin before the first presentation.
    if (!v->motion.ready)
        local.press = NULL;
    bool editable = local.press != NULL;
    if (*quit || (!v->game->console_open &&
                  (!v->refreshed || v->slot != local.slot || v->editable != editable ||
                   v->pending != local.pending || v->flying != local.flying))) {
        v->invalidated = true;
        v->refreshed = true;
        v->slot = local.slot;
        v->editable = editable;
        v->pending = local.pending;
        v->flying = local.flying;
        if (!event(v, &local, (GameEvent){.kind = *quit ? "shutdown" : "refresh"}, quit))
            return false;
    }
    SDL_Event e;
    while (!*quit && SDL_PollEvent(&e)) {
        v->invalidated = true;
        GameEvent input = {0};
        if ((e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
             e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_MOUSE_WHEEL) &&
            !SDL_ConvertEventToRenderCoordinates(v->renderer, &e))
            goto fail;
        bool filtering = v->game->console_open || v->captured_keys || v->captured_buttons;
        bool held = filtering && captured(v, &e);
        if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) &&
            (e.key.scancode == SDL_SCANCODE_F8 ||
             (v->game->console_open && e.key.scancode == SDL_SCANCODE_ESCAPE &&
              !*v->panel->composition))) {
            if (e.key.down && !e.key.repeat && !toggle_console(v, &local, quit))
                goto fail;
            continue;
        }
        if (v->game->console_open && e.type != SDL_EVENT_QUIT &&
            e.type != SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE) {
                if (!SDL_ClearComposition(v->window))
                    goto fail;
                v->panel->composition[0] = 0;
            } else
                view_console_event(v->panel, local, &e);
            continue;
        }
        if (held)
            continue;
        switch (e.type) {
        case SDL_EVENT_QUIT:
            input.kind = "shutdown";
            *quit = true;
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            input.kind = e.key.down ? "key_down" : "key_up";
            input.code = e.key.scancode;
            input.key = SDL_GetScancodeName(e.key.scancode);
            input.symbol = SDL_GetKeyName(e.key.key);
            input.repeated = e.key.repeat;
            v->mods = game_modifiers(v, e.key.mod);
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (!v->game->text_input)
                continue;
            input.kind = "text";
            input.text = e.text.text;
            break;
        case SDL_EVENT_TEXT_EDITING:
            if (!v->game->text_input)
                continue;
            input.kind = "text_editing";
            input.text = e.edit.text;
            input.start = e.edit.start;
            input.length = e.edit.length;
            break;
        case SDL_EVENT_TEXT_EDITING_CANDIDATES:
            if (!v->game->text_input)
                continue;
            input.kind = "text_candidates";
            input.candidates = e.edit_candidates.candidates;
            input.candidate_count = e.edit_candidates.num_candidates;
            input.selected = e.edit_candidates.selected_candidate;
            input.horizontal = e.edit_candidates.horizontal;
            break;
        case SDL_EVENT_CLIPBOARD_UPDATE:
            input.kind = "clipboard";
            break;
        case SDL_EVENT_KEYMAP_CHANGED:
            input.kind = "keymap";
            break;
        case SDL_EVENT_MOUSE_MOTION:
            input.kind = "motion";
            input.dx = e.motion.xrel;
            input.dy = e.motion.yrel;
            v->pointer = (SDL_FPoint){e.motion.x, e.motion.y};
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            input.kind = e.button.down ? "button_down" : "button_up";
            input.button = e.button.button;
            input.clicks = e.button.clicks;
            v->pointer = (SDL_FPoint){e.button.x, e.button.y};
            break;
        case SDL_EVENT_MOUSE_WHEEL: {
            input.kind = "wheel";
            int sign = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
            input.dx = sign * e.wheel.x;
            input.dy = sign * e.wheel.y;
            v->pointer = (SDL_FPoint){e.wheel.mouse_x, e.wheel.mouse_y};
            break;
        }
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                input.kind = "resize";
                v->console_caret = (SDL_Rect){0};
                if (!v->game->console_open && v->ime_area.w &&
                    !position_ime(v, v->ime_area, v->ime_cursor, true))
                    goto fail;
                if (e.window.data1 > 0 && e.window.data2 > 0)
                    v->requested = motion_viewport(e.window.data1, e.window.data2,
                                                   v->game->top + v->game->bottom);
            } else if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                input.kind = "focus";
                v->mods = game_modifiers(v, SDL_GetModState());
            } else
                input.kind = "enter";
            if (SDL_GetMouseFocus() == v->window && !refresh_pointer(v))
                goto fail;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            input.kind = e.type == SDL_EVENT_WINDOW_FOCUS_LOST ? "blur" : "leave";
            if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST)
                v->mods = 0;
            v->pointer = (SDL_FPoint){-1, -1};
            break;
        default:
            continue;
        }
        if (!event(v, &local, input, quit))
            return false;
    }
    return true;
fail:
    log_write(LOG_ERROR, "Window input update failed: %s", SDL_GetError());
    return false;
}

// Derive each effect once per picture, outside the pixel loops.
typedef struct {
    uint64_t embers, material, sparks, flicker, tips;
} ViewSeeds;

static ViewSeeds view_seeds(uint64_t view, uint64_t tick) {
    return (ViewSeeds){
        .embers = seed_word(seed_word(view, 1), tick),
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
    const Forecast *forecast;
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

static inline const StreamTile *live_tile(const Picture *s, int x, int y) {
    const StreamView *view = s->local;
    if (!stream_contains(view->state.live, x / TILE, y / TILE))
        return NULL;
    return forecast_tile(s->forecast, view, stream_index(x / TILE, y / TILE));
}

// Resolve the tile and its masks once per visible row. Uniform stream
// tiles have no texel page. A missing live tile still samples as rock.
typedef struct {
    const uint8_t *cells;
    const Texel *texels;
    Texel uniform;
    uint64_t pickable, airborne, foreground, background;
} PixelRow;

static inline PixelRow pixel_row(const Picture *s, int x, int y) {
    int row = y % TILE, start = row * TILE;
    if (s->local) {
        const StreamTile *t = live_tile(s, x, y);
        if (!t)
            return (PixelRow){0};
        return (PixelRow){t->cells + start,
                          t->art <= LOADING_INK ? NULL : t->texels + start,
                          t->art,
                          t->pickable[row],
                          t->airborne[row],
                          t->foreground[row],
                          t->background[row]};
    }
    const RigidOverlay *o = &s->full->overlay;
    int t = sim_tile(x, y), mask = t * TILE + row;
    return (PixelRow){s->full->cells[t] + start,
                      art_read(&o->texel, t) + start,
                      0,
                      o->pickable[mask],
                      o->airborne[mask],
                      o->foreground[mask],
                      o->background[mask]};
}

static inline Pixel row_pixel(const PixelRow *row, int i) {
    if (!row->cells)
        return (Pixel){.material = BARRIER};
    uint64_t bit = UINT64_C(1) << i;
    return (Pixel){row->texels ? row->texels[i] : row->uniform,
                   row->cells[i],
                   row->pickable & bit,
                   row->airborne & bit,
                   row->foreground & bit,
                   row->background & bit};
}

static inline Pixel sample(const Picture *s, int x, int y) {
    PixelRow row = pixel_row(s, x, y);
    return row_pixel(&row, x % TILE);
}

// Neighbor shading only needs the material. Skip the art and four hit masks.
static uint8_t pixel(const Picture *s, int x, int y) {
    if (s->local) {
        const StreamTile *t = live_tile(s, x, y);
        return t ? t->cells[sim_index(x, y)] : BARRIER;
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
        if (material_solid(v->mat, cell.material) ||
            (cell.texel >= ARROW_FEATHER && cell.texel <= ARROW_LAST_INK))
            continue;
        uint32_t spark = blend(0xffea91, 0xff4921, age, life);
        v->pixels[j][u] = blend(v->pixels[j][u], spark, life - age, life);
    }
}

static int pattern_group(int x, int period) {
    return x / period - (x % period < 0);
}

static uint8_t picture_ink(const View *v, const Picture *s, Texel ref) {
    const SkinCache *skins = s->local ? &s->local->skins : &s->full->overlay.skins;
    return skin_resolve(skins, v->textures, ref);
}

static uint32_t fire_color(const Picture *s, uint32_t rgb, unsigned noise) {
    return blend(rgb, 0xffed83, (noise + s->frame.tick / 3) % 6, 7);
}

static uint32_t background_prop(const View *v, const Picture *s, int x, int y, Texel ref) {
    if (!ref) {
        const Material *fire = &v->mat->cells[v->mat->flame];
        unsigned noise = seed_xy(s->seeds.material, v->origin.x + x, v->origin.y + y);
        return blend(sky(v, x, y), fire_color(s, fire->color, noise), fire->alpha, 255);
    }
    uint8_t c = ref >= BARE_INK && ref < BARE_INK + PROP_STEP ? ref - BARE_INK : v->mat->prop;
    const Material *a = &v->mat->cells[c];
    uint8_t ink = ref >= BARE_INK && ref < BARE_INK + PROP_STEP ? 0 : picture_ink(v, s, ref);
    bool surface = !y || !sample(s, x, y - 1).background;
    if (surface && ink >= GRAIN_EDGE && ink <= GRAIN_GOLD)
        ink = GRAIN_LIGHT;
    uint32_t rgb = ink                                   ? texture_color(ink)
                   : surface && a->surface != UINT32_MAX ? a->surface
                                                         : a->color;
    return blend(sky(v, x, y), blend(rgb, 0x10162c, 1, 3), a->alpha, 255);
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
    const Material *a = &v->mat->cells[c];
    if (c == BARRIER)
        return (x + y) % 16 < 4 ? 0x293854 : 0x1d2941;
    bool cut = a->kind == SOLID && texture_cut(cell.texel);
    if (cut)
        a = &v->mat->cells[(uint8_t)cell.texel];
    uint8_t ink = a->kind == SOLID && !cut ? picture_ink(v, s, cell.texel) : 0;
    uint32_t rgb = a->color;
    if (ink)
        rgb = texture_color(surface && ink >= GRAIN_EDGE && ink <= GRAIN_GOLD ? GRAIN_LIGHT : ink);
    else if (material_flame(v->mat, c))
        rgb = fire_color(s, rgb, n);
    else if (surface)
        rgb = a->surface == UINT32_MAX ? blend(rgb, 0xe2fcff, 1, 3) : a->surface;
    else if (a->kind == SOLID) {
        uint8_t shade =
            cut ? 1 + (cell.texel - CUT_INK) / 256 : texture_pattern(a->pattern, wx, wy, n);
        if (shade == PATTERN_LINE)
            rgb = a->pattern == PATTERN_BRICK ? blend(rgb, 0x10162c, 2, 5)
                                              : blend(rgb, 0x46283c, 1, 2);
        else
            rgb = blend(rgb, (shade - 1) % 2 ? 0xffffff : 0x10162c, shade - 1, 24);
    } else if (a->kind == LIQUID && (n + s->frame.tick / 4) % 99 == 0)
        rgb = blend(rgb, 0xffffff, 1, 4);
    else if (a->kind != LIQUID)
        rgb = blend(rgb, n % 2 ? 0xffffff : 0x10162c, n % 4, 24);
    if (a->alpha == 255)
        return rgb;
    uint32_t behind = cell.background ? background_prop(v, s, x, y, cell.texel) : sky(v, x, y);
    return blend(behind, rgb, a->alpha, 255);
}

static void color(SDL_Renderer *r, uint32_t rgb) {
    SDL_SetRenderDrawColor(r, rgb >> 16, rgb >> 8, rgb, 255);
}

// Mark the cells that prevent placement, leaving open space and the inside
// of a hull visible. Airborne drops only decorate the displayed grid.
static bool placement_blocked(View *v, const Picture *s, PropShape shape, const Texture *mask,
                              uint32_t first, uint32_t second) {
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
                              rigid_can_place(v->mat, shape, target.material)))
                continue;
            blocked = true;
            if (!in_view(v, x - v->camera.left, y - v->camera.top))
                continue;
            uint32_t stripe = (x + y) % 4 < 2 ? first : second;
            v->pixels[y - v->camera.top][x - v->camera.left] =
                blend(v->pixels[y - v->camera.top][x - v->camera.left], stripe, 3, 4);
        }
    return blocked;
}

// Show only the ink that would land on the displayed surfaces.
static void paint_preview(View *v, const Picture *s, Input in) {
    bool spray = in.op == SPRAY;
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
            if (material_solid(v->mat, target.material) || (target.background && target.texel))
                v->pixels[y - v->camera.top][x - v->camera.left] = blend(
                    v->pixels[y - v->camera.top][x - v->camera.left], texture_color(ink), 2, 3);
        }
}

static void preview(SDL_Renderer *r, PropShape shape, const Texture *mask, uint32_t outline,
                    uint32_t shadow) {
    PropRect b = shape.bounds;
    for (int d = 1; d >= 0; --d) {
        color(r, d ? shadow : outline);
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
                        r, &(SDL_FRect){b.x + x - d, b.y + y - d, 1 + 2 * d, 1 + 2 * d});
                }
            continue;
        }
        SDL_RenderRect(r, &(SDL_FRect){b.x - d, b.y - d, b.width + 2 * d, b.height + 2 * d});
    }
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
    int x = pose.x, y = pose.y + view->game->top;
    uint64_t tick = local && s->local ? view->motion.tick : s->frame.tick;
    uint32_t suit = p->burning ? 0xff693b : players[slot];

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
        int length = 1 + (tick / 4) % 2;
        color(r, suit);
        SDL_RenderFillRect(r, &(SDL_FRect){x, y + 11, 1, length});
        SDL_RenderFillRect(r, &(SDL_FRect){x + 5, y + 11, 1, length});
    }
}

// Short flickering tips above exposed fire stop at material in their layer or in front.
static void flames(View *v, const Picture *s, int x, int y, bool background) {
    unsigned t = s->frame.tick / 5;
    int wx = v->origin.x + x;
    unsigned flicker = seed_xy(s->seeds.flicker, pattern_group(wx, 9), t);
    int center = 3 + flicker % 3;
    int peak = 7 + (flicker >> 8) % 10;
    int h =
        3 + peak * (5 - abs(pattern_index(wx, 9) - center)) / 5 + seed_xy(s->seeds.tips, wx, t) % 3;
    for (int i = 1; i <= h && i <= y && i <= y - v->camera.top; ++i) {
        Pixel above = sample(s, x, y - i);
        if (above.material != AIR || (background && above.background))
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
    Pixel cell = sample(s, x, y);
    if (cell.foreground || cell.background)
        return cell.pickable;
    for (int dy = -RIGID_GRAB_RADIUS; dy <= RIGID_GRAB_RADIUS; ++dy)
        for (int dx = -RIGID_GRAB_RADIUS; dx <= RIGID_GRAB_RADIUS; ++dx)
            if (dx * dx + dy * dy <= RIGID_GRAB_RADIUS * RIGID_GRAB_RADIUS &&
                in_world(x + dx, y + dy) && sample(s, x + dx, y + dy).pickable)
                return true;
    return false;
}

// Keep the wider horizontal strip and the terrain canvas centered on the same map pixel.
static MapPlayers positions(const View *v, const Picture *s, Camera *camera) {
    Camera chart = {(v->map.center.x - MAP_W / 2) * (int64_t)MAP_SCALE - v->origin.x,
                    (v->map.center.y - MAP_H / 2) * (int64_t)MAP_SCALE - v->origin.y};
    camera->left -= chart.left;
    camera->top -= chart.top;
    return s->full ? session_map_players(s->full, chart) : session_local_players(s->players, chart);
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

static bool map_players(const View *v, const MapPlayers *m, Camera camera, const Stats *stats,
                        SDL_Rect map) {
    SDL_Renderer *r = v->renderer;
    int slot = stats->focus;
    MapMarker markers[PLAYERS];
    int count = 0;
    SDL_Rect previous, clip = map;
    bool clipped = SDL_RenderClipEnabled(r);
    if (clipped && !SDL_GetRenderClipRect(r, &previous))
        return false;
    // Limit viewport brackets to the chart. Markers can extend into its padding,
    // but every part of the panel must still respect the caller's clip.
    if (clipped && !SDL_GetRectIntersection(&map, &previous, &clip))
        clip = (SDL_Rect){0};
    if (!SDL_SetRenderClipRect(r, &clip))
        return false;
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
    if ((unsigned)slot < PLAYERS && (stats->camera.mode || (m->slots & (1u << slot))))
        map_outline(r, map, camera, v->size, slot);
    if (!SDL_SetRenderClipRect(r, clipped ? &previous : NULL))
        return false;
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
    return true;
}

static bool draw_minimap(View *v, const MapPlayers *m, Camera camera, const Stats *stats,
                         SDL_FRect panel) {
    SDL_Renderer *r = v->renderer;
    if (minimap_render(&v->map, v->mat) &&
        !SDL_UpdateTexture(v->map_texture, NULL, v->map.pixels, sizeof v->map.pixels[0]))
        return false;
    SDL_Rect map = {(int)panel.x + MAP_PAD, (int)panel.y + MAP_PAD, MAP_W, MAP_H};
    color(r, 0x080d1b);
    SDL_RenderFillRect(r, &panel);
    color(r, 0x526582);
    SDL_RenderRect(r, &(SDL_FRect){panel.x + 1, panel.y + 1, panel.w - 2, panel.h - 2});
    corners(r, (SDL_Rect){map.x - 3, map.y - 3, MAP_W + 6, MAP_H + 6}, 9, 0xffcc72);
    if (!SDL_RenderTexture(r, v->map_texture, NULL, &(SDL_FRect){map.x, map.y, map.w, map.h}))
        return false;
    return map_players(v, m, camera, stats, map);
}

static void follow(View *v, const Stats *stats, const Picture *s) {
    const StreamView *local = s->local;
    Origin origin = local ? local->state.origin : s->full->origin;
    v->origin = origin;
    int focus = stats->focus;
    if (stats->camera.mode == CAMERA_FREE) {
        focus = MOTION_FREE;
        v->motion.free_crop = session_free_camera(origin, stats->camera.center);
    } else if (stats->camera.mode && s->players[stats->camera.mode - 1].spawned)
        focus = stats->camera.mode - 1;
    const Player *confirmed =
        local && (unsigned)focus < PLAYERS ? &local->state.players[focus] : NULL;
    // The host can acknowledge zero or several inputs in one tick. Advance
    // local camera easing at the same rate as solo play through those bursts.
    Frame frame = s->frame;
    if (local && focus >= 0 && focus == stats->slot)
        frame.tick = stats->local_tick;
    v->camera = motion_update(&v->motion, origin, focus, &frame, s->players, confirmed, v->size);
}

// Lua receives copied frame data. Closures keep only the stable Game pointer,
// never a frame, a renderer or an address on the C stack.
typedef struct ViewDraw {
    View *view;
    const Picture *picture;
    const Stats *stats;
    bool preview, brush;
    size_t clip_count;
    uint32_t outlines[PLAYERS];
} ViewDraw;

static ViewDraw *drawing(lua_State *L, bool before_upload) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (!game->draw || game->draw->preview != before_upload)
        luaL_error(L, "drawing outside the active callback");
    return game->draw;
}

static uint32_t rgb(lua_State *L, int i) {
    return game_play_integer(L, i, 0, 0xffffff);
}

static bool boolean(lua_State *L, int i) {
    luaL_checktype(L, i, LUA_TBOOLEAN);
    return lua_toboolean(L, i);
}

static int render_result(lua_State *L, bool ok) {
    return ok ? 0 : luaL_error(L, "draw failed: %s", SDL_GetError());
}

// Match ui.ring's last pixel inside the disk along the longer axis.
static bool cursor_edge(int x, int y, int radius, bool square) {
    int outer = SDL_max(abs(x), abs(y));
    if (square)
        return outer == radius;
    int remaining = radius * radius - x * x - y * y;
    return remaining >= 0 && remaining <= 2 * outer;
}

static SDL_Cursor *create_brush(const BrushCursor *brush) {
    int size = brush->size, r = brush->radius;
    SDL_Surface *surface = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_ARGB8888);
    if (!surface)
        return NULL;
    // Nearest-neighbor scale from logical cells to the window's pixel grid.
    for (int y = 0; y < size; ++y) {
        uint32_t *row = (uint32_t *)((uint8_t *)surface->pixels + y * surface->pitch);
        int dy = (2 * y + 1) * (2 * r + 3) / (2 * size) - r - 1;
        for (int x = 0; x < size; ++x) {
            int dx = (2 * x + 1) * (2 * r + 3) / (2 * size) - r - 1;
            if (cursor_edge(dx, dy, r, brush->square))
                row[x] = 0xff000000 | brush->color;
            else if (cursor_edge(dx, dy, r + 1, brush->square))
                row[x] = 0xff000000 | brush->border;
            else
                row[x] = 0;
        }
    }
    SDL_Cursor *cursor = SDL_CreateColorCursor(surface, size / 2, size / 2);
    SDL_DestroySurface(surface);
    return cursor;
}

static bool set_brush(View *v, BrushCursor brush) {
    SDL_FRect area;
    if (v->game->console_open || !SDL_GetRenderLogicalPresentationRect(v->renderer, &area))
        return false;
    float size = (2 * brush.radius + 3) * area.w / v->size.width;
    if (size <= 0 || size > 256)
        return false;
    // Downsampling a one-pixel outline can drop it entirely in a small window.
    brush.size = SDL_max(3, (int)SDL_roundf(size));
    brush.radius = SDL_min(brush.radius, (brush.size - 3) / 2);
    BrushCursor *old = &v->brush;
    if (old->handle && old->radius == brush.radius && old->size == brush.size &&
        old->color == brush.color && old->border == brush.border && old->square == brush.square)
        return SDL_GetCursor() == old->handle || SDL_SetCursor(old->handle);
    brush.handle = create_brush(&brush);
    if (!brush.handle)
        return false;
    if (!SDL_SetCursor(brush.handle)) {
        SDL_DestroyCursor(brush.handle);
        return false;
    }
    if (old->handle)
        SDL_DestroyCursor(old->handle);
    *old = brush;
    return true;
}

static int ui_cursor(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    BrushCursor brush = {.radius = game_play_integer(L, 1, 0, 32),
                         .color = rgb(L, 2),
                         .border = rgb(L, 3),
                         .square = !lua_isnoneornil(L, 4) && boolean(L, 4)};
    d->brush = set_brush(d->view, brush);
    lua_pushboolean(L, d->brush);
    return 1;
}

static SDL_Rect draw_area(const ViewDraw *d) {
    const View *v = d->view;
    if (d->clip_count)
        return v->clips[d->clip_count - 1];
    return (SDL_Rect){0, 0, v->size.width, v->game->top + v->size.height + v->game->bottom};
}

// An input rectangle's exclusive end can exceed INT32_MAX. Only pass the
// intersection with the logical canvas to SDL's integer clip operations.
static SDL_Rect clipped(const ViewDraw *d, SDL_Rect b) {
    SDL_Rect area = draw_area(d);
    int left = SDL_max(area.x, b.x), top = SDL_max(area.y, b.y);
    int right = SDL_min(area.x + area.w, (int64_t)b.x + b.w);
    int bottom = SDL_min(area.y + area.h, (int64_t)b.y + b.h);
    if (right <= left || bottom <= top)
        return (SDL_Rect){0};
    return (SDL_Rect){left, top, right - left, bottom - top};
}

static int ui_rect(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    SDL_Renderer *r = d->view->renderer;
    SDL_Rect b = rectangle(L, 0);
    color(r, rgb(L, 5));
    bool outline = !lua_isnoneornil(L, 6) && boolean(L, 6);
    SDL_Rect a = clipped(d, b);
    if (!a.w)
        return 0;
    SDL_FRect area = {a.x, a.y, a.w, a.h};
    if (!outline)
        return render_result(L, SDL_RenderFillRect(r, &area));
    // Only draw original edges. A clip boundary is not part of the outline.
    SDL_FRect edges[4];
    int count = 0;
    if (b.x == a.x)
        edges[count++] = (SDL_FRect){a.x, a.y, 1, a.h};
    if (b.y == a.y)
        edges[count++] = (SDL_FRect){a.x, a.y, a.w, 1};
    if ((int64_t)b.x + b.w == a.x + a.w)
        edges[count++] = (SDL_FRect){a.x + a.w - 1, a.y, 1, a.h};
    if ((int64_t)b.y + b.h == a.y + a.h)
        edges[count++] = (SDL_FRect){a.x, a.y + a.h - 1, a.w, 1};
    return render_result(L, !count || SDL_RenderFillRects(r, edges, count));
}

static int ui_push_clip(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    View *v = d->view;
    SDL_Rect clip = clipped(d, rectangle(L, 0));
    if (d->clip_count == v->clip_capacity)
        v->clips = game_helpers_grow(L, v->clips, &v->clip_capacity, sizeof *v->clips);
    if (!SDL_SetRenderClipRect(v->renderer, &clip))
        return render_result(L, false);
    v->clips[d->clip_count++] = clip;
    return 0;
}

static int ui_pop_clip(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    View *v = d->view;
    if (!d->clip_count)
        return luaL_error(L, "no clip to pop");
    SDL_Rect *previous = d->clip_count > 1 ? &v->clips[d->clip_count - 2] : NULL;
    if (!SDL_SetRenderClipRect(v->renderer, previous))
        return render_result(L, false);
    --d->clip_count;
    return 0;
}

static int ui_grid(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    View *v = d->view;
    SDL_Rect b = rectangle(L, 0);
    int step = game_play_integer(L, 5, 1, INT32_MAX);
    uint32_t ink = rgb(L, 6);
    SDL_Rect area = clipped(d, b);
    if (!area.w)
        return 0;
    int64_t left = area.x + (step - ((int64_t)area.x - b.x) % step) % step;
    int64_t top = area.y + (step - ((int64_t)area.y - b.y) % step) % step;
    color(v->renderer, ink);
    SDL_FPoint points[256];
    int count = 0;
    for (int64_t y = top; y < area.y + area.h; y += step)
        for (int64_t x = left; x < area.x + area.w; x += step) {
            points[count++] = (SDL_FPoint){x, y};
            if (count == (int)SDL_arraysize(points)) {
                if (!SDL_RenderPoints(v->renderer, points, count))
                    return render_result(L, false);
                count = 0;
            }
        }
    return render_result(L, !count || SDL_RenderPoints(v->renderer, points, count));
}

static int ui_line(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    SDL_Renderer *r = d->view->renderer;
    float x1 = coordinate(L, 1), y1 = coordinate(L, 2);
    float x2 = coordinate(L, 3), y2 = coordinate(L, 4);
    color(r, rgb(L, 5));
    SDL_Rect area = draw_area(d);
    SDL_FRect clip = {area.x, area.y, area.w, area.h};
    if (!SDL_GetRectAndLineIntersectionFloat(&clip, &x1, &y1, &x2, &y2))
        return 0;
    return render_result(L, SDL_RenderLine(r, x1, y1, x2, y2));
}

static int ui_point(lua_State *L) {
    SDL_Renderer *r = drawing(L, false)->view->renderer;
    color(r, rgb(L, 3));
    return render_result(L, SDL_RenderPoint(r, coordinate(L, 1), coordinate(L, 2)));
}

// Visit the visible columns for the top and bottom arcs, then rows for
// the sides. Give the diagonals to the first pass. Even a very large ring
// costs at most one pass along each axis of the clip.
static int ui_ring(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    SDL_Renderer *r = d->view->renderer;
    int64_t x = coordinate(L, 1), y = coordinate(L, 2);
    int64_t radius = game_play_integer(L, 3, 0, INT32_MAX);
    color(r, rgb(L, 4));
    SDL_Rect area = draw_area(d);
    SDL_FPoint points[256];
    int count = 0;
    for (int side = 0; side < 2; ++side) {
        int64_t center = side ? y : x, other = side ? x : y;
        int start = side ? area.y : area.x, end = start + (side ? area.h : area.w);
        int low = side ? area.x : area.y, high = low + (side ? area.w : area.h);
        for (int64_t u = SDL_max(start, center - radius); u < end && u <= center + radius; ++u) {
            int64_t a = u - center;
            int64_t square = radius * radius - a * a;
            if (square < a * a)
                continue;
            int64_t b = SDL_sqrt((double)square);
            // Near a perfect square the double can round up to the next integer.
            if (b * b > square)
                --b;
            if (side && b == llabs(a))
                continue;
            for (int sign = -1; sign <= 1; sign += 2) {
                int64_t v = other + sign * b;
                if (v < low || v >= high || (!b && sign > 0))
                    continue;
                points[count++] = side ? (SDL_FPoint){v, u} : (SDL_FPoint){u, v};
                if (count == (int)SDL_arraysize(points)) {
                    if (!SDL_RenderPoints(r, points, count))
                        return render_result(L, false);
                    count = 0;
                }
            }
        }
    }
    return render_result(L, !count || SDL_RenderPoints(r, points, count));
}

static int ui_text(lua_State *L) {
    SDL_Renderer *r = drawing(L, false)->view->renderer;
    luaL_checktype(L, 3, LUA_TSTRING);
    const char *text = lua_tostring(L, 3);
    if (SDL_strlen(text) != lua_objlen(L, 3))
        return luaL_error(L, "embedded NUL in text");
    color(r, rgb(L, 4));
    return render_result(L, SDL_RenderDebugText(r, coordinate(L, 1), coordinate(L, 2), text));
}

static int ui_image(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    View *v = d->view;
    return render_result(L, view_image_draw(&v->images, v->renderer, draw_area(d), v->game, L));
}

static int ui_label(lua_State *L) {
    View *v = drawing(L, false)->view;
    PangoLayout *layout = game_text_layout(L, 3);
    int x = game_text_coordinate(L, 1);
    int y = game_text_coordinate(L, 2);
    return render_result(L, view_text_draw(&v->text, v->renderer, layout, x, y, rgb(L, 4)));
}

static int ui_highlight(lua_State *L) {
    SDL_Renderer *renderer = drawing(L, false)->view->renderer;
    int x = game_text_coordinate(L, 1), y = game_text_coordinate(L, 2);
    uint32_t tint = rgb(L, 6);
    bool underline = !lua_isnoneornil(L, 7) && boolean(L, 7);
    size_t count;
    const GameTextRect *rects = game_text_ranges(L, 3, underline, &count);
    color(renderer, tint);
    SDL_FRect batch[64];
    int filled = 0;
    for (size_t i = 0; i < count; ++i) {
        GameTextRect r = rects[i];
        if (r.width <= 0 || r.height <= 0)
            continue;
        batch[filled++] = (SDL_FRect){x + r.x, y + r.y + (underline ? r.height - 1 : 0), r.width,
                                      underline ? 1 : r.height};
        if (filled == (int)SDL_arraysize(batch)) {
            if (!SDL_RenderFillRects(renderer, batch, filled))
                return render_result(L, false);
            filled = 0;
        }
    }
    return render_result(L, !filled || SDL_RenderFillRects(renderer, batch, filled));
}

static int ui_minimap(lua_State *L) {
    ViewDraw *d = drawing(L, false);
    View *v = d->view;
    const Picture *s = d->picture;
    if (!s)
        return luaL_error(L, "no world to map");
    if (!minimap_update(&v->map, s->full, s->local, v->camera, v->size))
        return luaL_error(L, "cannot update minimap");
    if (!lua_gettop(L))
        return 0;
    SDL_FRect panel = {coordinate(L, 1), coordinate(L, 2), MAP_W + 2 * MAP_PAD,
                       MAP_H + 2 * MAP_PAD};
    if (panel.x + panel.w <= 0 || panel.x >= v->size.width || panel.y + panel.h <= 0 ||
        panel.y >= v->game->top + v->size.height + v->game->bottom)
        return 0;
    Camera camera = v->camera;
    MapPlayers m = positions(v, s, &camera);
    return render_result(L, draw_minimap(v, &m, camera, d->stats, panel));
}

static Input target(lua_State *L, const View *v) {
    // A placement or brush farther than a room outside both the canvas and
    // the grid cannot touch either. Leave space for its pivot and footprint.
    int64_t x = (int64_t)coordinate(L, 1) + v->camera.left;
    int64_t y = (int64_t)coordinate(L, 2) - v->game->top + v->camera.top;
    return (Input){.x = SDL_clamp(x, -ROOM_W, 2 * ROOM_W),
                   .y = SDL_clamp(y, -v->game->top - ROOM_H, 2 * ROOM_H + v->game->bottom)};
}

static PropShape placement(lua_State *L, View *v, const Texture **mask) {
    Input in = target(L, v);
    in.op = game_play_integer(L, 3, PLACEMENT_FIRST, PLACEMENT_LAST);
    if (boolean(L, 4))
        in.controls = BACKGROUND_PROP;
    TextureId id;
    PropShape shape = stream_shape(&v->manifest, in, &id);
    if (!shape.bounds.width)
        luaL_error(L, "unavailable placement");
    *mask = id ? stream_texture(v->textures, v->wanted, id) : NULL;
    return shape;
}

static int ui_outline(lua_State *L) {
    View *v = drawing(L, false)->view;
    const Texture *mask;
    PropShape shape = placement(L, v, &mask);
    shape.bounds.x -= v->camera.left;
    shape.bounds.y += v->game->top - v->camera.top;
    preview(v->renderer, shape, mask, rgb(L, 5), rgb(L, 6));
    return 0;
}

// Read the same composite as shade(), independent of any preview tints.
static int fx_cell(lua_State *L) {
    ViewDraw *d = drawing(L, true);
    const View *v = d->view;
    int x = coordinate(L, 1), y = coordinate(L, 2);
    if (y < v->game->top || !in_view(v, x, y - v->game->top))
        goto unavailable;
    x += v->camera.left;
    y += v->camera.top - v->game->top;
    if (!in_world(x, y))
        goto unavailable;
    Pixel cell = sample(d->picture, x, y);
    if (cell.material > v->mat->count || cell.texel == LOADING_INK)
        goto unavailable;

    lua_pushstring(L, v->mat->names[cell.material]);
    lua_pushstring(L, cell.foreground ? "foreground" : cell.background ? "background" : NULL);
    TextureId id = texture_id(cell.texel);
    if (id && !texture_dynamic(id))
        lua_pushinteger(L, id);
    else
        lua_pushnil(L);
    lua_pushboolean(L, cell.airborne);
    return 4;

unavailable:
    lua_pushnil(L);
    return 1;
}

static int fx_placement(lua_State *L) {
    ViewDraw *d = drawing(L, true);
    const Texture *mask;
    PropShape shape = placement(L, d->view, &mask);
    bool pending = shape.masked && !mask;
    uint32_t a = rgb(L, 5), b = rgb(L, 6);
    bool blocked = !pending && placement_blocked(d->view, d->picture, shape, mask, a, b);
    lua_pushboolean(L, blocked);
    lua_pushboolean(L, pending);
    return 2;
}

static int fx_paint(lua_State *L) {
    ViewDraw *d = drawing(L, true);
    Input in = target(L, d->view);
    if (lua_isnoneornil(L, 3))
        in.op = SPRAY;
    else
        in.radius = game_play_integer(L, 3, 1, UINT8_MAX);
    paint_preview(d->view, d->picture, in);
    return 0;
}

static int fx_tint(lua_State *L) {
    ViewDraw *d = drawing(L, true);
    View *v = d->view;
    int64_t cx = coordinate(L, 1), cy = (int64_t)coordinate(L, 2) - v->game->top;
    int64_t radius = game_play_integer(L, 3, 0, INT32_MAX);
    uint32_t tint = rgb(L, 4);
    bool empty = boolean(L, 5);
    int left = cx > radius ? cx - radius : 0;
    int top = cy > radius ? cy - radius : 0;
    for (int w = top; w < v->size.height && w - cy <= radius; ++w)
        for (int u = left; u < v->size.width && u - cx <= radius; ++u) {
            int x = u + v->camera.left, y = w + v->camera.top;
            int64_t i = u - cx, j = w - cy;
            if (i * i + j * j > radius * radius || !in_world(x, y))
                continue;
            Pixel cell = sample(d->picture, x, y);
            if (cell.texel != LOADING_INK && (!empty || cell.material == AIR))
                v->pixels[w][u] = blend(tint, v->pixels[w][u], 1, 2);
        }
    return 0;
}

static int fx_pickable(lua_State *L) {
    ViewDraw *d = drawing(L, true);
    View *v = d->view;
    const Picture *s = d->picture;
    Input in = target(L, v);
    int slot = game_play_integer(L, 3, 0, PLAYERS - 1);
    uint32_t ink = rgb(L, 4);
    unsigned blocked = unpickable_players(s, slot);
    for (int i = 0; i < PLAYERS; ++i)
        if (!(blocked & (1u << i)))
            d->outlines[i] = ink;
    // Only set bits can be edges. Keep neighbor checks in world space so
    // seams, offscreen neighbors and the foreground tie-break stay intact.
    int left = v->camera.left, top = v->camera.top;
    TileRect tiles = sim_rect(left, top, left + v->size.width - 1, top + v->size.height - 1);
    for (int row = tiles.top; row < tiles.bottom; ++row)
        for (int col = tiles.left; col < tiles.right; ++col) {
            const uint64_t *pickable;
            if (s->local) {
                if (!stream_contains(s->local->state.live, col, row))
                    continue;
                pickable = forecast_tile(s->forecast, s->local, stream_index(col, row))->pickable;
            } else {
                pickable = s->full->overlay.pickable + (row * COLS + col) * TILE;
            }
            for (int j = 0; j < TILE; ++j) {
                WorkSet bits = pickable[j];
                while (bits) {
                    int x = col * TILE + work_pop(&bits), y = row * TILE + j;
                    if (in_view(v, x - left, y - top) && grab_edge(s, x, y, sample(s, x, y)))
                        v->pixels[y - top][x - left] = ink;
                }
            }
        }
    lua_pushboolean(L, in_world(in.x, in.y) && grab_ready(s, slot, blocked, in.x, in.y));
    return 1;
}

static int placement_size(lua_State *L, const View *v) {
    int id = game_play_integer(L, 1, PLACEMENT_FIRST, PLACEMENT_LAST);
    const StreamPlacement *p = &v->manifest.placements[id];
    if (!p->width)
        return 0;
    lua_pushinteger(L, p->width);
    lua_pushinteger(L, p->height);
    return 2;
}

static int ui_size(lua_State *L) {
    return placement_size(L, drawing(L, false)->view);
}

static int fx_size(lua_State *L) {
    return placement_size(L, drawing(L, true)->view);
}

static void push_players(lua_State *L, ViewDraw *d) {
    const View *v = d->view;
    const Picture *s = d->picture;
    MapPlayers map = s->full ? session_map_players(s->full, (Camera){0})
                             : session_local_players(s->players, (Camera){0});
    lua_createtable(L, PLAYERS, 0);
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &s->players[i];
        const AvatarPose *pose = &v->motion.poses[i];
        lua_createtable(L, 0, 16);
        game_local_number(L, "slot", i);
        game_local_number(L, "color", players[i]);
        game_local_flag(L, "flying", p->flying);
        game_local_flag(L, "grounded", p->grounded);
        game_local_flag(L, "swimming", p->swimming);
        game_local_flag(L, "burning", p->burning);
        if (p->spawned) {
            game_local_number(L, "x", pose->x);
            game_local_number(L, "y", pose->y + v->game->top);
            const Player *confirmed = s->local ? &s->local->state.players[i] : p;
            game_local_number(L, "world_x", (double)v->origin.x + confirmed->x / SUBCELL);
            game_local_number(L, "world_y", (double)v->origin.y + confirmed->y / SUBCELL);
        }
        if (map.slots & (1u << i))
            game_local_number(L, "center_x", (double)v->origin.x + map.centers[i].x);
        if (rigid_holding(s->grips[i])) {
            game_local_number(L, "grip_x", s->grips[i].x - v->camera.left);
            game_local_number(L, "grip_y", s->grips[i].y - v->camera.top + v->game->top);
        }
        // Predicted movement animates the avatar. Only confirmed samples
        // carry a matching target, operation and visibility policy.
        const Frame *frame = s->local ? &s->local->state.frame : &s->frame;
        if (frame->slots[i].radius) {
            game_input_push(L, frame->slots[i], v->origin, false);
            lua_setfield(L, -2, "input");
        }
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "players");
}

static int tile_count(TileRect r) {
    return (r.right - r.left) * (r.bottom - r.top);
}

static void push_metrics(lua_State *L, const ViewDraw *d) {
    const Picture *s = d->picture;
    const Stats *stats = d->stats;
    game_local_number(L, "rtt", stats->rtt);
    game_local_number(L, "step_us", stats->step_us);
    game_local_number(L, "bytes_sec", stats->bytes_sec);
    if (stats->hash_state) {
        char digest[17];
        SDL_snprintf(digest, sizeof digest, "%016" PRIx64, stats->digest);
        game_local_string(L, "digest", digest);
    }
    if (s->local) {
        int live = tile_count(s->local->state.live);
        game_local_number(L, "live", live);
        game_local_number(L, "cached", tile_count(s->local->state.cached) - live);
        game_local_number(L, "unconfirmed", stats->unconfirmed);
    } else {
        game_local_number(L, "active", sim_count(&s->full->active_tiles));
        game_local_number(L, "active_cells", s->full->active_cells);
    }
}

static void push_frame(lua_State *L, ViewDraw *d) {
    const View *v = d->view;
    const Picture *s = d->picture;
    const Stats *stats = d->stats;
    int fields = 30 + (stats->debug_render ? 2 : 0) + (v->game->frame_metrics ? 7 : 0);
    if (v->game->frame_details)
        fields += stats->footprint ? 4 : 2;
    lua_createtable(L, 0, s ? fields : 11);
    game_local_geometry(L, v->game, v->size, v->pointer.x, v->pointer.y, v->origin,
                        s ? &v->camera : NULL);
    game_local_flag(L, "connecting", !s && !v->game->in_menu);
    game_local_number(L, "time_ms", SDL_GetTicks());
    game_local_flag(L, "focused", !v->game->console_open && SDL_GetKeyboardFocus() == v->window);
    game_local_string(L, "mode", stats->mode);
    game_local_number(L, "slot", s ? stats->slot : -1);
    if (!s)
        return;
    game_local_number(L, "map_width", MAP_W + 2 * MAP_PAD);
    game_local_number(L, "map_height", MAP_H + 2 * MAP_PAD);
    game_local_number(L, "map_scale", MAP_SCALE);
    game_local_number(L, "spray_width", v->manifest.presentation.spray_w);
    game_local_number(L, "spray_height", v->manifest.presentation.spray_h);
    game_local_number(L, "tick", s->frame.tick);
    game_local_number(L, "verified", stats->verified);
    game_local_flag(L, "waiting", stats->waiting);
    game_local_flag(L, "demo", stats->demo);
    game_local_flag(L, "station", stats->focus < 0);
    if (stats->debug_render) {
        SDL_FRect panel = view_debug_panel(0, v->game->top);
        game_local_number(L, "debug_right", panel.x + panel.w);
        game_local_number(L, "debug_bottom", panel.y + panel.h);
    }
    if (v->game->frame_metrics)
        push_metrics(L, d);
    if (!v->game->frame_details)
        return;
    if (stats->footprint) {
        game_local_number(L, "frozen", stats->frozen);
        game_local_number(L, "footprint", stats->footprint);
    }
    lua_createtable(L, s->preview ? s->preview->count : 0, 0);
    if (s->preview)
        for (unsigned i = 0; i < s->preview->count; ++i) {
            game_input_push(L, s->preview->inputs[i], (Origin){0}, true);
            lua_rawseti(L, -2, i + 1);
        }
    lua_setfield(L, -2, "pending");
    push_players(L, d);
}

static void draw_callback(lua_State *L, ViewDraw *d, bool before_upload) {
    static const luaL_Reg overlay[] = {{"rect", ui_rect},         {"line", ui_line},
                                       {"point", ui_point},       {"grid", ui_grid},
                                       {"ring", ui_ring},         {"push_clip", ui_push_clip},
                                       {"pop_clip", ui_pop_clip}, {"text", ui_text},
                                       {"label", ui_label},       {"highlight", ui_highlight},
                                       {"minimap", ui_minimap},   {"outline", ui_outline},
                                       {"image", ui_image},       {"size", ui_size},
                                       {"cursor", ui_cursor},     {NULL, NULL}};
    static const luaL_Reg effects[] = {{"placement", fx_placement},
                                       {"paint", fx_paint},
                                       {"tint", fx_tint},
                                       {"pickable", fx_pickable},
                                       {"size", fx_size},
                                       {"cell", fx_cell},
                                       {NULL, NULL}};
    lua_getglobal(L, "window");
    lua_getfield(L, -1, before_upload ? "on_preview" : "on_draw");
    lua_remove(L, -2);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    // Slot one holds the protected call context. Only create slot two if
    // a callback actually runs, then share that frame across both phases.
    if (lua_gettop(L) == 2) {
        push_frame(L, d);
        lua_insert(L, 2);
    }
    lua_pushvalue(L, 2);
    const char *key = before_upload ? "pixelfall.fx" : "pixelfall.ui";
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushlightuserdata(L, d->view->game);
        luaL_setfuncs(L, before_upload ? effects : overlay, 1);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, key);
    }
    d->preview = before_upload;
    d->view->game->draw = d;
    lua_call(L, 2, 0);
    d->view->game->draw = NULL;
}

static int present(lua_State *L) {
    ViewDraw *d = lua_touserdata(L, 1);
    View *v = d->view;
    SDL_Renderer *r = v->renderer;
    const Picture *s = d->picture;
    color(r, 0);
    if (!SDL_SetRenderClipRect(r, NULL) || !SDL_RenderClear(r))
        return render_result(L, false);
    if (s && v->game->render_world) {
        draw_callback(L, d, true);
        SDL_FRect room = {0, v->game->top, v->size.width, v->size.height};
        SDL_Rect upload = {0, 0, v->size.width, v->size.height};
        SDL_FRect source = {0, 0, v->size.width, v->size.height};
        if (!SDL_UpdateTexture(v->texture, &upload, v->image, v->size.width * sizeof *v->image) ||
            !SDL_RenderTexture(r, v->texture, &source, &room) ||
            !SDL_SetRenderClipRect(r, &(SDL_Rect){0, v->game->top, v->size.width, v->size.height}))
            return render_result(L, false);
        // Local avatar last when cloaks overlap.
        int slot = d->stats->slot;
        for (int i = 0; i < PLAYERS; ++i)
            if (i != slot && s->players[i].spawned)
                avatar(v, s, i, false, v->motion.poses[i], d->outlines[i]);
        if (slot >= 0 && s->players[slot].spawned)
            avatar(v, s, slot, true, v->motion.poses[slot], d->outlines[slot]);
        if (d->stats->debug_render &&
            !view_debug_draw(v->mat, r, room, v->camera, d->stats, s->full, s->local, s->players))
            return render_result(L, false);
        if (!SDL_SetRenderClipRect(r, NULL))
            return render_result(L, false);
    }
    draw_callback(L, d, false);
    // The brush is a one-frame override. Restore the selected system
    // cursor as soon as the pointer leaves the canvas or a menu opens.
    if (!d->brush && v->brush.handle && SDL_GetCursor() == v->brush.handle &&
        !SDL_SetCursor(v->cursors[v->cursor] ? v->cursors[v->cursor] : SDL_GetDefaultCursor()))
        return render_result(L, false);
    if (v->game->console_open) {
        SDL_Rect caret;
        if (!view_console_draw(v->panel, v->game->console, r, v->size.width,
                               v->game->top + v->size.height + v->game->bottom, d->stats->mode,
                               &caret))
            return render_result(L, false);
        if (!SDL_RectsEqual(&caret, &v->console_caret)) {
            if (!position_ime(v, caret, 0, true))
                return render_result(L, false);
            v->console_caret = caret;
        }
    }
    return render_result(L, SDL_RenderPresent(r));
}

static bool draw(View *v, const Picture *s, const Stats *stats) {
    ViewDraw d = {.view = v, .picture = s, .stats = stats};
    for (int i = 0; i < PLAYERS; ++i)
        d.outlines[i] = 0x171128;
    Viewport size = v->requested;
    if (s && stats->focus < 0)
        size = session_viewport(VIEW_W);
    else if (s && s->local)
        size = session_viewport(s->local->state.widths[stats->focus]);
    if (!resize(v, size)) {
        log_write(LOG_ERROR, "View resize failed: %s", SDL_GetError());
        return false;
    }
    // Even a full-screen UI needs the displayed camera for input and frame geometry.
    if (s)
        follow(v, stats, s);
    if (s && v->game->render_world) {
        prepare_sky(v, stats->footprint || (s->local && s->local->station));
        uint64_t now = SDL_GetTicks();
        bool emit_embers = s->frame.tick != v->ember_tick;
        if (s->frame.tick < v->ember_tick)
            v->ember_count = v->ember_next = 0;
        v->ember_tick = s->frame.tick;
        int left = v->camera.left, right = left + v->size.width;
        for (int y = v->camera.top; y < v->camera.top + v->size.height; ++y) {
            uint32_t *pixels = v->pixels[y - v->camera.top];
            for (int x = left; x < right;) {
                if (!in_world(x, y)) {
                    pixels[x - left] = sky(v, x, y);
                    ++x;
                    continue;
                }
                PixelRow row = pixel_row(s, x, y);
                int end = SDL_min(right, (x / TILE + 1) * TILE);
                for (; x < end; ++x) {
                    Pixel cell = row_pixel(&row, x % TILE);
                    if (cell.material == AIR && !cell.texel && !cell.background) {
                        pixels[x - left] = sky(v, x, y);
                        continue;
                    }
                    pixels[x - left] = shade(v, s, x, y, cell);
                    bool background_fire = cell.material == AIR && cell.background && !cell.texel;
                    if (material_flame(v->mat, cell.material) || background_fire)
                        flames(v, s, x, y, background_fire);
                    if (emit_embers && cell.texel == ARROW_FLAME)
                        emit_arrow_ember(v, s, x, y, now);
                }
            }
        }
        draw_arrow_embers(v, s, now);
    }
    bool ok = game_local_call(v->game, present, &d);
    if (v->game->console_open)
        view_text_end_frame(&v->panel->text);
    view_text_end_frame(&v->text);
    view_image_end_frame(&v->images);
    v->game->draw = NULL;
    if (v->game->refresh_on_draw)
        v->refreshed = false;
    return ok;
}

bool view_menu(View *v) {
    if (!v->invalidated && !v->game->lobby->redraw)
        return true;
    v->game->lobby->redraw = false;
    v->invalidated = false;
    return draw(v, NULL, &(Stats){.mode = "MENU", .slot = -1});
}

bool view_draw(View *v, const Snapshot *s, const Stats *stats) {
    Picture picture = {.seeds = view_seeds(stats->view_seed, s->frame.tick),
                       .full = s,
                       .frame = s->frame,
                       .players = s->players,
                       .kicks = s->kicks,
                       .grips = s->grips};
    return draw(v, &picture, stats);
}

bool view_stream(View *v, const StreamView *stream, const Prediction *pending, const Stats *stats) {
    if (!stats->slot)
        return draw(v, NULL, stats);
    if (!v->received_manifest) {
        v->manifest = stream->manifest;
        v->received_manifest = true;
    }
    const StreamState *s = &stream->state;
    // When a character vanishes, the host can send the empty starting crop
    // before it receives the new target. Hold the last picture across that gap.
    unsigned requested = v->game->camera.mode;
    if (v->motion.ready && !stats->waiting && stats->slot > 0 && !s->camera.mode &&
        !s->players[stats->slot].spawned && requested &&
        (requested == CAMERA_FREE || (s->spawned & (1u << (requested - 1)))))
        return true;
    StreamPreview preview = {0};

    Picture picture = {.seeds = view_seeds(stats->view_seed, s->frame.tick),
                       .local = stream,
                       .preview = &preview,
                       .frame = s->frame,
                       .players = s->players,
                       .kicks = s->kicks,
                       .grips = s->grips};
    if (stats->slot < 0)
        return draw(v, &picture, stats);
    Player players_here[PLAYERS];
    SDL_memcpy(players_here, s->players, sizeof players_here);
    preview = stream_predict(v->mat, stream, stats->slot, pending, &v->correction);
    if (v->forecast) {
        forecast_update(v->forecast, stream, v->mat, stats->slot, &preview);
        picture.forecast = v->forecast;
        picture.grips = v->forecast->grips;
    }
    players_here[stats->slot] = preview.player;
    picture.players = players_here;
    // The host expires held input after a short gap. The local avatar and
    // its map marker remain present while the connection catches up.
    Input *input = &picture.frame.slots[stats->slot];
    if (!input->radius && preview.player.spawned)
        *input = (Input){.radius = 1, .controls = HIDE_CURSOR};
    if (preview.count)
        *input = frame_steer(*input, preview.inputs[preview.count - 1].controls);
    return draw(v, &picture, stats);
}
