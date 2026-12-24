#include "console.h"

#include <glib.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

Console *console_get(Game *game) {
    if (!game->console && game->interactive)
        game->console = calloc(1, sizeof *game->console);
    return game->console;
}

static void append(Console *c, ConsoleKind kind, const char *text, size_t length) {
    ConsoleLine *line = &c->lines[c->serial++ % CONSOLE_LINES];
    if (c->count < CONSOLE_LINES)
        ++c->count;
    line->kind = kind;
    // Lua strings can contain NULs and arbitrary bytes. Bound the work before
    // conversion as well as the space occupied by the replacement characters.
    if (length <= CONSOLE_BYTES && g_utf8_validate(text, length, NULL)) {
        memcpy(line->text, text, length);
        line->text[length] = 0;
        return;
    }
    char *valid = g_utf8_make_valid(text, MIN(length, CONSOLE_BYTES));
    if (length > CONSOLE_BYTES || strlen(valid) > CONSOLE_BYTES) {
        char *end = valid + CONSOLE_BYTES - 3;
        while ((*end & 0xc0) == 0x80)
            --end;
        strcpy(end, "…");
    }
    strcpy(line->text, valid);
    g_free(valid);
}

void console_write(Console *c, ConsoleKind kind, const char *text) {
    append(c, kind, text, strlen(text));
}

static int print(lua_State *L) {
    Console *c = console_get(lua_touserdata(L, lua_upvalueindex(1)));
    if (!c)
        return luaL_error(L, "cannot allocate console");
    int count = lua_gettop(L);
    lua_getglobal(L, "tostring");
    char text[CONSOLE_BYTES + 1] = "";
    size_t used = 0;
    for (int i = 1; i <= count; ++i) {
        lua_pushvalue(L, count + 1);
        lua_pushvalue(L, i);
        lua_call(L, 1, 1);
        size_t size;
        const char *s = lua_tolstring(L, -1, &size);
        if (!s)
            return luaL_error(L, "tostring must return a string to print");
        if (i > 1 && used < sizeof text)
            text[used++] = '\t';
        size = MIN(size, sizeof text - used);
        memcpy(text + used, s, size);
        used += size;
        lua_pop(L, 1);
    }
    append(c, CONSOLE_PRINT, text, used);
    return 0;
}

void console_register(Game *game) {
    lua_pushlightuserdata(game->lua, game);
    lua_pushcclosure(game->lua, print, 1);
    lua_setglobal(game->lua, "print");
}

void console_insert(Console *c, const char *text) {
    ConsoleEdit *e = &c->edit;
    int first = MIN(e->cursor, e->anchor), last = MAX(e->cursor, e->anchor);
    size_t bytes = strlen(text), tail = strlen(e->text + last);
    if (bytes > CONSOLE_BYTES - first - tail || !g_utf8_validate(text, bytes, NULL)) {
        console_write(c, CONSOLE_ERROR, "Expected UTF-8 input up to 4096 bytes");
        return;
    }
    memmove(e->text + first + bytes, e->text + last, tail + 1);
    memcpy(e->text + first, text, bytes);
    e->cursor = e->anchor = first + bytes;
}

static bool identifier(const char *at) {
    return *at == '_' || g_unichar_isalnum(g_utf8_get_char(at));
}

void console_move(ConsoleEdit *e, int direction, bool word, bool select) {
    const char *p = e->text + e->cursor;
    if (!select && e->cursor != e->anchor) {
        p = e->text + (direction < 0 ? MIN(e->anchor, e->cursor) : MAX(e->anchor, e->cursor));
    } else if (direction < 0 && p > e->text) {
        p = g_utf8_prev_char(p);
        if (word) {
            while (p > e->text && !identifier(p))
                p = g_utf8_prev_char(p);
            while (p > e->text && identifier(g_utf8_prev_char(p)))
                p = g_utf8_prev_char(p);
        }
    } else if (direction > 0 && *p) {
        if (word) {
            while (identifier(p))
                p = g_utf8_next_char(p);
            while (*p && !identifier(p))
                p = g_utf8_next_char(p);
        } else
            p = g_utf8_next_char(p);
    }
    e->cursor = p - e->text;
    if (!select)
        e->anchor = e->cursor;
}

void console_recall(Console *c, int direction) {
    int index = c->recalled + direction;
    if (index < 0 || index > c->saved)
        return;
    if (!c->recalled)
        c->draft = c->edit;
    c->recalled = index;
    if (!index) {
        c->edit = c->draft;
        return;
    }
    strcpy(c->edit.text, c->history[(c->next + CONSOLE_HISTORY - index) % CONSOLE_HISTORY]);
    c->edit.cursor = c->edit.anchor = strlen(c->edit.text);
}

static int remember(Console *c) {
    // Only accepted submissions enter history. Even a full queue fits.
    _Static_assert(CONSOLE_QUEUE <= CONSOLE_HISTORY, "pending commands need their source");
    const char *source = c->edit.text;
    int last = (c->next + CONSOLE_HISTORY - 1) % CONSOLE_HISTORY;
    if (!c->saved || strcmp(c->history[last], source)) {
        last = c->next;
        strcpy(c->history[last], source);
        c->next = (c->next + 1) % CONSOLE_HISTORY;
        if (c->saved < CONSOLE_HISTORY)
            ++c->saved;
    }
    c->edit = (ConsoleEdit){0};
    c->recalled = 0;
    return last;
}

static bool incomplete(lua_State *L) {
    const char *error = lua_tostring(L, -1);
    return error && g_str_has_suffix(error, "'<eof>'");
}

typedef struct {
    Console *console;
    bool force;
} Submission;

static int compile(lua_State *L) {
    Submission *s = lua_touserdata(L, 1);
    Console *c = s->console;
    const char *source = c->edit.text;
    // Prefer expressions, including multiple results. Never run a chunk
    // twice to decide whether it was an expression or a statement.
    const char *expr = lua_pushfstring(L, "return %s", source);
    int status = luaL_loadbufferx(L, expr, strlen(expr), "=console", "t");
    if (status == LUA_ERRSYNTAX) {
        bool more = incomplete(L);
        lua_pop(L, 1);
        status = luaL_loadbufferx(L, source, strlen(source), "=console", "t");
        if (!s->force && status == LUA_ERRSYNTAX && (more || incomplete(L))) {
            c->edit.cursor = c->edit.anchor = strlen(source);
            console_insert(c, "\n");
            return 0;
        }
    }
    if (status && !c->pending) {
        console_write(c, CONSOLE_INPUT, source);
        remember(c);
        return lua_error(L);
    }
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    c->commands[c->pending++] = (ConsoleCommand){remember(c), ref};
    return 0;
}

static void report(lua_State *L, Console *c) {
    size_t size;
    const char *message = lua_tolstring(L, -1, &size);
    if (message)
        append(c, CONSOLE_ERROR, message, size);
    else
        console_write(c, CONSOLE_ERROR, luaL_typename(L, -1));
    lua_pop(L, 1);
}

// Inspect plain tables and table-backed proxies (including API namespaces) without
// executing a getter or any part of the draft just to offer completions.
static bool push_index(lua_State *L) {
    if (!lua_getmetatable(L, -1))
        return false;
    lua_pushliteral(L, "__index");
    lua_rawget(L, -2);
    lua_remove(L, -2);
    if (lua_istable(L, -1))
        return true;
    lua_pop(L, 1);
    return false;
}

static int compare_names(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static const char *matching_name(lua_State *L, const char *prefix, size_t length) {
    if (lua_type(L, -2) != LUA_TSTRING)
        return NULL;
    size_t n;
    const char *name = lua_tolstring(L, -2, &n);
    if (!n || n < length || n > CONSOLE_BYTES || memcmp(name, prefix, length) ||
        g_ascii_isdigit(*name))
        return NULL;
    for (size_t i = length; i < n; ++i)
        if (!g_ascii_isalnum(name[i]) && name[i] != '_')
            return NULL;
    return name;
}

// lua_next misses unset settings, optional callbacks and fields supplied by
// C getters. Offer them without reading state outside a tick or view.
static const char *const implicit_fields[] = {
    "game.seed",
    "game.rules_version",
    "game.state",
    "game.on_role",
    "game.on_world",
    "game.on_start",
    "game.on_stop",
    "game.on_tick",
    "game.on_view",
    "game.on_player_join",
    "game.on_player_leave",
    "world.layout",
    "world.on_prop",
    "world.damage_sources.players",
    "world.damage_sources.props",
    "world.damage_handlers.players",
    "world.damage_handlers.props",
    "net.on_client_message",
    "net.on_host_message",
    "net.lobby.slot",
    "net.lobby.count",
    "net.lobby.tick",
    "net.lobby.seed",
    "window.title",
    "window.text_input",
    "window.ime_ui",
    "window.render_world",
    "window.frame_details",
    "window.refresh_on_draw",
    "window.on_open",
    "window.on_event",
    "window.on_motion",
    "window.on_sample",
    "window.on_characters",
    "window.on_preview",
    "window.on_draw",
    "window.camera.follow",
    "window.camera.x",
    "window.camera.y",
    "window.clipboard",
    "window.has_clipboard_text",
    "window.capture_mouse",
    "window.cursor",
    "window.cursor_visible",
    "asset.presentation.spray_width",
    "asset.presentation.spray_height",
    "asset.presentation.parallax_x",
    "asset.presentation.parallax_y",
    "asset.presentation.flash_hold",
    "texture.binding.spray",
    "texture.binding.robe",
    "texture.binding.sky",
    "texture.binding.flash",
};

static int complete(lua_State *L) {
    Console *c = lua_touserdata(L, 1);
    ConsoleEdit *e = &c->edit;
    if (e->cursor != e->anchor)
        return 0;
    const char *end = e->text + e->cursor;
    const char *start = end;
    while (start > e->text && (g_ascii_isalnum(start[-1]) || start[-1] == '_' || start[-1] == '.'))
        --start;
    if (start == end) {
        console_insert(c, "    ");
        return 0;
    }
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    const char *path = start, *dot;
    while ((dot = memchr(start, '.', end - start))) {
        if (!lua_istable(L, -1))
            return 0;
        lua_pushlstring(L, start, dot - start);
        lua_rawget(L, -2);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            if (!push_index(L))
                return 0;
            lua_remove(L, -2);
            lua_pushlstring(L, start, dot - start);
            lua_rawget(L, -2);
        }
        lua_remove(L, -2);
        start = dot + 1;
    }
    size_t length = end - start;
    const char *names[256];
    size_t count = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(implicit_fields); ++i) {
        const char *field = implicit_fields[i];
        const char *name = strrchr(field, '.') + 1;
        if (name - field == start - path && !strncmp(field, path, end - path))
            names[count++] = name;
    }
    int first = lua_gettop(L);
    push_index(L);
    int last = lua_gettop(L);
    for (int table = first; table <= last; ++table) {
        if (!lua_istable(L, table))
            continue;
        lua_pushnil(L);
        while (lua_next(L, table)) {
            const char *name = matching_name(L, start, length);
            lua_pop(L, 1);
            if (!name)
                continue;
            if (count == G_N_ELEMENTS(names)) {
                console_write(c, CONSOLE_HINT, "Too many matches. Type a longer prefix.");
                return 0;
            }
            names[count++] = name;
        }
    }
    if (!count) {
        console_write(c, CONSOLE_HINT, "No matching names");
        return 0;
    }
    qsort(names, count, sizeof *names, compare_names);
    size_t unique = 1;
    for (size_t i = 1; i < count; ++i)
        if (strcmp(names[i], names[unique - 1]))
            names[unique++] = names[i];
    count = unique;
    size_t common = length;
    while (names[0][common] && names[0][common] == names[count - 1][common])
        ++common;
    if (common > length) {
        char *suffix = g_strndup(names[0] + length, common - length);
        // Reuse matching text to the right of the caret.
        while (e->text[e->anchor] && e->text[e->anchor] == suffix[e->anchor - e->cursor])
            ++e->anchor;
        console_insert(c, suffix);
        g_free(suffix);
    } else if (count > 1) {
        GString *list = g_string_new(names[0]);
        for (size_t i = 1; i < count && list->len <= CONSOLE_BYTES; ++i)
            g_string_append_printf(list, "   %s", names[i]);
        console_write(c, CONSOLE_HINT, list->str);
        g_string_free(list, true);
    }
    return 0;
}

void console_complete(Game *game) {
    if (lua_cpcall(game->lua, complete, game->console))
        report(game->lua, game->console);
}

void console_submit(GameLocal local, bool force) {
    Game *game = local.game;
    Console *c = game->console;
    if (!c->edit.text[strspn(c->edit.text, " \t\r\n")]) {
        c->edit = (ConsoleEdit){0};
        return;
    }
    if (c->pending == CONSOLE_QUEUE) {
        console_write(c, CONSOLE_ERROR, "Command queue full. Try again next frame.");
        return;
    }
    if (lua_cpcall(game->lua, compile, &(Submission){c, force}))
        report(game->lua, c);
    if (c->pending)
        c->local = local;
}

static int traceback(lua_State *L) {
    const char *message = lua_tostring(L, 1);
    // Keep source locations in script failures. LuaJIT's native frames
    // otherwise bury short errors under internal function addresses.
    if (!message) {
        lua_pushcfunction(L, game_format_result);
        lua_pushvalue(L, 1);
        lua_call(L, 1, 1);
        message = lua_tostring(L, -1);
    }
    if (lua_objlen(L, -1) >= CONSOLE_BYTES)
        return 1;
    lua_pushvalue(L, -1);
    lua_Debug frame;
    for (int level = 1; level <= 8 && lua_getstack(L, level, &frame); ++level) {
        if (!lua_getinfo(L, "Sl", &frame) || frame.currentline < 1)
            continue;
        const char *where = lua_pushfstring(L, "%s:%d", frame.short_src, frame.currentline);
        if (g_str_has_prefix(message, where))
            lua_pop(L, 1);
        else {
            lua_pushliteral(L, "\n  at ");
            lua_insert(L, -2);
            lua_concat(L, 3);
        }
    }
    return 1;
}

static int execute(lua_State *L) {
    Console *c = lua_touserdata(L, 1);
    lua_pushcfunction(L, traceback);
    for (int i = 0; i < c->pending; ++i) {
        ConsoleCommand cmd = c->commands[i];
        console_write(c, CONSOLE_INPUT, c->history[cmd.history]);
        lua_rawgeti(L, LUA_REGISTRYINDEX, cmd.ref);
        luaL_unref(L, LUA_REGISTRYINDEX, cmd.ref);
        if (!lua_isfunction(L, -1) || lua_pcall(L, 0, LUA_MULTRET, 2)) {
            report(L, c);
        } else if (lua_gettop(L) > 2) {
            luaL_checkstack(L, 1, "formatting command results");
            lua_pushcfunction(L, game_format_result);
            lua_insert(L, 3);
            if (lua_pcall(L, lua_gettop(L) - 3, 1, 0))
                report(L, c);
            else {
                console_write(c, CONSOLE_RESULT, lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        }
    }
    return 0;
}

void console_run(Game *game) {
    Console *c = game->console;
    if (!console_pending(game))
        return;
    game->local = &c->local;
    game->window_callback = game->window != NULL;
    if (lua_cpcall(game->lua, execute, c))
        report(game->lua, c);
    game->window_callback = false;
    game->local = NULL;
    c->pending = 0;
    c->local = (GameLocal){0};
}
