#include "view_text.h"

#include <assert.h>
#include <pango/pangocairo.h>

// A shape callback observes actual rasterization without GPU timing or counters
// in the production renderer.
static void painted(cairo_t *cr, PangoAttrShape *shape, gboolean path, gpointer data) {
    (void)shape;
    assert(!path);
    ++*(int *)data;
    cairo_paint(cr);
}

int main(void) {
    SDL_Surface *surface = SDL_CreateSurface(320, 240, SDL_PIXELFORMAT_ARGB8888);
    assert(surface);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    assert(renderer && SDL_SetRenderLogicalPresentation(renderer, 320, 240,
                                                        SDL_LOGICAL_PRESENTATION_LETTERBOX));
    int paints = 0;
    PangoContext *context = pango_font_map_create_context(pango_cairo_font_map_get_default());
    pango_cairo_context_set_shape_renderer(context, painted, &paints, NULL);
    PangoRectangle cell = {0, -8 * PANGO_SCALE, 8 * PANGO_SCALE, 8 * PANGO_SCALE};
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_shape_new(&cell, &cell));
    enum { LABELS = 64 };
    PangoLayout *labels[LABELS];
    for (int i = 0; i < LABELS; ++i) {
        labels[i] = pango_layout_new(context);
        pango_layout_set_text(labels[i], "a", 1);
        pango_layout_set_attributes(labels[i], attrs);
    }
    pango_attr_list_unref(attrs);
    g_object_unref(context);

    ViewText cache = {0};
    for (int frame = 0; frame < 3; ++frame) {
        for (int i = 0; i < LABELS; ++i)
            assert(view_text_draw(&cache, renderer, labels[i], i % 8 * 16 + frame, i / 8 * 16,
                                  0xffffff - frame));
        assert(SDL_RenderPresent(renderer));
        view_text_end_frame(&cache);
        assert(paints == LABELS);
    }
    // A frame without these labels releases them. A later draw paints again.
    view_text_end_frame(&cache);
    assert(view_text_draw(&cache, renderer, labels[0], 0, 0, 0xffffff));
    assert(paints == LABELS + 1);

    // A shifted clip reveals a different part of the glyph. Moving the clip
    // and the label together reuses that part, even with another tint.
    SDL_Rect clip = {4, 0, 4, 8};
    assert(SDL_SetRenderClipRect(renderer, &clip));
    assert(view_text_draw(&cache, renderer, labels[0], 0, 0, 0xff0000));
    assert(paints == LABELS + 2);
    clip.x += 8;
    assert(SDL_SetRenderClipRect(renderer, &clip));
    assert(view_text_draw(&cache, renderer, labels[0], 8, 0, 0x00ff00));
    assert(view_text_draw(&cache, renderer, labels[0], 32, 0, 0xffffff));
    assert(paints == LABELS + 2);
    assert(SDL_RenderPresent(renderer));
    const uint32_t *pixels = surface->pixels;
    assert(pixels[3] == 0xffffffff && pixels[4] == 0xffff0000 && pixels[12] == 0xff00ff00);
    for (int i = 0; i < LABELS; ++i)
        g_object_unref(labels[i]);
    view_text_close(&cache);
    view_text_close(&cache);
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
}
