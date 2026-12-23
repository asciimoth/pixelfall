#include "view_text.h"

#include <pango/pangocairo.h>

typedef struct {
    PangoLayout *layout;
    SDL_Rect ink;
    SDL_Texture *texture;
    bool used;
} ViewLabel;

static guint label_hash(gconstpointer key) {
    const ViewLabel *label = key;
    SDL_Rect r = label->ink;
    guint hash = g_direct_hash(label->layout);
    return (((hash * 31 + r.x) * 31 + r.y) * 31 + r.w) * 31 + r.h;
}

static gboolean label_equal(gconstpointer a, gconstpointer b) {
    const ViewLabel *left = a, *right = b;
    return left->layout == right->layout && SDL_RectsEqual(&left->ink, &right->ink);
}

static void clear(gpointer key) {
    ViewLabel *label = key;
    SDL_DestroyTexture(label->texture);
    g_object_unref(label->layout);
    g_free(label);
}

void view_text_close(ViewText *cache) {
    g_clear_pointer(&cache->labels, g_hash_table_unref);
}

// Keep the visible working set, even when it exceeds a fixed-size cache.
// Prune after presentation so dropping a texture cannot flush pending draws.
void view_text_end_frame(ViewText *cache) {
    if (!cache->labels)
        return;
    GHashTableIter iter;
    gpointer key;
    g_hash_table_iter_init(&iter, cache->labels);
    while (g_hash_table_iter_next(&iter, &key, NULL)) {
        ViewLabel *label = key;
        if (label->used)
            label->used = false;
        else
            g_hash_table_iter_remove(&iter);
    }
}

static SDL_Texture *rasterize(SDL_Renderer *renderer, PangoLayout *layout, SDL_Rect ink) {
    // The visible region fits the logical viewport. Match the default 2x window scale.
    const int scale = 2;
    int width = ink.w * scale, height = ink.h * scale;
    cairo_surface_t *mask = cairo_image_surface_create(CAIRO_FORMAT_A8, width, height);
    cairo_t *cr = cairo_create(mask);
    cairo_scale(cr, scale, scale);
    cairo_move_to(cr, -ink.x, -ink.y);
    pango_cairo_show_layout(cr, layout);
    cairo_status_t status = cairo_status(cr);
    cairo_destroy(cr);
    cairo_surface_flush(mask);
    if (status != CAIRO_STATUS_SUCCESS) {
        SDL_SetError("render text: %s", cairo_status_to_string(status));
        cairo_surface_destroy(mask);
        return NULL;
    }

    SDL_Texture *texture = NULL;
    SDL_Surface *surface = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_ARGB8888);
    if (surface) {
        const uint8_t *alpha = cairo_image_surface_get_data(mask);
        for (int y = 0; y < height; ++y) {
            uint32_t *row = (uint32_t *)((uint8_t *)surface->pixels + y * surface->pitch);
            for (int x = 0; x < width; ++x)
                row[x] = ((uint32_t)alpha[x] << 24) | 0xffffff;
            alpha += cairo_image_surface_get_stride(mask);
        }
        texture = SDL_CreateTextureFromSurface(renderer, surface);
        SDL_DestroySurface(surface);
    }
    cairo_surface_destroy(mask);
    return texture;
}

bool view_text_draw(ViewText *cache, SDL_Renderer *renderer, PangoLayout *layout, int x, int y,
                    uint32_t color) {
    PangoRectangle bounds;
    pango_layout_get_pixel_extents(layout, &bounds, NULL);
    SDL_Rect ink = {bounds.x, bounds.y, bounds.width, bounds.height};
    if (SDL_RectEmpty(&ink))
        return true;
    // A scrolling field can be much wider than a texture. Cache the visible span
    // in layout coordinates so moving the field and its clip together reuses it.
    SDL_Rect visible = {0};
    if (!SDL_GetRenderLogicalPresentation(renderer, &visible.w, &visible.h, NULL))
        return false;
    if (SDL_RenderClipEnabled(renderer)) {
        SDL_Rect clip;
        if (!SDL_GetRenderClipRect(renderer, &clip))
            return false;
        if (!SDL_GetRectIntersection(&visible, &clip, &visible))
            return true;
    }
    visible.x -= x;
    visible.y -= y;
    if (!SDL_GetRectIntersection(&ink, &visible, &ink))
        return true;
    if (!cache->labels)
        cache->labels = g_hash_table_new_full(label_hash, label_equal, clear, NULL);
    ViewLabel key = {.layout = layout, .ink = ink};
    ViewLabel *label = g_hash_table_lookup(cache->labels, &key);
    if (!label) {
        SDL_Texture *texture = rasterize(renderer, layout, ink);
        if (!texture)
            return false;
        label = g_new(ViewLabel, 1);
        *label = (ViewLabel){.layout = g_object_ref(layout), .ink = ink, .texture = texture};
        g_hash_table_add(cache->labels, label);
    }
    label->used = true;
    SDL_FRect rect = {x + ink.x, y + ink.y, ink.w, ink.h};
    return SDL_SetTextureColorMod(label->texture, color >> 16, (color >> 8) & 255, color & 255) &&
           SDL_RenderTexture(renderer, label->texture, NULL, &rect);
}
