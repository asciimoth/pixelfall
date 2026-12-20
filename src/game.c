#define _POSIX_C_SOURCE 200809L

#include "game.h"
#include "game_helpers.h"
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <lauxlib.h>
#include <lualib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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
    const char *key = string_at(L, 2);
    if (!key)
        return luaL_error(L, "expected a string key in game");
    lua_pushvalue(L, 2);
    lua_rawget(L, lua_upvalueindex(1));
    if (!lua_isnil(L, -1))
        return luaL_error(L, "game.%s is read-only", key);
    lua_pop(L, 1);
    if (strcmp(key, "name") && strcmp(key, "title") && strcmp(key, "seed") &&
        strcmp(key, "on_role"))
        return luaL_error(L, "unknown game setting '%s'", key);
    lua_rawset(L, 1);
    return 0;
}

typedef struct {
    GameConfig config;
    GameRole role;
} Startup;

static int run_init(lua_State *L) {
    Startup *startup = lua_touserdata(L, 1);
    GameConfig *game = &startup->config;
    luaL_openlibs(L);
    lua_getglobal(L, "package");
    lua_pushliteral(L, "./?.lua;./?/init.lua");
    lua_setfield(L, -2, "path");
    lua_pushliteral(L, "");
    lua_setfield(L, -2, "cpath");
    lua_pop(L, 1);

    lua_newtable(L);
    int settings = lua_gettop(L);
    lua_newtable(L);
    // Keep host functions behind __index so writes to them go through __newindex.
    lua_newtable(L);
    lua_pushcfunction(L, game_log);
    lua_setfield(L, -2, "log");
    game_helpers_register(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, "__index");
    lua_pushcclosure(L, set_setting, 1);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, settings);
    lua_pushvalue(L, settings);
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
        if (!lua_isfunction(L, -1))
            return luaL_error(L, "game.on_role must be a function or nil");
        lua_pushstring(L, startup->role == GAME_CLIENT ? "client" : "host");
        lua_call(L, 1, 0);
    }

    // Read the final settings directly from the game table.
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

    lua_pushliteral(L, "title");
    lua_rawget(L, settings);
    const char *title = lua_isnil(L, -1) ? game->name : string_at(L, -1);
    if (!title || !*title || strlen(title) >= sizeof game->title)
        return luaL_error(L, "game.title must be a string of 1 to 255 bytes without NUL");
    strcpy(game->title, title);
    lua_pop(L, 1);
    lua_pushliteral(L, "seed");
    lua_rawget(L, settings);
    if (!lua_isnil(L, -1)) {
        if (!game_helpers_read_seed(L, -1, &game->seed))
            return luaL_error(L, "game.seed must be a nonnegative exact integer below 2^53 or an "
                                 "unsigned 64-bit decimal string");
        game->seeded = true;
    }
    return 0;
}

bool game_load(const char *directory, GameRole role, GameConfig *config) {
    // Give require, dofile and io.open the same root. Restore the caller's
    // directory before opening any recording or starting the session.
    int cwd = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (cwd < 0 || chdir(directory) != 0) {
        log_write(LOG_ERROR, "Cannot enter game directory %s: %s", directory, strerror(errno));
        if (cwd >= 0)
            close(cwd);
        return false;
    }
    Startup startup = {.role = role};
    lua_State *L = luaL_newstate();
    bool ok = false;
    if (!L)
        log_write(LOG_ERROR, "Cannot create LuaJIT state");
    else {
        ok = lua_cpcall(L, run_init, &startup) == 0;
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
        }
        lua_close(L);
    }
    if (fchdir(cwd) != 0) {
        log_write(LOG_ERROR, "Cannot restore working directory: %s", strerror(errno));
        ok = false;
    }
    close(cwd);
    if (ok)
        *config = startup.config;
    return ok;
}
