#define _GNU_SOURCE

#include "launcher.h"
#include "game.h"
#include "log.h"
#include "seed.h"

#include <SDL3/SDL.h>
#include <errno.h>
#include <fcntl.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-fontmap.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <glib/gstdio.h>
#ifndef _WIN32
#include <sys/mman.h>
#endif
#include <unistd.h>

enum {
    ROW = 48,
    TILE_WIDTH = 224,
    STONE_W = TILE_WIDTH / 2,
    STONE_H = ROW / 2,
    MAX_ROWS = 13,
    GLYPH_SIZE = 17,
    GLYPH_SPACE = 28,
    GLYPH_LIMIT = 256,
    CREAM = 0xffefd0,
    TEXT = 0xd6d3d1,
    INK = 0x090912,
    BRASS = 0x9d886f,
    PANEL = 0x100f12,
};

typedef struct {
    const CatalogueGame *game;
    cairo_surface_t *face;
    bool glyph;
} Tile;

typedef struct {
    Tile tiles[MAX_ROWS];
    SDL_Renderer *renderer;
    SDL_Texture *frame;
    cairo_surface_t *sky, *logo, *stone;
    PangoLayout *text;
    FILE *font_file;
    char *font_path;
    const Catalogue *catalogue;
    size_t selected, first;
    int scroll, limit;
    SDL_Rect list, details;
    double scale;
} Launcher;

static void color(cairo_t *cr, unsigned rgb) {
    cairo_set_source_rgb(cr, (rgb >> 16) / 255., (rgb >> 8 & 255) / 255., (rgb & 255) / 255.);
}

static void box(cairo_t *cr, int x, int y, int w, int h, unsigned rgb) {
    color(cr, rgb);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

static void picture(cairo_t *cr, cairo_surface_t *image, int x, int y, int w, int h,
                    double opacity) {
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, (double)w / cairo_image_surface_get_width(image),
                (double)h / cairo_image_surface_get_height(image));
    cairo_set_source_surface(cr, image, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint_with_alpha(cr, opacity);
    cairo_restore(cr);
}

// A zero height wraps the whole paragraph. Fixed rows truncate at a grapheme boundary.
static int label(Launcher *menu, cairo_t *cr, SDL_Rect area, const char *str, int size,
                 unsigned rgb, PangoAlignment align) {
    PangoLayout *layout = menu->text;
    PangoFontDescription *font = pango_font_description_from_string("Jersey 10 Regular");
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_width(layout, area.w * PANGO_SCALE);
    pango_layout_set_alignment(layout, align);
    pango_layout_set_single_paragraph_mode(layout, area.h != 0);
    pango_layout_set_ellipsize(layout, area.h ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_NONE);
    // Directory IDs come from the filesystem and need not be valid UTF-8.
    if (g_utf8_validate(str, -1, NULL))
        pango_layout_set_text(layout, str, -1);
    else {
        char *valid = g_utf8_make_valid(str, -1);
        pango_layout_set_text(layout, valid, -1);
        g_free(valid);
    }
    int height;
    pango_layout_get_pixel_size(layout, NULL, &height);
    cairo_save(cr);
    if (area.h) {
        cairo_rectangle(cr, area.x, area.y, area.w, area.h);
        cairo_clip(cr);
        area.y += (area.h - height) / 2;
    }
    color(cr, INK);
    cairo_move_to(cr, area.x, area.y + 2);
    pango_cairo_show_layout(cr, layout);
    color(cr, rgb);
    cairo_move_to(cr, area.x, area.y);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);
    return height;
}

static void frame(cairo_t *cr, int x, int y, int w, int h) {
    box(cr, x - 2, y - 2, w + 4, h + 4, INK);
    box(cr, x, y, w, h, BRASS);
    box(cr, x + 2, y + 2, w - 4, h - 4, PANEL);
}

static void scrollbar(cairo_t *cr, SDL_Rect r, double position, double total) {
    if (total <= r.h)
        return;
    int height = MAX(12, (int)(r.h * r.h / total));
    int top = (int)(position / (total - r.h) * (r.h - height));
    box(cr, r.x + r.w - 5, r.y, 4, r.h, 0x2e2c38);
    box(cr, r.x + r.w - 5, r.y + top, 4, height, 0xb49e83);
}

static bool inside(SDL_Rect r, double x, double y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static const char *title(const CatalogueGame *game) {
    return game->title ? game->title : game->name;
}

// Decode only small PNG files below the game root. Cairo uses native-endian,
// premultiplied ARGB. Keep decoding independent of the game's Lua state.
static cairo_surface_t *load_glyph(const CatalogueGame *game) {
    GameDirectory root = game_directory_open(game->path);
    if (root < 0)
        return NULL;
    FILE *file = game_open_file(root, game->glyph);
    game_directory_close(root);
    if (!file)
        return NULL;

    png_image png = {.version = PNG_IMAGE_VERSION};
    cairo_surface_t *image = NULL;
    if (png_image_begin_read_from_stdio(&png, file) && png.width <= GLYPH_LIMIT &&
        png.height <= GLYPH_LIMIT) {
        image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, png.width, png.height);
        png.format = (G_BYTE_ORDER == G_LITTLE_ENDIAN ? PNG_FORMAT_BGRA : PNG_FORMAT_ARGB) |
                     PNG_FORMAT_FLAG_ASSOCIATED_ALPHA;
        if (cairo_surface_status(image) ||
            !png_image_finish_read(&png, NULL, cairo_image_surface_get_data(image),
                                   cairo_image_surface_get_stride(image), NULL)) {
            cairo_surface_destroy(image);
            image = NULL;
        } else {
            cairo_surface_mark_dirty(image);
        }
    }
    png_image_free(&png);
    fclose(file);
    return image;
}

static bool carve_glyph(cairo_t *cr, const CatalogueGame *game) {
    if (!game->glyph)
        return false;
    cairo_surface_t *image = load_glyph(game);
    if (!image) {
        log_write(LOG_WARN, "Skipping unreadable or invalid glyph %s/%s", game->path, game->glyph);
        return false;
    }
    int w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
    double scale = (double)GLYPH_SIZE / MAX(w, h);
    cairo_pattern_t *glyph = cairo_pattern_create_for_surface(image);
    cairo_pattern_set_filter(glyph, CAIRO_FILTER_NEAREST);
    cairo_save(cr);
    cairo_translate(cr, (int)((GLYPH_SPACE - w * scale) / 2), (int)((STONE_H - h * scale) / 2));
    cairo_scale(cr, scale, scale);
    cairo_save(cr);
    color(cr, INK);
    cairo_translate(cr, 0, 1 / scale);
    cairo_mask(cr, glyph);
    cairo_restore(cr);
    cairo_set_source(cr, glyph);
    cairo_paint(cr);
    cairo_pattern_destroy(glyph);
    cairo_restore(cr);
    cairo_surface_destroy(image);
    return true;
}

static int draw_number(uint64_t *seed, int range) {
    *seed = seed_word(*seed, 0);
    return (int)(*seed % range);
}

static void weather(cairo_t *cr, uint64_t seed, int w, int h) {
    // Chip the edges, then grow short fractures inward from either lip.
    for (int i = 0; i < 36; ++i) {
        int x = draw_number(&seed, w);
        int y = draw_number(&seed, 4);
        if (draw_number(&seed, 2))
            y = h - 1 - y;
        int length = 1 + draw_number(&seed, 5);
        for (int j = 0; j < length; ++j)
            box(cr, x + j, y - j, 2, 1, 0x161a29);
    }
    for (int i = 0; i < 7; ++i) {
        int x = draw_number(&seed, w);
        int dy = draw_number(&seed, 2) ? 1 : -1;
        int y = dy > 0 ? 0 : h - 1;
        int length = 4 + draw_number(&seed, 8);
        for (int j = 0; j < length; ++j) {
            box(cr, x + 1, y, 1, 1, 0x333647);
            box(cr, x, y, 1, 1, 0x0d1020);
            x += draw_number(&seed, 3) - 1;
            if (draw_number(&seed, 3))
                y += dy;
        }
    }
    // Small clusters of moss collect in the seams.
    int patches = draw_number(&seed, 5);
    for (int i = 0; i < patches; ++i) {
        int x = draw_number(&seed, w);
        int dy = draw_number(&seed, 2) ? 1 : -1;
        for (int j = 0; j < 16; ++j) {
            int depth = 1 + draw_number(&seed, 4);
            int y = dy > 0 ? depth : h - 1 - depth;
            int dx = draw_number(&seed, 9) - 4;
            box(cr, x + dx - dy * depth, y, 2, 1, j < 12 ? 0x1a302e : 0x314437);
        }
    }
}

// Draw a single crop of the slab at native resolution. The caller clips to the face.
static void stone_face(cairo_t *cr, cairo_surface_t *stone, int dx, int dy, int w, int h,
                       double opacity) {
    cairo_set_source_surface(cr, stone, -dx, -dy);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint_with_alpha(cr, opacity);
    box(cr, 0, 0, w, 1, 0x36384a);
    box(cr, 0, 0, 1, h, 0x2d3040);
    box(cr, 0, h - 1, w, 1, 0x101321);
    box(cr, w - 1, 0, 1, h, 0x101321);
}

// A full page of consecutive indices fits without collisions. Seed the surface by
// game ID so a tile looks the same after eviction, resizing or catalogue changes.
static Tile *game_tile(Launcher *menu, size_t index) {
    const CatalogueGame *game = &menu->catalogue->games[index];
    Tile *tile = &menu->tiles[index % MAX_ROWS];
    if (tile->game != game) {
        if (!tile->face)
            tile->face = cairo_image_surface_create(CAIRO_FORMAT_RGB24, STONE_W, STONE_H);
        cairo_t *cr = cairo_create(tile->face);
        uint64_t seed = g_str_hash(game->name);
        int dx =
            draw_number(&seed, MAX(1, cairo_image_surface_get_width(menu->stone) - STONE_W + 1));
        int dy =
            draw_number(&seed, MAX(1, cairo_image_surface_get_height(menu->stone) - STONE_H + 1));
        stone_face(cr, menu->stone, dx, dy, STONE_W, STONE_H, 1);
        weather(cr, seed, STONE_W, STONE_H);
        tile->glyph = carve_glyph(cr, game);
        if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
            cairo_destroy(cr);
            cairo_surface_destroy(tile->face);
            *tile = (Tile){0};
            return NULL;
        }
        tile->game = game;
        cairo_destroy(cr);
    }
    return tile;
}

static void highlight(cairo_t *cr, SDL_Rect row) {
    const double glow[] = {1, 0.45, 0.25, 0.15, 0.08, 0.04};
    cairo_save(cr);
    cairo_set_line_width(cr, 2);
    for (size_t i = 0; i < G_N_ELEMENTS(glow); ++i) {
        int d = 1 + 2 * (int)i;
        cairo_set_source_rgba(cr, 0.89, 0.78, 0.52, glow[i]);
        cairo_rectangle(cr, row.x + d, row.y + d, row.w - d * 2, row.h - d * 2);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

static void games(Launcher *menu, cairo_t *cr) {
    SDL_Rect r = menu->list;
    size_t rows = r.h / ROW, count = menu->catalogue->count;
    if (menu->selected < menu->first)
        menu->first = menu->selected;
    if (menu->selected - menu->first >= rows)
        menu->first = menu->selected - rows + 1;
    if (menu->first + rows > count)
        menu->first = count > rows ? count - rows : 0;

    SDL_Rect heading = {r.x - 4, r.y - 40, r.w, 34};
    label(menu, cr, heading, "Select game", 24, 0xb1a8ba, PANGO_ALIGN_LEFT);
    for (size_t i = 0; i < rows && menu->first + i < count; ++i) {
        size_t index = menu->first + i;
        SDL_Rect row = {r.x, r.y + (int)i * ROW, TILE_WIDTH, ROW};
        bool active = index == menu->selected;

        Tile *tile = game_tile(menu, index);
        picture(cr, tile ? tile->face : menu->stone, row.x, row.y, row.w, row.h, 1);
        if (active)
            highlight(cr, row);

        int inset = tile && tile->glyph ? GLYPH_SPACE * 2 : 16;
        SDL_Rect name = {row.x + inset, row.y, row.w - inset - 10, ROW};
        label(menu, cr, name, title(&menu->catalogue->games[index]), 26, active ? CREAM : 0xa3aada,
              PANGO_ALIGN_LEFT);
    }
    scrollbar(cr, r, menu->first * (double)ROW, count * (double)ROW);
}

static void stone_panel(const Launcher *menu, cairo_t *cr, int x, int y, int w, int h) {
    frame(cr, x, y, w, h);
    cairo_save(cr);
    cairo_translate(cr, x + 6, y + 6);
    cairo_scale(cr, 2, 2);
    w = (w - 12) / 2;
    h = (h - 12) / 2;
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);

    stone_face(cr, menu->stone, 0, 0, w, h, 0.73);
    weather(cr, 1, w, h);
    // Exchange the axes to apply the same weathering to the vertical edges.
    cairo_matrix_t swap = {0, 1, 1, 0, 0, 0};
    cairo_transform(cr, &swap);
    weather(cr, 2, h, w);
    cairo_restore(cr);
}

static void details(Launcher *menu, cairo_t *cr) {
    const CatalogueGame *game = &menu->catalogue->games[menu->selected];
    SDL_Rect r = menu->details;
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_clip(cr);
    SDL_Rect line = {r.x, r.y - menu->scroll, r.w - 16, 0};
    int height = label(menu, cr, line, title(game), 30, CREAM, PANGO_ALIGN_LEFT);
    height += 16;
    line.y += height;
    const char *description = game->description ? game->description : "No description available.";
    height += label(menu, cr, line, description, 24, TEXT, PANGO_ALIGN_LEFT);
    cairo_restore(cr);
    menu->limit = MAX(0, height - r.h);
    scrollbar(cr, r, menu->scroll, height);
}

static void draw(Launcher *menu, cairo_t *cr, int w, int h) {
    // Center-crop the artwork to preserve its pixel aspect ratio.
    int sky_w = MAX(w, h * 16 / 9), sky_h = MAX(h, w * 9 / 16);
    color(cr, 0x1c1929);
    cairo_paint(cr);
    picture(cr, menu->sky, (w - sky_w) / 2, (h - sky_h) / 2, sky_w, sky_h, 0.24);

    int rows = MIN(MAX_ROWS, (h - 252) / ROW);
    int height = rows * ROW + 12;
    int width = 604, x = (w - width) / 2, y = (h - height + 80) / 2;
    picture(cr, menu->logo, w / 2 - 140, (y - 108) / 2, 280, 93, 0.8);
    if (!menu->catalogue->count) {
        frame(cr, x, y, width, height);
        label(menu, cr, (SDL_Rect){x, y + height / 2 - 70, width, 54}, "No games found", 30, CREAM,
              PANGO_ALIGN_CENTER);
        label(menu, cr, (SDL_Rect){x + 30, y + height / 2, width - 60, 0},
              "Set PIXELFALL_PATH to a folder of games and restart Pixelfall.", 24, TEXT,
              PANGO_ALIGN_CENTER);
        return;
    }

    int list_width = TILE_WIDTH + (menu->catalogue->count > (size_t)rows ? 8 : 0);
    frame(cr, x, y, list_width + 12, height);
    menu->list = (SDL_Rect){x + 6, y + 6, list_width, rows * ROW};
    games(menu, cr);

    int split = list_width + 16;
    stone_panel(menu, cr, x + split, y, width - split, height);
    menu->details = (SDL_Rect){x + split + 22, y + 16, width - split - 30, height - 32};
    details(menu, cr);
}

static bool present(Launcher *menu) {
    int width, height;
    if (!SDL_GetRenderOutputSize(menu->renderer, &width, &height))
        return false;
    if (!width || !height)
        return true;
    if (!menu->frame || menu->frame->w != width || menu->frame->h != height) {
        SDL_DestroyTexture(menu->frame);
        menu->frame = SDL_CreateTexture(menu->renderer, SDL_PIXELFORMAT_XRGB8888,
                                        SDL_TEXTUREACCESS_STREAMING, width, height);
        if (!menu->frame)
            return false;
    }
    double scale = MIN(width / 640., height / 540.);
    int w = (int)(width / scale + 0.5), h = (int)(height / scale + 0.5);
    menu->scale = scale / SDL_GetWindowPixelDensity(SDL_GetRenderWindow(menu->renderer));

    // Cairo borrows SDL's staging pixels only while the texture is locked.
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(menu->frame, NULL, &pixels, &pitch))
        return false;
    cairo_surface_t *image =
        cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_RGB24, width, height, pitch);
    cairo_t *cr = cairo_create(image);
    cairo_scale(cr, scale, scale);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
    draw(menu, cr, w, h);
    cairo_status_t status = cairo_status(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(image);
    SDL_UnlockTexture(menu->frame);
    if (status != CAIRO_STATUS_SUCCESS)
        return SDL_SetError("Drawing launcher: %s", cairo_status_to_string(status));
    return SDL_RenderTexture(menu->renderer, menu->frame, NULL, NULL) &&
           SDL_RenderPresent(menu->renderer);
}

static void select_game(Launcher *menu, size_t index) {
    if (menu->selected != index) {
        menu->selected = index;
        menu->limit = 0;
        menu->scroll = 0;
    }
}

static void move(Launcher *menu, int delta) {
    size_t last = menu->catalogue->count - 1;
    if (delta < 0)
        select_game(menu, menu->selected - MIN(menu->selected, (size_t)-delta));
    else
        select_game(menu, menu->selected + MIN(last - menu->selected, (size_t)delta));
}

// The scrollbar and space below the last tile have no game.
static size_t game_at(const Launcher *menu, double x, double y) {
    x /= menu->scale;
    y /= menu->scale;
    SDL_Rect tiles = menu->list;
    tiles.w = TILE_WIDTH;
    if (!inside(tiles, x, y))
        return menu->catalogue->count;
    size_t row = (size_t)(y - tiles.y) / ROW;
    return MIN(menu->first + row, menu->catalogue->count);
}

static bool browse(Launcher *menu, const CatalogueGame **selected) {
    size_t count = menu->catalogue->count;
    for (;;) {
        if (!present(menu))
            return false;
        SDL_Event e;
        if (!SDL_WaitEvent(&e))
            return false;
        do {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
                (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_ESCAPE))
                return true;
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                menu->scroll = 0;
                break;
            }
            if (!count)
                continue;
            if (e.type == SDL_EVENT_KEY_DOWN) {
                switch (e.key.key) {
                case SDLK_UP:
                case SDLK_LEFT:
                case SDLK_W:
                case SDLK_A:
                case SDLK_K:
                case SDLK_H:
                    move(menu, -1);
                    break;
                case SDLK_DOWN:
                case SDLK_RIGHT:
                case SDLK_S:
                case SDLK_D:
                case SDLK_J:
                case SDLK_L:
                    move(menu, 1);
                    break;
                case SDLK_HOME:
                    select_game(menu, 0);
                    break;
                case SDLK_END:
                    select_game(menu, count - 1);
                    break;
                case SDLK_PAGEUP:
                    menu->scroll = MAX(0, menu->scroll - menu->details.h + ROW);
                    break;
                case SDLK_PAGEDOWN:
                    menu->scroll = MIN(menu->limit, menu->scroll + menu->details.h - ROW);
                    break;
                case SDLK_RETURN:
                case SDLK_KP_ENTER:
                    if (e.key.repeat)
                        break;
                    *selected = &menu->catalogue->games[menu->selected];
                    return true;
                }
            } else if (e.type == SDL_EVENT_MOUSE_MOTION) {
                size_t index = game_at(menu, e.motion.x, e.motion.y);
                if (index < count)
                    select_game(menu, index);
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
                       e.button.button == SDL_BUTTON_LEFT) {
                size_t index = game_at(menu, e.button.x, e.button.y);
                if (index < count) {
                    *selected = &menu->catalogue->games[index];
                    return true;
                }
            } else if (e.type == SDL_EVENT_MOUSE_WHEEL) {
                int delta = e.wheel.y > 0 ? -1 : e.wheel.y < 0 ? 1 : 0;
                if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
                    delta = -delta;
                if (inside(menu->details, e.wheel.mouse_x / menu->scale,
                           e.wheel.mouse_y / menu->scale))
                    menu->scroll = CLAMP(menu->scroll + delta * ROW, 0, menu->limit);
                else
                    move(menu, delta);
            }
        } while (SDL_PollEvent(&e));
    }
}

typedef struct {
    const unsigned char *next;
    size_t remaining;
} ImageBytes;

static cairo_status_t read_png(void *context, unsigned char *dst, unsigned count) {
    ImageBytes *bytes = context;
    if (count > bytes->remaining)
        return CAIRO_STATUS_READ_ERROR;
    memcpy(dst, bytes->next, count);
    bytes->next += count;
    bytes->remaining -= count;
    return CAIRO_STATUS_SUCCESS;
}

static cairo_surface_t *load_png(const char *name, const unsigned char *data, size_t size) {
    ImageBytes bytes = {data, size};
    cairo_surface_t *image = cairo_image_surface_create_from_png_stream(read_png, &bytes);
    cairo_status_t status = cairo_surface_status(image);
    if (status == CAIRO_STATUS_SUCCESS)
        return image;
    SDL_SetError("Loading launcher image %s: %s", name, cairo_status_to_string(status));
    cairo_surface_destroy(image);
    return NULL;
}

static bool load_font(Launcher *menu) {
    static const unsigned char font[] = {
#include "../build/embedded/launcher/Jersey10-Regular.ttf.inc"
    };
    // Pango and FreeType reopen the filename on demand. Keep the font
    // available until the layout and its font map are released.
#ifdef _WIN32
    int fd = g_file_open_tmp("pixelfall-XXXXXX.ttf", &menu->font_path, NULL);
#else
    int fd = memfd_create("Jersey10-Regular.ttf", MFD_CLOEXEC);
#endif
    if (fd < 0)
        return SDL_SetError("Opening launcher font: %s", g_strerror(errno));
    menu->font_file = fdopen(fd, "wb");
    if (!menu->font_file) {
        SDL_SetError("Opening launcher font stream: %s", g_strerror(errno));
        close(fd);
        return false;
    }
    if (fwrite(font, 1, sizeof font, menu->font_file) != sizeof font ||
        fflush(menu->font_file) == EOF)
        return SDL_SetError("Writing launcher font: %s", g_strerror(errno));

#ifdef _WIN32
    fclose(menu->font_file);
    menu->font_file = NULL;
    char *path = g_strdup(menu->font_path);
#else
    char *path = game_file_name(menu->font_file);
#endif
    if (!path)
        return SDL_SetError("Cannot locate launcher font");
    PangoFontMap *map = pango_cairo_font_map_new_for_font_type(CAIRO_FONT_TYPE_FT);
    if (!map) {
        g_free(path);
        return SDL_SetError("FreeType font map unavailable");
    }
    // Register the embedded face on this map, including on Pango before 1.56.
    FcConfig *config = FcInitLoadConfigAndFonts();
    bool ok = config && FcConfigAppFontAddFile(config, (const FcChar8 *)path);
    g_free(path);
    if (!ok) {
        SDL_SetError("Cannot load launcher font Jersey10-Regular.ttf");
    } else {
        pango_fc_font_map_set_config(PANGO_FC_FONT_MAP(map), config);
        PangoContext *context = pango_font_map_create_context(map);
        menu->text = pango_layout_new(context);
        pango_layout_set_wrap(menu->text, PANGO_WRAP_WORD_CHAR);
        g_object_unref(context);
    }
    if (config)
        FcConfigDestroy(config);
    g_object_unref(map);
    return ok;
}

static bool load_art(Launcher *menu) {
    static const unsigned char sky[] = {
#include "../build/embedded/launcher/dusk.png.inc"
    };
    static const unsigned char logo[] = {
#include "../build/embedded/launcher/pixelfall.png.inc"
    };
    static const unsigned char stone[] = {
#include "../build/embedded/launcher/stone.png.inc"
    };
    return (menu->sky = load_png("dusk.png", sky, sizeof sky)) &&
           (menu->logo = load_png("pixelfall.png", logo, sizeof logo)) &&
           (menu->stone = load_png("stone.png", stone, sizeof stone)) && load_font(menu);
}

bool launcher_select(SDL_Renderer *renderer, const Catalogue *catalogue,
                     const CatalogueGame **selected) {
    Launcher menu = {.renderer = renderer,
                     .catalogue = catalogue,
                     .selected = *selected ? (size_t)(*selected - catalogue->games) : 0};
    *selected = NULL;
    SDL_Window *window = SDL_GetRenderWindow(renderer);
    bool ok = SDL_SetWindowMinimumSize(window, 480, 320) &&
              SDL_SetRenderLogicalPresentation(renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED) &&
              SDL_SetRenderClipRect(renderer, NULL) && SDL_SetWindowTitle(window, "Pixelfall") &&
              load_art(&menu) && browse(&menu, selected);
    if (!ok)
        log_write(LOG_ERROR, "Launcher: %s", SDL_GetError());
    SDL_DestroyTexture(menu.frame);
    g_clear_object(&menu.text);
    if (menu.font_file)
        fclose(menu.font_file);
    if (menu.font_path) {
        g_unlink(menu.font_path);
        g_free(menu.font_path);
    }
    for (int i = 0; i < MAX_ROWS; ++i)
        if (menu.tiles[i].face)
            cairo_surface_destroy(menu.tiles[i].face);
    if (menu.stone)
        cairo_surface_destroy(menu.stone);
    if (menu.logo)
        cairo_surface_destroy(menu.logo);
    if (menu.sky)
        cairo_surface_destroy(menu.sky);
    return ok;
}
