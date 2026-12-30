#define _POSIX_C_SOURCE 200809L

#include "game.h"
#include "game_menu.h"
#include "game_material.h"
#include "game_assets.h"
#include "game_play.h"
#include "game_local.h"
#include "game_map.h"
#include "game_helpers.h"
#include "log.h"
#include "console.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <lauxlib.h>
#include <lualib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Walk from the pinned root without following links, including at intermediate
// directories. Opening each component relative to its parent avoids a separate
// path validation pass that can race with filesystem changes.
static int open_relative(int root, const char *path) {
    int dir = root;
    for (;;) {
        size_t n = strcspn(path, "/");
        char part[NAME_MAX + 1];
        if (!n || n > NAME_MAX || (n == 2 && !memcmp(path, "..", 2))) {
            if (dir != root)
                close(dir);
            errno = EINVAL;
            return -1;
        }
        memcpy(part, path, n);
        part[n] = 0;
        int flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | (path[n] ? O_DIRECTORY : O_NONBLOCK);
        int fd = openat(dir, part, flags);
        int error = errno;
        if (dir != root)
            close(dir);
        if (fd < 0) {
            errno = error;
            return -1;
        }
        if (!path[n])
            return fd;
        dir = fd;
        path += n + 1;
    }
}

FILE *game_open_file(int root, const char *path) {
    int fd = open_relative(root, path);
    if (fd < 0)
        return NULL;
    struct stat st;
    int error;
    if (fstat(fd, &st)) {
        error = errno;
    } else if (!S_ISREG(st.st_mode)) {
        error = EINVAL;
    } else {
        FILE *file = fdopen(fd, "rb");
        if (file)
            return file;
        error = errno;
    }
    close(fd);
    errno = error;
    return NULL;
}

typedef struct {
    lua_State *lua;
    int storage;
    char *text;
    size_t used, capacity, limit;
} Message;

// Keep the growing buffer below the iterator slots. Lua owns it even if
// formatting fails while visiting a table.
static void put(Message *m, char c) {
    if (m->used == m->capacity) {
        if (m->capacity > SIZE_MAX / 2)
            luaL_error(m->lua, "log message too large");
        char *grown = lua_newuserdata(m->lua, 2 * m->capacity);
        memcpy(grown, m->text, m->used);
        lua_replace(m->lua, m->storage);
        m->text = grown;
        m->capacity *= 2;
    }
    m->text[m->used++] = c;
}

static void append(Message *m, const char *s) {
    while (*s)
        put(m, *s++);
}

// Keep binary strings on one log line. Quote strings inside tables so that
// e.g. a string key "1" remains distinct from the number 1.
static void format_string(Message *m, const char *s, size_t size, bool quote) {
    if (quote)
        append(m, "\"");
    for (size_t i = 0; i < size && m->used <= m->limit; ++i) {
        unsigned char c = s[i];
        if (c == '\n')
            append(m, "\\n");
        else if (c == '\r')
            append(m, "\\r");
        else if (c == '\t')
            append(m, "\\t");
        else if (c < 32 || c == 127) {
            char escape[5];
            snprintf(escape, sizeof escape, "\\%03u", c);
            append(m, escape);
        } else {
            if (c == '\\' || (quote && c == '"'))
                append(m, "\\");
            put(m, (char)c);
        }
    }
    if (quote)
        append(m, "\"");
}

static void format_scalar(lua_State *L, Message *m, int index, bool quote) {
    int type = lua_type(L, index);
    switch (type) {
    case LUA_TNIL:
        append(m, "nil");
        break;
    case LUA_TBOOLEAN:
        append(m, lua_toboolean(L, index) ? "true" : "false");
        break;
    case LUA_TNUMBER: {
        char number[32];
        snprintf(number, sizeof number, "%.17g", lua_tonumber(L, index));
        append(m, number);
        break;
    }
    case LUA_TSTRING: {
        size_t size;
        const char *s = lua_tolstring(L, index, &size);
        format_string(m, s, size, quote);
        break;
    }
    default:
        append(m, "<");
        append(m, lua_typename(L, type));
        append(m, ">");
        break;
    }
}

// Leave the next key and value on the stack, or close this table.
static bool next_entry(lua_State *L, Message *m, int index, int active) {
    if (lua_next(L, index))
        return true;
    lua_pop(L, 1); // Saved table index.
    lua_pushvalue(L, index);
    lua_pushnil(L);
    lua_rawset(L, active);
    append(m, "}");
    return false;
}

// Each open table leaves its absolute index, iterator key and value on
// the Lua stack. Keep both operands intact until lua_next needs the key.
static void format_value(lua_State *L, Message *m, int root, int active) {
    int index = root;
    while (m->used <= m->limit) {
        if (lua_istable(L, index)) {
            luaL_checkstack(L, 5, "logging a table");
            lua_pushvalue(L, index);
            lua_rawget(L, active);
            bool cycle = lua_toboolean(L, -1);
            lua_pop(L, 1);
            if (!cycle) {
                lua_pushvalue(L, index);
                lua_pushboolean(L, 1);
                lua_rawset(L, active);
                append(m, "{");
                lua_pushinteger(L, index);
                lua_pushnil(L);
                if (next_entry(L, m, index, active)) {
                    append(m, "[");
                    index = lua_gettop(L) - 1;
                    continue;
                }
            } else {
                append(m, "<cycle>");
            }
        } else {
            format_scalar(L, m, index, index != root);
        }
        while (index != root && m->used <= m->limit) {
            if (index == lua_gettop(L) - 1) {
                append(m, "] = ");
                ++index;
                break;
            }
            lua_pop(L, 1);
            index = (int)lua_tointeger(L, -2);
            if (next_entry(L, m, index, active)) {
                append(m, ", [");
                index = lua_gettop(L) - 1;
                break;
            }
        }
        if (index == root)
            return;
    }
}

static int format_values(lua_State *L, size_t limit) {
    int count = lua_gettop(L);
    char local[1024];
    lua_pushnil(L);
    Message message = {
        .lua = L, .storage = count + 1, .text = local, .capacity = sizeof local, .limit = limit};
    lua_newtable(L);
    int active = lua_gettop(L);
    for (int i = 1; i <= count && message.used <= limit; ++i) {
        if (i > 1)
            append(&message, " ");
        format_value(L, &message, i, active);
    }
    lua_pushlstring(L, message.text, message.used);
    return 1;
}

int game_format_result(lua_State *L) {
    return format_values(L, CONSOLE_BYTES);
}

static int format_message(lua_State *L) {
    return format_values(L, SIZE_MAX);
}

static int game_log(lua_State *L) {
    const char *name = game_helpers_string(L, 1);
    LogLevel level;
    if (!name || !log_parse_level(name, &level) || level == LOG_OFF)
        return luaL_error(L, "expected log level debug, info, warn or error");
    luaL_checkany(L, 2);
    if (!log_enabled(level))
        return 0;
    lua_remove(L, 1);
    format_message(L);
    log_write(level, "%s", lua_tostring(L, -1));
    return 0;
}

// Only fields absent from the settings table reach this fallback. Ordinary
// functions and settings keep their direct table lookup.
static int read_state(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (lua_rawequal(L, 2, lua_upvalueindex(2)))
        return game_play_state(L, game, 1, false);
    return 0;
}

static int read_layout(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    const char *key = game_helpers_string(L, 2);
    if (key && !strcmp(key, "layout"))
        return game_assets_read_layout(L, game);
    return 0;
}

static void check_callback(lua_State *L, const char *space, const char *key) {
    if (!lua_isnil(L, 3) && !lua_isfunction(L, 3))
        luaL_error(L, "%s.%s must be a function or nil", space, key);
}

static int set_window(lua_State *L, Game *game, const char *key) {
    if (!strcmp(key, "title")) {
        const char *title = game->name;
        if (!lua_isnil(L, 3)) {
            title = game_helpers_string(L, 3);
            if (!title || !*title)
                return luaL_error(L, "window.title must be a nonempty string without NUL");
        }
        char *copy = game_helpers_copy(L, title);
        if (game->set_title) {
            const char *error = game->set_title(game->window, title);
            if (error) {
                free(copy);
                return luaL_error(L, "cannot set window.title: %s", error);
            }
        }
        free(game->title);
        game->title = copy;
    } else if (!strcmp(key, "text_input")) {
        if (!lua_isnil(L, 3))
            luaL_checktype(L, 3, LUA_TBOOLEAN);
        bool active = lua_toboolean(L, 3);
        if (game->frozen) {
            if (!game->set_text_input || (!game->window_callback && !game->draw))
                return luaL_error(L, "text input requires a local window callback");
            if (active != game->text_input) {
                const char *error = game->set_text_input(game->window, active);
                if (error)
                    return luaL_error(L, "cannot change text input: %s", error);
            }
        }
        game->text_input = active;
    } else if (!strcmp(key, "debug_render") || !strcmp(key, "frame_metrics")) {
        if (lua_isnil(L, 3)) {
            lua_pushboolean(L, false);
            lua_replace(L, 3);
        }
        luaL_checktype(L, 3, LUA_TBOOLEAN);
        if (!strcmp(key, "debug_render"))
            game->debug_render = lua_toboolean(L, 3);
        else
            game->frame_metrics = lua_toboolean(L, 3);
    } else if (!strcmp(key, "render_world") || !strcmp(key, "frame_details") ||
               !strcmp(key, "refresh_on_draw")) {
        if (game->frozen)
            return luaL_error(L, "window settings are frozen");
        if (!lua_isnil(L, 3))
            luaL_checktype(L, 3, LUA_TBOOLEAN);
        if (!strcmp(key, "render_world"))
            game->render_world = lua_isnil(L, 3) || lua_toboolean(L, 3);
        else if (!strcmp(key, "frame_details"))
            game->frame_details = lua_toboolean(L, 3);
        else
            game->refresh_on_draw = lua_toboolean(L, 3);
    } else if (!strcmp(key, "ime_ui")) {
        if (game->frozen)
            return luaL_error(L, "IME settings are frozen");
        const char *mode = lua_isnil(L, 3) ? "native" : game_helpers_string(L, 3);
        if (!mode || (strcmp(mode, "native") && strcmp(mode, "composition") && strcmp(mode, "all")))
            return luaL_error(L, "expected native, composition or all");
        game->draw_candidates = !strcmp(mode, "all");
        game->draw_composition = game->draw_candidates || !strcmp(mode, "composition");
    } else if (!strcmp(key, "margin_top") || !strcmp(key, "margin_bottom")) {
        if (game->frozen)
            return luaL_error(L, "window margins are frozen");
        bool top = !strcmp(key, "margin_top");
        // The initial SDL window is twice the logical height, including both bars.
        int available = INT32_MAX / 2 - VIEW_H - (top ? game->bottom : game->top);
        int value = lua_isnil(L, 3) ? 0 : game_play_integer(L, 3, 0, available);
        if (top)
            game->top = value;
        else
            game->bottom = value;
        lua_pushinteger(L, value);
        lua_replace(L, 3);
    } else if (!strcmp(key, "on_open") || !strcmp(key, "on_event") || !strcmp(key, "on_motion") ||
               !strcmp(key, "on_sample") || !strcmp(key, "on_characters") ||
               !strcmp(key, "on_preview") || !strcmp(key, "on_draw")) {
        check_callback(L, "window", key);
        if (!strcmp(key, "on_motion"))
            game->watch_motion = !lua_isnil(L, 3);
        if (!strcmp(key, "on_characters")) {
            game->watch_characters = !lua_isnil(L, 3);
            game->viewer_slot = PLAYERS;
        }
    } else {
        // The viewer installs a setter for live properties when the window opens.
        lua_pushvalue(L, 2);
        lua_rawget(L, lua_upvalueindex(2));
        if (!lua_isnil(L, -1))
            return luaL_error(L, "window.%s is read-only", key);
        lua_pop(L, 1);
        if (!lua_getmetatable(L, lua_upvalueindex(2)))
            return luaL_error(L, "unknown or unavailable window field '%s'", key);
        lua_pop(L, 1);
        lua_settable(L, lua_upvalueindex(2));
        return 0;
    }
    lua_rawset(L, lua_upvalueindex(2));
    return 0;
}

static int set_setting(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    const char *space = lua_tostring(L, lua_upvalueindex(3));
    const char *key = game_helpers_string(L, 2);
    if (!key)
        return luaL_error(L, "expected a string key in %s", space);
    if (!strcmp(space, "window"))
        return set_window(L, game, key);
    if (!strcmp(space, "game") && !strcmp(key, "state"))
        return game_play_state(L, game, lua_upvalueindex(2), true);
    if (!strcmp(space, "game") && (!strcmp(key, "name") || !strcmp(key, "seed"))) {
        // The required name is copied only after on_role finishes.
        if (*game->name)
            return luaL_error(L, "game.%s is read-only after startup", key);
    } else if (!strcmp(space, "game") && (!strcmp(key, "on_role") || !strcmp(key, "on_world"))) {
        check_callback(L, space, key);
    } else if (game_play_callback(space, key)) {
        if (game->frozen)
            return luaL_error(L, "gameplay callbacks are frozen");
        check_callback(L, space, key);
    } else if (!strcmp(space, "game") && !strcmp(key, "rules_version")) {
        game_assets_rules_version(L, game, 3);
    } else if (!strcmp(space, "world") && !strcmp(key, "layout")) {
        game_assets_set_layout(L, game, 3);
        return 0;
    } else if (!strcmp(space, "asset") && !strcmp(key, "presentation")) {
        game_assets_set_presentation(L, game, 3);
        return 0;
    } else {
        lua_pushvalue(L, 2);
        lua_rawget(L, lua_upvalueindex(2));
        if (!lua_isnil(L, -1))
            return luaL_error(L, "%s.%s is read-only", space, key);
        return luaL_error(L, "unknown %s setting '%s'", space, key);
    }
    lua_rawset(L, lua_upvalueindex(2));
    return 0;
}

void game_register_namespace(lua_State *L, Game *game, const char *name) {
    // Keep the public table empty so even a second write invokes __newindex.
    int fields = lua_gettop(L);
    lua_newtable(L);
    lua_newtable(L);
    lua_pushvalue(L, fields);
    lua_setfield(L, -2, "__index");
    lua_pushstring(L, name);
    lua_setfield(L, -2, "__metatable");
    lua_pushlightuserdata(L, game);
    lua_pushvalue(L, fields);
    lua_pushstring(L, name);
    lua_pushcclosure(L, set_setting, 3);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    lua_setglobal(L, name);
    lua_pop(L, 1);
}

void game_push_namespace(lua_State *L, const char *name) {
    // A script can replace a global with another table. Catch that before
    // collecting callbacks, where a missing function would silently disable it.
    lua_getglobal(L, name);
    lua_pushstring(L, name);
    if (!lua_istable(L, -2) || !luaL_getmetafield(L, -2, "__metatable") || !lua_rawequal(L, -1, -2))
        luaL_error(L, "expected the %s namespace", name);
    lua_pop(L, 2);
}

static int run_init(lua_State *L) {
    Game *game = lua_touserdata(L, 1);
    luaL_openlibs(L);
    if (game->interactive)
        console_register(game);
    lua_getglobal(L, "package");
    lua_pushliteral(L, "./?.lua;./?/init.lua");
    lua_setfield(L, -2, "path");
    lua_pushliteral(L, "");
    lua_setfield(L, -2, "cpath");
    lua_pop(L, 1);

    lua_newtable(L);
    int settings = lua_gettop(L);
    lua_pushboolean(L, game->debug);
    lua_setfield(L, settings, "debug");
    lua_pushcfunction(L, game_log);
    lua_setfield(L, settings, "log");
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_pushliteral(L, "state");
    lua_pushcclosure(L, read_state, 2);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, settings);
    lua_pushvalue(L, settings);
    game_register_namespace(L, game, "game");

    game_helpers_register(L, game);
    lua_newtable(L);
    game_assets_register(L, game);
    game_register_namespace(L, game, "asset");

    game_play_register(L, game);
    lua_newtable(L);
    game_play_world(L, game);
    game_material_register(L, game);
    game_map_register(L, game);
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_pushcclosure(L, read_layout, 1);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    game_register_namespace(L, game, "world");

    lua_newtable(L);
    game_local_flag(L, "debug_render", false);
    game_local_flag(L, "frame_metrics", false);
    game_local_number(L, "margin_top", 0);
    game_local_number(L, "margin_bottom", 0);
    game_local_register(L, game);
    game_register_namespace(L, game, "window");

    if (game->lobby)
        game_menu_register(L, game);
    if (game->in_menu) {
        game_menu_load(L, game);
        game->frozen = true;
        return 0;
    }
    if (luaL_loadfile(L, "init.lua"))
        return lua_error(L);
    lua_call(L, 0, 1);
    if (!lua_isnil(L, -1))
        return luaL_error(L, "init.lua must not return a value");
    lua_pop(L, 1);

    lua_pushliteral(L, "on_role");
    lua_rawget(L, settings);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
    } else {
        lua_pushstring(L, game->role == GAME_CLIENT ? "client" : "host");
        lua_call(L, 1, 0);
    }

    lua_pushliteral(L, "name");
    lua_rawget(L, settings);
    if (lua_isnil(L, -1))
        return luaL_error(L, "game.name is required");
    const char *name = game_helpers_string(L, -1);
    if (!name || !*name || strlen(name) > GAME_NAME_MAX)
        return luaL_error(L, "game.name must be a string of 1 to %d bytes without NUL",
                          GAME_NAME_MAX);
    strcpy(game->name, name);
    lua_pop(L, 1);

    if (!game->title || !*game->title) {
        char *title = game_helpers_copy(L, game->name);
        free(game->title);
        game->title = title;
    }
    lua_pushliteral(L, "seed");
    lua_rawget(L, settings);
    if (!lua_isnil(L, -1)) {
        if (!game_helpers_read_seed(L, -1, &game->seed))
            return luaL_error(L, "game.seed must be a nonnegative exact integer below 2^53 or an "
                                 "unsigned 64-bit decimal string");
        game->seeded = true;
    }
    if (game->role == GAME_CLIENT) {
        game_play_freeze(game);
        game->frozen = true;
    }
    return 0;
}

typedef struct {
    Game *game;
    uint64_t seed;
} WorldStart;

static int run_world(lua_State *L) {
    WorldStart *start = lua_touserdata(L, 1);
    game_push_namespace(L, "game");
    lua_getfield(L, -1, "on_world");
    if (!lua_isnil(L, -1)) {
        game_helpers_push_seed(L, start->seed);
        lua_call(L, 1, 0);
    }
    if (!game_assets_freeze(start->game))
        return luaL_error(L, "cannot freeze world settings");
    return 0;
}

static int run_window(lua_State *L) {
    game_push_namespace(L, "window");
    lua_getfield(L, -1, "on_open");
    if (!lua_isnil(L, -1))
        lua_call(L, 0, 0);
    return 0;
}

// Keep relative paths local to the game during setup callbacks. Restore the
// launch directory before the application opens a recording or replay.
static int enter_directory(const Game *game) {
    int cwd = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (cwd < 0 || fchdir(game->root) != 0) {
        log_write(LOG_ERROR, "Cannot enter game directory %s: %s", game->directory,
                  strerror(errno));
        if (cwd >= 0)
            close(cwd);
        return -1;
    }
    return cwd;
}

static bool restore_directory(int cwd) {
    bool ok = fchdir(cwd) == 0;
    if (!ok)
        log_write(LOG_ERROR, "Cannot restore working directory: %s", strerror(errno));
    close(cwd);
    return ok;
}

static bool run_callback(Game *game, lua_CFunction call, void *context) {
    int cwd = enter_directory(game);
    if (cwd < 0)
        return false;
    const char *directory = game->directory;
    lua_State *L = game->lua;
    bool ok = lua_cpcall(L, call, context) == 0;
    if (!ok) {
        // Error objects can be arbitrary tables. Protect formatting itself
        // so a second failure still reports the original error's type.
        lua_pushcfunction(L, format_message);
        lua_pushvalue(L, -2);
        int status = lua_pcall(L, 1, 1, 0);
        const char *detail = status ? luaL_typename(L, -2) : lua_tostring(L, -1);
        if (game->in_menu)
            log_write(LOG_ERROR, "%s/menu.lua: %s", directory, detail);
        else if (!strncmp(detail, "init.lua:", sizeof "init.lua:" - 1))
            log_write(LOG_ERROR, "%s/%s", directory, detail);
        else
            log_write(LOG_ERROR, "%s/init.lua: %s", directory, detail);
        lua_pop(L, 2);
    }
    return restore_directory(cwd) && ok;
}

bool game_load(const char *directory, GameRole role, Game *game) {
    if (game->in_menu && !game->lobby) {
        log_write(LOG_ERROR, "Menu requires a lobby");
        return false;
    }
    game->root = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (game->root < 0) {
        log_write(LOG_ERROR, "Cannot open game directory %s: %s", directory, strerror(errno));
        return false;
    }
    game->lua = luaL_newstate();
    if (!game->lua) {
        log_write(LOG_ERROR, "Cannot create LuaJIT state");
        close(game->root);
        return false;
    }
    game->render_world = true;
    game->directory = directory;
    game->role = role;
    game->textures = texture_create();
    if (!game->textures)
        log_write(LOG_ERROR, "Cannot create texture catalog");
    if (!game->textures || !run_callback(game, run_init, game)) {
        game_close(game);
        return false;
    }
    return true;
}

bool game_start_world(Game *game, uint64_t seed) {
    WorldStart start = {game, seed};
    return game->role == GAME_HOST && !game->frozen && run_callback(game, run_world, &start);
}

bool game_bind_window(Game *game, GameSetTitle set_title, void *window) {
    game->set_title = set_title;
    game->window = window;
    game->window_callback = true;
    bool ok = run_callback(game, run_window, NULL);
    game->window_callback = false;
    return ok;
}

void game_close(Game *game) {
    if (game->lua) {
        game_play_stop(game);
        // Lua finalizers can access files and assign settings during lua_close.
        game->set_title = NULL;
        int cwd = enter_directory(game);
        lua_close(game->lua);
        if (cwd >= 0)
            restore_directory(cwd);
        free(game->console);
        free(game->title);
        game_map_close(game);
        game_play_close(game);
        game_assets_close(game);
        texture_destroy(game->textures);
        close(game->root);
        *game = (Game){0};
    }
}
