#include "game_text.h"
#include "game_font.h"
#include "game_play.h"
#include "game_local.h"

#include <lauxlib.h>
#include <pango/pangocairo.h>

#define LAYOUT "pixelfall.layout"
enum { MAX_PIXELS = G_MAXINT / PANGO_SCALE };

typedef struct {
    int first, last;
    GArray *rects;
} Selection;

typedef struct {
    Game *game;
    PangoLayout *layout;
    int length;
    int caret;
    PangoRectangle cursor;
    Selection highlight, underline;
} Text;

void game_text_local(lua_State *L, const Game *game) {
    if (!game->window_callback && !game->draw)
        luaL_error(L, "text layout requires a local window callback");
}

static int valid_utf8(lua_State *L) {
    luaL_checktype(L, 1, LUA_TSTRING);
    size_t size;
    const char *text = lua_tolstring(L, 1, &size);
    lua_pushboolean(L, size <= G_MAXSSIZE && g_utf8_validate(text, size, NULL));
    return 1;
}

const char *game_text_string(lua_State *L, int index, size_t max) {
    luaL_checktype(L, index, LUA_TSTRING);
    size_t size;
    const char *text = lua_tolstring(L, index, &size);
    luaL_argcheck(L, size <= max && size <= G_MAXSSIZE && g_utf8_validate(text, size, NULL), index,
                  "invalid or oversized UTF-8 text");
    return text;
}

int game_text_coordinate(lua_State *L, int arg) {
    return game_play_integer(L, arg, G_MININT / PANGO_SCALE, MAX_PIXELS);
}

static int checked_offset(lua_State *L, const char *text, int length, int arg) {
    int offset = game_play_integer(L, arg, 0, length);
    luaL_argcheck(L, (text[offset] & 0xc0) != 0x80, arg, "inside a UTF-8 sequence");
    return offset;
}

static int byte_offset(lua_State *L, const Text *handle, int arg) {
    return checked_offset(L, pango_layout_get_text(handle->layout), handle->length, arg);
}

// Lua owns the scratch array so a validation error also releases its storage.
static void decorate(lua_State *L, PangoLayout *layout) {
    static const char *const names[] = {"bold", "italic", "underline", "strike", NULL};
    enum { BOLD, ITALIC, UNDERLINE, STRIKE };
    typedef struct {
        int first, last, style;
    } Span;
    luaL_checktype(L, 5, LUA_TTABLE);
    size_t count = lua_objlen(L, 5);
    luaL_argcheck(L, count <= G_MAXINT && count <= SIZE_MAX / sizeof(Span), 5, "too many spans");
    size_t keys = 0;
    lua_pushnil(L);
    while (lua_next(L, 5)) {
        game_play_integer(L, -2, 1, (int)count);
        ++keys;
        lua_pop(L, 1);
    }
    luaL_argcheck(L, keys == count, 5, "expected a dense array of text spans");
    if (!count)
        return;

    const char *text = pango_layout_get_text(layout);
    int length = (int)lua_objlen(L, 1);
    Span *spans = lua_newuserdata(L, count * sizeof *spans);
    for (int i = 0; i < (int)count; ++i) {
        lua_rawgeti(L, 5, i + 1);
        luaL_checktype(L, -1, LUA_TTABLE);
        lua_getfield(L, -1, "style");
        game_text_string(L, -1, 16);
        spans[i].style = luaL_checkoption(L, -1, NULL, names);
        lua_pop(L, 1);
        lua_getfield(L, -1, "first");
        lua_getfield(L, -2, "last");
        int first = lua_isnil(L, -2) ? 0 : checked_offset(L, text, length, -2);
        int last = lua_isnil(L, -1) ? length : checked_offset(L, text, length, -1);
        luaL_argcheck(L, first < last, 5, "expected a nonempty text range");
        spans[i].first = first;
        spans[i].last = last;
        lua_pop(L, 3);
    }
    PangoAttrList *existing = pango_layout_get_attributes(layout);
    PangoAttrList *attrs = existing ? pango_attr_list_copy(existing) : pango_attr_list_new();
    for (size_t i = 0; i < count; ++i) {
        PangoAttribute *attr;
        switch (spans[i].style) {
        case BOLD:
            attr = pango_attr_weight_new(PANGO_WEIGHT_BOLD);
            break;
        case ITALIC:
            attr = pango_attr_style_new(PANGO_STYLE_ITALIC);
            break;
        case UNDERLINE:
            attr = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
            break;
        default:
            attr = pango_attr_strikethrough_new(true);
            break;
        }
        attr->start_index = spans[i].first;
        attr->end_index = spans[i].last;
        pango_attr_list_insert(attrs, attr);
    }
    pango_layout_set_attributes(layout, attrs);
    pango_attr_list_unref(attrs);
    lua_pop(L, 1);
}

static int create(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    game_text_local(L, game);
    const char *text = game_text_string(L, 1, G_MAXINT - 1);
    int size = lua_isnoneornil(L, 2) ? 0 : game_play_integer(L, 2, 1, MAX_PIXELS);
    int width = lua_isnoneornil(L, 3) ? 0 : game_play_integer(L, 3, 1, MAX_PIXELS);
    luaL_argcheck(L, lua_gettop(L) <= 5, 6, "too many layout arguments");
    bool styled = !lua_isnoneornil(L, 5);
    lua_settop(L, 5);
    Text *handle = lua_newuserdata(L, sizeof *handle);
    *handle = (Text){.game = game, .length = (int)lua_objlen(L, 1), .caret = -1};
    luaL_getmetatable(L, LAYOUT);
    lua_setmetatable(L, -2);

    PangoLayout *layout = handle->layout = game_font_layout(L, text, size);
    if (styled)
        decorate(L, layout);
    if (width) {
        pango_layout_set_width(layout, width * PANGO_SCALE);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    }
    return 1;
}

static int release(lua_State *L) {
    Text *handle = luaL_checkudata(L, 1, LAYOUT);
    g_clear_object(&handle->layout);
    g_clear_pointer(&handle->highlight.rects, g_array_unref);
    g_clear_pointer(&handle->underline.rects, g_array_unref);
    return 0;
}

static Text *check_layout(lua_State *L, int index) {
    Text *handle = luaL_checkudata(L, index, LAYOUT);
    game_text_local(L, handle->game);
    luaL_argcheck(L, handle->layout != NULL, index, "released layout");
    return handle;
}

PangoLayout *game_text_layout(lua_State *L, int index) {
    return check_layout(L, index)->layout;
}

static int dimensions(lua_State *L) {
    int width, height;
    pango_layout_get_pixel_size(game_text_layout(L, 1), &width, &height);
    lua_pushinteger(L, width);
    lua_pushinteger(L, height);
    return 2;
}

static int caret(lua_State *L) {
    Text *handle = check_layout(L, 1);
    int offset = byte_offset(L, handle, 2);
    if (offset != handle->caret) {
        pango_layout_get_cursor_pos(handle->layout, offset, &handle->cursor, NULL);
        handle->caret = offset;
    }
    PangoRectangle rect = handle->cursor;
    lua_pushinteger(L, PANGO_PIXELS(rect.x));
    lua_pushinteger(L, PANGO_PIXELS(rect.y));
    lua_pushinteger(L, PANGO_PIXELS(rect.height));
    return 3;
}

static int hit(lua_State *L) {
    PangoLayout *layout = game_text_layout(L, 1);
    int x = game_text_coordinate(L, 2);
    int y = game_text_coordinate(L, 3);
    int index, trailing;
    bool inside =
        pango_layout_xy_to_index(layout, x * PANGO_SCALE, y * PANGO_SCALE, &index, &trailing);
    const char *text = pango_layout_get_text(layout);
    lua_pushinteger(L, g_utf8_offset_to_pointer(text + index, trailing) - text);
    lua_pushboolean(L, inside);
    return 2;
}

static int move(lua_State *L) {
    static const char *const modes[] = {"previous", "next",  "word_start", "word_end",
                                        "left",     "right", NULL};
    enum { PREVIOUS, NEXT, WORD_START, WORD_END, LEFT, RIGHT };
    Text *handle = check_layout(L, 1);
    PangoLayout *layout = handle->layout;
    const char *text = pango_layout_get_text(layout);
    int index = byte_offset(L, handle, 2);
    game_text_string(L, 3, 16);
    int mode = luaL_checkoption(L, 3, NULL, modes);
    if (mode == LEFT || mode == RIGHT) {
        int target, trailing;
        pango_layout_move_cursor_visually(layout, true, index, 0, mode == LEFT ? -1 : 1, &target,
                                          &trailing);
        if (target >= 0 && target != G_MAXINT) {
            int offset = (int)(g_utf8_offset_to_pointer(text + target, trailing) - text);
            // Across a soft wrap Pango can return the previous cluster's trailing
            // edge at the same byte offset. Our caret stores only an offset, so
            // step to that cluster's leading edge instead of getting stuck.
            index = offset == index ? target : offset;
        }
    } else {
        // Pango attributes use character indices. Lua slices use byte offsets.
        int count;
        const PangoLogAttr *attrs = pango_layout_get_log_attrs_readonly(layout, &count);
        int step = mode == PREVIOUS || mode == WORD_START ? -1 : 1;
        // Start at the nearer end. Keep the byte pointer alongside the
        // character index so Backspace at the end needs no prefix scan.
        const char *p = text + index;
        int pos = index <= handle->length / 2
                      ? (int)g_utf8_pointer_to_offset(text, p)
                      : count - 1 - (int)g_utf8_pointer_to_offset(p, text + handle->length);
        while (pos + step >= 0 && pos + step < count) {
            pos += step;
            p = step > 0 ? g_utf8_next_char(p) : g_utf8_prev_char(p);
            if (attrs[pos].is_cursor_position && (mode != WORD_START || attrs[pos].is_word_start) &&
                (mode != WORD_END || attrs[pos].is_word_end))
                break;
        }
        index = (int)(p - text);
    }
    lua_pushinteger(L, index);
    return 1;
}

// A logical selection can occupy multiple disjoint spans on a bidirectional line.
static GArray *collect_ranges(lua_State *L, int index, bool underline) {
    Text *handle = check_layout(L, index);
    int first = byte_offset(L, handle, index + 1);
    int last = byte_offset(L, handle, index + 2);
    luaL_argcheck(L, last >= first, index + 2, "reversed selection");
    Selection *cached = underline ? &handle->underline : &handle->highlight;
    if (cached->rects && first == cached->first && last == cached->last)
        return cached->rects;

    // Grow by actual visual ranges, independent of the document's byte count.
    GArray *rects = g_array_new(false, false, sizeof(GameTextRect));
    PangoLayoutIter *iter = pango_layout_get_iter(handle->layout);
    do {
        PangoLayoutLine *line = pango_layout_iter_get_line_readonly(iter);
        if (first == last || last <= line->start_index)
            break;
        if (first >= line->start_index + line->length)
            continue;
        PangoRectangle bounds;
        pango_layout_iter_get_line_extents(iter, NULL, &bounds);
        int *ranges, n;
        pango_layout_line_get_x_ranges(line, first, last, &ranges, &n);
        if ((guint)n > G_MAXINT - rects->len) {
            g_free(ranges);
            pango_layout_iter_free(iter);
            g_array_unref(rects);
            luaL_error(L, "too many selection spans");
        }
        for (int i = 0; i < n; ++i) {
            int x = ranges[2u * i], end = ranges[2u * i + 1];
            GameTextRect r = {PANGO_PIXELS(x), PANGO_PIXELS(bounds.y), PANGO_PIXELS(end - x),
                              PANGO_PIXELS(bounds.height)};
            g_array_append_val(rects, r);
        }
        g_free(ranges);
    } while (pango_layout_iter_next_line(iter));
    pango_layout_iter_free(iter);
    g_clear_pointer(&cached->rects, g_array_unref);
    *cached = (Selection){first, last, rects};
    return rects;
}

const GameTextRect *game_text_ranges(lua_State *L, int index, bool underline, size_t *count) {
    GArray *rects = collect_ranges(L, index, underline);
    *count = rects->len;
    return (const GameTextRect *)rects->data;
}

static int push_ranges(lua_State *L) {
    GArray *rects = lua_touserdata(L, 1);
    lua_createtable(L, (int)rects->len, 0);
    for (guint i = 0; i < rects->len; ++i) {
        GameTextRect r = g_array_index(rects, GameTextRect, i);
        lua_createtable(L, 0, 4);
        game_local_number(L, "x", r.x);
        game_local_number(L, "y", r.y);
        game_local_number(L, "width", r.width);
        game_local_number(L, "height", r.height);
        lua_rawseti(L, -2, (int)i + 1);
    }
    return 1;
}

static int selection(lua_State *L) {
    // Lua allocations may run a finalizer that queries another range.
    lua_settop(L, 3);
    lua_pushcfunction(L, push_ranges);
    GArray *rects = collect_ranges(L, 1, false);
    lua_pushlightuserdata(L, rects);
    g_array_ref(rects);
    int status = lua_pcall(L, 1, 1, 0);
    g_array_unref(rects);
    return status ? lua_error(L) : 1;
}

void game_text_register(lua_State *L, Game *game) {
    static const luaL_Reg methods[] = {
        {"size", dimensions}, {"caret", caret},         {"hit", hit},
        {"move", move},       {"selection", selection}, {NULL, NULL}};
    game_font_register(L, game);
    luaL_newmetatable(L, LAYOUT);
    lua_pushcfunction(L, release);
    lua_setfield(L, -2, "__gc");
    lua_newtable(L);
    luaL_setfuncs(L, methods, 0);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, create, 1);
    lua_setfield(L, -2, "layout");
    lua_pushcfunction(L, valid_utf8);
    lua_setfield(L, -2, "valid_utf8");
}
