#define _POSIX_C_SOURCE 200809L

#include "game_font.h"
#include "game_play.h"
#include "game_text.h"

#include <errno.h>
#include <lauxlib.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-fontmap.h>
#include <png.h>
#include <string.h>

#define FONT "pixelfall.font"
#define PRIVATE_FAMILY "Pixelfall Game Font"

typedef struct {
    PangoFontMap *map;
    cairo_surface_t *atlas;
    GHashTable *cells;
    int width, height;
} Font;

static Font *new_font(lua_State *L) {
    Font *font = lua_newuserdata(L, sizeof *font);
    *font = (Font){0};
    luaL_getmetatable(L, FONT);
    lua_setmetatable(L, -2);
    return font;
}

static int release(lua_State *L) {
    Font *font = luaL_checkudata(L, 1, FONT);
    g_clear_object(&font->map);
    g_clear_pointer(&font->atlas, cairo_surface_destroy);
    g_clear_pointer(&font->cells, g_hash_table_unref);
    return 0;
}

static void close_file(gpointer file) {
    fclose(file);
}

// Fontconfig and FreeType reopen filenames lazily. Keep the checked files
// open for as long as any layout or viewer cache still references the map.
static int load(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    game_text_local(L, game);
    int count = lua_gettop(L);
    luaL_argcheck(L, count > 0, 1, "expected a font file");
    for (int i = 1; i <= count; ++i)
        game_text_string(L, i, SIZE_MAX);

    Font *font = new_font(L);
    FcConfig *config = FcInitLoadConfigAndFonts();
    if (!config)
        return luaL_error(L, "cannot initialize Fontconfig");
    GPtrArray *files = g_ptr_array_new_with_free_func(close_file);
    const char *error = NULL;
    const char *path = NULL;
    for (int i = 1; i <= count; ++i) {
        path = lua_tostring(L, i);
        FILE *file = game_open_file(game->root, path);
        if (!file) {
            error = strerror(errno);
            goto done;
        }
        g_ptr_array_add(files, file);
        char *name = game_file_name(file);
        bool added = name && FcConfigAppFontAddFile(config, (const FcChar8 *)name);
        g_free(name);
        if (!added) {
            error = "invalid font file";
            goto done;
        }
    }
    // A private family selects these faces even when another version of
    // the same font is installed. Keep system fonts available for fallback.
    FcFontSet *set = FcConfigGetFonts(config, FcSetApplication);
    if (!set || !set->nfont) {
        error = "no font faces";
        goto done;
    }
    for (int i = 0; i < set->nfont; ++i) {
        FcPattern *face = set->fonts[i];
        FcPatternDel(face, FC_FAMILY);
        FcPatternDel(face, FC_FAMILYLANG);
        if (!FcPatternAddString(face, FC_FAMILY, (const FcChar8 *)PRIVATE_FAMILY)) {
            error = "cannot name font family";
            goto done;
        }
    }
    font->map = pango_cairo_font_map_new_for_font_type(CAIRO_FONT_TYPE_FT);
    if (!font->map) {
        error = "FreeType font map unavailable";
        goto done;
    }
    pango_fc_font_map_set_config(PANGO_FC_FONT_MAP(font->map), config);
    g_object_set_data_full(G_OBJECT(font->map), "files", files, (GDestroyNotify)g_ptr_array_unref);
done:
    FcConfigDestroy(config);
    if (error) {
        g_ptr_array_unref(files);
        return luaL_error(L, "cannot load font '%s': %s", path, error);
    }
    return 1;
}

static const char *read_atlas(Font *font, FILE *file) {
    png_image png = {.version = PNG_IMAGE_VERSION};
    const char *error = "invalid PNG";
    uint8_t *pixels = NULL;
    if (!png_image_begin_read_from_stdio(&png, file))
        goto done;
    if (!png.height || png.width > SIZE_MAX / png.height || png.width > G_MAXINT ||
        png.height > G_MAXINT || png.width % font->width || png.height % font->height ||
        (uint64_t)(png.width / font->width) * (png.height / font->height) <
            g_hash_table_size(font->cells)) {
        error = "invalid font grid dimensions";
        goto done;
    }
    font->atlas = cairo_image_surface_create(CAIRO_FORMAT_A8, png.width, png.height);
    if (cairo_surface_status(font->atlas) != CAIRO_STATUS_SUCCESS) {
        error = cairo_status_to_string(cairo_surface_status(font->atlas));
        goto done;
    }
    // A transparent sprite sheet uses its alpha channel. An opaque sheet
    // (including opaque RGBA exports) uses light glyphs on a dark background.
    png.format = PNG_FORMAT_GA;
    size_t count = (size_t)png.width * png.height;
    pixels = g_try_malloc_n(count, 2);
    if (!pixels) {
        error = "cannot allocate font pixels";
        goto done;
    }
    if (!png_image_finish_read(&png, NULL, pixels, 0, NULL))
        goto done;
    size_t channel = 0;
    for (size_t i = 0; i < count; ++i) {
        if (pixels[2 * i + 1] != 255) {
            channel = 1;
            break;
        }
    }
    uint8_t *row = cairo_image_surface_get_data(font->atlas);
    for (size_t y = 0; y < png.height; ++y) {
        for (size_t x = 0; x < png.width; ++x)
            row[x] = pixels[2 * (y * png.width + x) + channel];
        row += cairo_image_surface_get_stride(font->atlas);
    }
    cairo_surface_mark_dirty(font->atlas);
    error = NULL;
done:
    g_free(pixels);
    png_image_free(&png);
    fclose(file);
    return error;
}

static int pixel(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    game_text_local(L, game);
    const char *path = game_text_string(L, 1, SIZE_MAX);
    const char *glyphs = game_text_string(L, 2, G_MAXINT);
    luaL_argcheck(L, *glyphs, 2, "empty font grid");
    int width = game_play_integer(L, 3, 1, G_MAXINT / PANGO_SCALE);
    int height = game_play_integer(L, 4, 1, G_MAXINT / PANGO_SCALE);
    luaL_argcheck(L, lua_gettop(L) == 4, 5, "too many font arguments");
    Font *font = new_font(L);
    font->width = width;
    font->height = height;
    font->cells = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (const char *p = glyphs; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        luaL_argcheck(L, !g_unichar_iscntrl(c), 2, "control character in font grid");
        guint cell = g_hash_table_size(font->cells) + 1;
        if (!g_hash_table_insert(font->cells, GUINT_TO_POINTER(c), GUINT_TO_POINTER(cell)))
            return luaL_argerror(L, 2, "duplicate character in font grid");
    }
    FILE *file = game_open_file(game->root, path);
    if (!file)
        return luaL_error(L, "cannot open font '%s': %s", path, strerror(errno));
    const char *error = read_atlas(font, file);
    if (error) {
        g_clear_pointer(&font->atlas, cairo_surface_destroy);
        return luaL_error(L, "cannot load font '%s': %s", path, error);
    }
    return 1;
}

typedef struct {
    cairo_surface_t *atlas;
    int width, height, scale;
} FontGrid;

static void free_grid(gpointer data) {
    FontGrid *grid = data;
    cairo_surface_destroy(grid->atlas);
    g_free(grid);
}

static void draw_cell(cairo_t *cr, PangoAttrShape *shape, gboolean path, gpointer data) {
    if (path || !shape->data)
        return;
    FontGrid *grid = data;
    int cols = cairo_image_surface_get_width(grid->atlas) / grid->width;
    int cell = GPOINTER_TO_INT(shape->data) - 1;
    double x, y;
    cairo_get_current_point(cr, &x, &y);
    cairo_save(cr);
    cairo_translate(cr, x, y + shape->logical_rect.y / (double)PANGO_SCALE);
    cairo_scale(cr, grid->scale, grid->scale);
    cairo_rectangle(cr, 0, 0, grid->width, grid->height);
    cairo_clip(cr);
    cairo_pattern_t *mask = cairo_pattern_create_for_surface(grid->atlas);
    cairo_matrix_t matrix;
    cairo_matrix_init_translate(&matrix, cell % cols * grid->width, cell / cols * grid->height);
    cairo_pattern_set_matrix(mask, &matrix);
    cairo_pattern_set_filter(mask, CAIRO_FILTER_NEAREST);
    cairo_mask(cr, mask);
    cairo_pattern_destroy(mask);
    cairo_restore(cr);
}

// Each shape replaces one UTF-8 code point. Pango still owns wrapping,
// bidirectional order, cursor positions and selection geometry.
static void shape_grid(PangoLayout *layout, Font *font, const char *text, int scale) {
    FontGrid *grid = g_new(FontGrid, 1);
    *grid = (FontGrid){cairo_surface_reference(font->atlas), font->width, font->height, scale};
    pango_cairo_context_set_shape_renderer(pango_layout_get_context(layout), draw_cell, grid,
                                           free_grid);
    int height = font->height * scale * PANGO_SCALE;
    PangoRectangle box = {0, -height, font->width * scale * PANGO_SCALE, height};
    PangoAttrList *attrs = pango_attr_list_new();
    // Empty rows would otherwise use the fallback font's line metrics.
    pango_attr_list_insert(attrs, pango_attr_line_height_new_absolute(height));
    gpointer missing = g_hash_table_lookup(font->cells, GUINT_TO_POINTER('?'));
    for (const char *p = text; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (c == '\n' || c == '\r')
            continue;
        gpointer cell = g_hash_table_lookup(font->cells, GUINT_TO_POINTER(c));
        if (!cell && !g_unichar_isspace(c))
            cell = missing;
        PangoAttribute *attr = pango_attr_shape_new_with_data(&box, &box, cell, NULL, NULL);
        attr->start_index = p - text;
        attr->end_index = g_utf8_next_char(p) - text;
        pango_attr_list_insert(attrs, attr);
    }
    pango_layout_set_attributes(layout, attrs);
    pango_attr_list_unref(attrs);
}

PangoLayout *game_font_layout(lua_State *L, const char *text, int size) {
    Font *font = NULL;
    const char *family = "sans";
    if (lua_isuserdata(L, 4)) {
        font = luaL_checkudata(L, 4, FONT);
        luaL_argcheck(L, font->map || font->atlas, 4, "released font");
        if (font->map)
            family = PRIVATE_FAMILY;
    } else if (!lua_isnil(L, 4)) {
        family = game_text_string(L, 4, SIZE_MAX);
        luaL_argcheck(L, *family, 4, "expected a font family");
    }
    bool pixel_font = font && font->atlas;
    if (!size)
        size = pixel_font ? font->height : 14;
    int scale = 1;
    if (pixel_font) {
        luaL_argcheck(L, size % font->height == 0, 2, "expected a multiple of cell height");
        scale = size / font->height;
        luaL_argcheck(L, font->width <= G_MAXINT / PANGO_SCALE / scale, 2, "cell too wide");
    }
    PangoFontMap *map = font && font->map ? font->map : pango_cairo_font_map_get_default();
    PangoContext *context = pango_font_map_create_context(map);
    PangoLayout *layout = pango_layout_new(context);
    g_object_unref(context);
    PangoFontDescription *desc = pango_font_description_new();
    pango_font_description_set_family(desc, family);
    pango_font_description_set_absolute_size(desc, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_text(layout, text, (int)lua_objlen(L, 1));
    if (pixel_font)
        shape_grid(layout, font, text, scale);
    return layout;
}

void game_font_register(lua_State *L, Game *game) {
    luaL_newmetatable(L, FONT);
    lua_pushcfunction(L, release);
    lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, load, 1);
    lua_setfield(L, -2, "font");
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, pixel, 1);
    lua_setfield(L, -2, "pixel_font");
}
