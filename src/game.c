#define _POSIX_C_SOURCE 200809L

#include "game.h"
#include "game_assets.h"
#include "game_play.h"
#include "game_local.h"
#include "game_text.h"
#include "game_map.h"
#include "game_helpers.h"
#include "log.h"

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

enum { LOG_DEPTH = 8 };
typedef struct {
    char text[4096];
    size_t used;
    int ancestors[LOG_DEPTH];
} Message;

static void append(Message *m, const char *s) {
    while (*s && m->used < sizeof m->text)
        m->text[m->used++] = *s++;
}

static const char *finish(Message *m) {
    if (m->used == sizeof m->text) {
        // Keep the last complete UTF-8 character before the truncation marker.
        size_t end = sizeof m->text - sizeof "...";
        while (end && ((unsigned char)m->text[end] & 0xc0) == 0x80)
            --end;
        memcpy(m->text + end, "...", sizeof "...");
    } else
        m->text[m->used] = '\0';
    return m->text;
}

// Keep binary strings on one log line. Quote strings inside tables so that
// e.g. a string key "1" remains distinct from the number 1.
static void format_string(Message *m, const char *s, size_t size, bool quote) {
    if (quote)
        append(m, "\"");
    for (size_t i = 0; i < size && m->used < sizeof m->text; ++i) {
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
            if (m->used < sizeof m->text)
                m->text[m->used++] = (char)c;
        }
    }
    if (quote)
        append(m, "\"");
}

// Use positive stack indices and leave both keys and values untouched for
// lua_next. Only ancestors indicate cycles. Siblings may share a table.
static void format_value(lua_State *L, Message *m, int index, int depth) {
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
        format_string(m, s, size, depth != 0);
        break;
    }
    case LUA_TTABLE:
        for (int i = 0; i < depth; ++i)
            if (lua_rawequal(L, index, m->ancestors[i])) {
                append(m, "<cycle>");
                return;
            }
        if (depth == LOG_DEPTH) {
            append(m, "...");
            return;
        }
        m->ancestors[depth] = index;
        append(m, "{");
        lua_pushnil(L);
        bool first = true;
        while (lua_next(L, index)) {
            if (m->used == sizeof m->text) {
                lua_pop(L, 2);
                break;
            }
            append(m, first ? "[" : ", [");
            first = false;
            format_value(L, m, lua_gettop(L) - 1, depth + 1);
            append(m, "] = ");
            format_value(L, m, lua_gettop(L), depth + 1);
            lua_pop(L, 1);
        }
        append(m, "}");
        break;
    default:
        append(m, "<");
        append(m, lua_typename(L, type));
        append(m, ">");
        break;
    }
}

// Lua strings may contain embedded zeros, unlike paths, option names and SDL titles.
static const char *string_at(lua_State *L, int index) {
    if (lua_type(L, index) != LUA_TSTRING)
        return NULL;
    size_t size;
    const char *s = lua_tolstring(L, index, &size);
    return strlen(s) == size ? s : NULL;
}

static int game_log(lua_State *L) {
    const char *name = string_at(L, 1);
    LogLevel level;
    if (!name || !log_parse_level(name, &level) || level == LOG_OFF)
        return luaL_error(L, "expected log level debug, info, warn or error");
    luaL_checkany(L, 2);
    if (!log_enabled(level))
        return 0;
    luaL_checkstack(L, 2 * LOG_DEPTH, "logging a table");
    Message message = {0};
    for (int i = 2; i <= lua_gettop(L) && message.used < sizeof message.text; ++i) {
        if (i > 2)
            append(&message, " ");
        format_value(L, &message, i, 0);
    }
    log_write(level, "%s", finish(&message));
    return 0;
}

static int set_setting(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    const char *key = string_at(L, 2);
    if (!key)
        return luaL_error(L, "expected a string key in game");
    if (!strcmp(key, "title")) {
        const char *title = game->name;
        if (!lua_isnil(L, 3)) {
            title = string_at(L, 3);
            if (!title || !*title || strlen(title) >= sizeof game->title)
                return luaL_error(L, "game.title must be a string of 1 to 255 bytes without NUL");
        }
        if (game->set_title) {
            const char *error = game->set_title(game->window, title);
            if (error)
                return luaL_error(L, "cannot set game.title: %s", error);
        }
        strcpy(game->title, title);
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
        const char *mode = lua_isnil(L, 3) ? "native" : string_at(L, 3);
        if (!mode || (strcmp(mode, "native") && strcmp(mode, "composition") && strcmp(mode, "all")))
            return luaL_error(L, "expected native, composition or all");
        game->draw_candidates = !strcmp(mode, "all");
        game->draw_composition = game->draw_candidates || !strcmp(mode, "composition");
    } else if (!strcmp(key, "name") || !strcmp(key, "seed")) {
        // The required name is copied only after on_role finishes.
        if (*game->name)
            return luaL_error(L, "game.%s is read-only after startup", key);
    } else if (!strcmp(key, "on_role") || !strcmp(key, "on_world") || !strcmp(key, "on_window") ||
               !strcmp(key, "on_event") || !strcmp(key, "on_motion") || !strcmp(key, "on_sample") ||
               !strcmp(key, "on_characters") || !strcmp(key, "on_preview") ||
               !strcmp(key, "on_draw") || game_play_callback(key)) {
        if (game->frozen && game_play_callback(key))
            return luaL_error(L, "gameplay callbacks are frozen");
        if (!lua_isnil(L, 3) && !lua_isfunction(L, 3))
            return luaL_error(L, "game.%s must be a function or nil", key);
        if (!strcmp(key, "on_motion"))
            game->watch_motion = !lua_isnil(L, 3);
        if (!strcmp(key, "on_characters")) {
            game->watch_characters = !lua_isnil(L, 3);
            game->viewer_slot = PLAYERS;
        }
    } else {
        lua_pushvalue(L, 2);
        lua_rawget(L, lua_upvalueindex(2));
        if (!lua_isnil(L, -1))
            return luaL_error(L, "game.%s is read-only", key);
        return luaL_error(L, "unknown game setting '%s'", key);
    }
    // Keep the public table empty so even a second write invokes __newindex.
    lua_rawset(L, lua_upvalueindex(2));
    return 0;
}

static int run_init(lua_State *L) {
    Game *game = lua_touserdata(L, 1);
    luaL_openlibs(L);
    lua_getglobal(L, "package");
    lua_pushliteral(L, "./?.lua;./?/init.lua");
    lua_setfield(L, -2, "path");
    lua_pushliteral(L, "");
    lua_setfield(L, -2, "cpath");
    lua_pop(L, 1);

    lua_newtable(L);
    int settings = lua_gettop(L);
    lua_pushcfunction(L, game_log);
    lua_setfield(L, settings, "log");
    game_helpers_register(L, game);
    game_assets_register(L, game);
    game_play_register(L, game);
    game_local_register(L, game);
    game_text_register(L, game);
    lua_newtable(L);
    lua_setfield(L, settings, "window");
    game_map_register(L, game);

    lua_newtable(L);
    lua_newtable(L);
    lua_pushvalue(L, settings);
    lua_setfield(L, -2, "__index");
    lua_pushvalue(L, 1);
    lua_pushvalue(L, settings);
    lua_pushcclosure(L, set_setting, 2);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "game");

    if (luaL_loadfile(L, "init.lua"))
        return lua_error(L);
    lua_call(L, 0, 1);
    if (!lua_isnil(L, -1))
        return luaL_error(L, "assign settings on game without returning a value from init.lua");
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
    const char *name = string_at(L, -1);
    if (!name || !*name || strlen(name) > GAME_NAME_MAX)
        return luaL_error(L, "game.name must be a string of 1 to %d bytes without NUL",
                          GAME_NAME_MAX);
    strcpy(game->name, name);
    lua_pop(L, 1);

    if (!*game->title)
        strcpy(game->title, game->name);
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
    lua_getglobal(L, "game");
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
    lua_getglobal(L, "game");
    lua_getfield(L, -1, "on_window");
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
        Message error = {0};
        if (lua_checkstack(L, 2 * LOG_DEPTH))
            format_value(L, &error, lua_gettop(L), 0);
        else
            append(&error, luaL_typename(L, -1));
        const char *detail = finish(&error);
        if (!strncmp(detail, "init.lua:", sizeof "init.lua:" - 1))
            log_write(LOG_ERROR, "%s/%s", directory, detail);
        else
            log_write(LOG_ERROR, "%s/init.lua: %s", directory, detail);
        lua_pop(L, 1);
    }
    return restore_directory(cwd) && ok;
}

bool game_load(const char *directory, GameRole role, Game *game) {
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
        game_map_close(game);
        game_play_close(game);
        game_assets_close(game);
        free(game->image_buffer);
        texture_destroy(game->textures);
        close(game->root);
        *game = (Game){0};
    }
}
