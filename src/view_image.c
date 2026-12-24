#include "view_image.h"
#include "game_play.h"
#include "game_helpers.h"

#include <glib.h>
#include <lauxlib.h>

typedef struct {
    lua_State *state;
    int ref;
    const Texture *image;
    SDL_Texture *texture;
    uint64_t revision;
    bool used;
} Upload;

static void release(gpointer value) {
    Upload *entry = value;
    SDL_DestroyTexture(entry->texture);
    if (entry->image)
        texture_release(entry->image);
    else
        luaL_unref(entry->state, LUA_REGISTRYINDEX, entry->ref);
    g_free(entry);
}

void view_image_close(ViewImages *cache) {
    g_clear_pointer(&cache->images, g_hash_table_unref);
}

void view_image_end_frame(ViewImages *cache) {
    if (!cache->images)
        return;
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, cache->images);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        Upload *entry = value;
        if (entry->used)
            entry->used = false;
        else
            g_hash_table_iter_remove(&iter);
    }
}

static bool upload_indexed(SDL_Texture *texture, const Texture *image) {
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(texture, NULL, &pixels, &pitch))
        return false;
    for (int y = 0; y < image->height; ++y) {
        uint32_t *row = (uint32_t *)((uint8_t *)pixels + (size_t)y * pitch);
        for (int x = 0; x < image->width; ++x) {
            uint8_t ink = image->pixels[(size_t)y * image->width + x];
            row[x] = ink ? 0xff000000 | texture_color(ink) : 0;
        }
    }
    SDL_UnlockTexture(texture);
    return true;
}

bool view_image_draw(ViewImages *cache, SDL_Renderer *renderer, SDL_Rect visible, Game *game,
                     lua_State *L) {
    const GameCanvas *canvas = game_canvas_test(L, 3);
    const Texture *image = canvas ? NULL : game_texture_handle(L, 3);
    if (lua_type(L, 3) == LUA_TNUMBER)
        image = texture_get(game->textures, game_play_integer(L, 3, 1, UINT16_MAX));
    else if (lua_type(L, 3) == LUA_TSTRING) {
        const char *name = game_helpers_string(L, 3);
        luaL_argcheck(L, name && *name, 3, "invalid texture name");
        image = texture_get(game->textures, texture_find(game->textures, name));
    }
    luaL_argcheck(L, canvas || image, 3, "expected a canvas, live image or resident texture");
    int w = canvas ? canvas->width : image->width, h = canvas ? canvas->height : image->height;
    SDL_Rect bounds = {game_play_integer(L, 1, INT32_MIN, INT32_MAX),
                       game_play_integer(L, 2, INT32_MIN, INT32_MAX),
                       lua_isnoneornil(L, 4) ? w : game_play_integer(L, 4, 1, INT32_MAX),
                       lua_isnoneornil(L, 5) ? h : game_play_integer(L, 5, 1, INT32_MAX)};
    int opacity = lua_isnoneornil(L, 6) ? 255 : game_play_integer(L, 6, 0, 255);
    // Even a fully clipped draw must validate its arguments. Its right or
    // bottom edge can be outside the range of signed 32-bit coordinates.
    if (!opacity || !visible.w || !visible.h || (int64_t)bounds.x + bounds.w <= visible.x ||
        bounds.x >= visible.x + visible.w || (int64_t)bounds.y + bounds.h <= visible.y ||
        bounds.y >= visible.y + visible.h)
        return true;
    if (!cache->images)
        cache->images = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, release);
    gpointer key = canvas ? (void *)canvas : (void *)image;
    Upload *entry = g_hash_table_lookup(cache->images, key);
    if (!entry) {
        // Keep the key alive, even if Lua drops the last handle and reuses its address.
        int ref = LUA_NOREF;
        if (canvas) {
            lua_pushvalue(L, 3);
            ref = luaL_ref(L, LUA_REGISTRYINDEX);
        } else
            texture_retain(image);
        entry = g_new0(Upload, 1);
        entry->ref = ref;
        entry->state = game->lua;
        entry->image = image;
        entry->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                           SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!entry->texture || !SDL_SetTextureScaleMode(entry->texture, SDL_SCALEMODE_NEAREST) ||
            !SDL_SetTextureBlendMode(entry->texture, SDL_BLENDMODE_BLEND) ||
            (image && !upload_indexed(entry->texture, image))) {
            release(entry);
            return false;
        }
        g_hash_table_insert(cache->images, key, entry);
    }
    if (canvas && entry->revision != canvas->revision) {
        if (!SDL_UpdateTexture(entry->texture, NULL, canvas->pixels, w * (int)sizeof(uint32_t)))
            return false;
        entry->revision = canvas->revision;
    }
    entry->used = true;
    SDL_FRect dst = {bounds.x, bounds.y, bounds.w, bounds.h};
    return SDL_SetTextureAlphaMod(entry->texture, opacity) &&
           SDL_RenderTexture(renderer, entry->texture, NULL, &dst);
}
