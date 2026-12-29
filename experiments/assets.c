#include "encode.h"
#include "net_enet.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zstd.h>

enum { VIEWERS = PLAYERS - 1, IMAGES = 2000, SIDE = 32 };

// Drive the same ordered ENet channels as the game. Drain all acknowledgments
// before measuring the next scene so each count includes only its own traffic.
static bool drain(Net *host, Session *s, Net *peers, TextureId last, bool present) {
    uint32_t start = enet_time_get();
    do {
        if (!net_pump(host, s))
            return false;
        bool done = true;
        for (int i = 0; i < VIEWERS; ++i) {
            Net *peer = &peers[i];
            if (!net_pump(peer, NULL))
                return false;
            bool loaded = texture_get(peer->textures, last) != NULL;
            if (!peer->slot || host->outstanding[peer->slot] || host->delivery[peer->slot].count ||
                loaded != present)
                done = false;
        }
        if (done)
            return true;
    } while (enet_time_get() - start < 30000);
    fprintf(stderr, "Timed out waiting for image %u to %s\n", last, present ? "load" : "retire");
    return false;
}

static uint64_t viewer_bytes(const Net *peers) {
    uint64_t bytes = 0;
    for (int i = 0; i < VIEWERS; ++i)
        bytes += peers[i].bytes;
    return bytes;
}

typedef enum { PUSH, PULL, MASKED } Scene;

static bool scene(Net *host, Session *s, Net *peers, int first, int side, Scene scene) {
    static const uint8_t inks[] = "#BwbrRoahYGpstlmdvVgSMDWPLXCNfJKk";
    uint8_t pixels[SIDE * SIDE] = {0};
    if (side < 1 || side > SIDE || first <= 0 || first > UINT16_MAX - IMAGES + 1 ||
        (first < TEXTURE_DYNAMIC_FIRST + TEXTURE_DYNAMIC_COUNT &&
         first + IMAGES > TEXTURE_DYNAMIC_FIRST))
        return false;
    int count = side * side;
    for (int i = 0; i < IMAGES; ++i) {
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "scene-%d", i);
        for (int j = 0; j < count; ++j) {
            unsigned noise = seed_xy(0, i, j);
            pixels[j] = scene == MASKED && (noise & 1) ? 0 : inks[noise % (sizeof inks - 1)];
        }
        if (!texture_register(host->textures, first + i, name, side, side, pixels, count))
            return false;
    }
    uint64_t sent = host->bytes, replies = viewer_bytes(peers);
    clock_t start = clock();
    for (int id = first; id < first + IMAGES; ++id) {
        if (scene == PULL) {
            for (int i = 0; i < VIEWERS; ++i)
                if (!net_request_texture(&peers[i], id))
                    return false;
        } else if (!net_push_texture(host, 0, id))
            return false;
    }
    if (!drain(host, s, peers, first + IMAGES - 1, true))
        return false;
    double ms = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
    sent = host->bytes - sent;
    replies = viewer_bytes(peers) - replies;
    for (int id = first; id < first + IMAGES; ++id) {
        const Texture *image = texture_get(host->textures, id);
        for (int i = 0; i < VIEWERS; ++i) {
            const Texture *copy = texture_get(peers[i].textures, id);
            if (!copy || copy->width != side || copy->height != side ||
                strcmp(copy->name, image->name) || memcmp(copy->pixels, image->pixels, count))
                return false;
        }
        if (!texture_retire(host->textures, id))
            return false;
    }
    if (!drain(host, s, peers, first + IMAGES - 1, false))
        return false;
    for (int i = 0; i < VIEWERS; ++i)
        for (int id = first; id < first + IMAGES; ++id)
            if (!texture_marked(texture_retired(peers[i].textures), id))
                return false;
    const char *label = scene == MASKED ? "masked push" : scene == PULL ? "pull" : "push";
    printf("%s %2dx%-2d %.3f CPU ms, host %" PRIu64 " bytes, viewers %" PRIu64 " bytes\n", label,
           side, side, ms, sent, replies);
    return true;
}

static bool open_view(Net *net, Game *game, const char *address, uint16_t port) {
    if (!game_load("demos/default", address ? GAME_CLIENT : GAME_HOST, game))
        return false;
    if (net_open(net, address, port, false)) {
        if (net_start(net, game, false, INTERACTIVE))
            return true;
        net_close(net);
    }
    game_close(game);
    return false;
}

// Isolate repeated movement of a detailed private image from world physics
// and ENet scheduling. Both trials encode, decode and validate the same
// visible colors and include the first transfer in their byte counts.
static bool moving_image(bool shared) {
    enum { FRAMES = 120 };
    static const uint8_t inks[] = "#BwbrRoahYGpstlmdvVgSMDWPLXCNfJKk";
    uint8_t pixels[SIDE * SIDE];
    for (unsigned i = 0; i < sizeof pixels; ++i)
        pixels[i] = inks[seed_xy(0, 1, i) % (sizeof inks - 1)];
    StreamSender *sender = calloc(1, sizeof *sender);
    StreamView *client = calloc(1, sizeof *client);
    Snapshot *v = calloc(1, sizeof *v);
    size_t capacity = 1 + ZSTD_compressBound(STREAM_BYTES);
    uint8_t *raw = malloc(STREAM_BYTES), *packet = malloc(capacity);
    bool ok = false;
    if (!sender || !client || !v || !raw || !packet)
        goto done;
    sender->view.station = client->station = true;
    art_reset(&v->overlay.texel);
    Texel *art = art_edit(&v->overlay.texel, 0);
    size_t bytes = 0;
    clock_t start = clock();
    for (int frame = 0; frame < FRAMES; ++frame) {
        v->frame.tick = frame + 1;
        skin_reset(&v->overlay.skins);
        TextureId id = shared ? skin_add(&v->overlay.skins, pixels, sizeof pixels) : 0;
        if (shared && !id)
            goto done;
        memset(art, 0, sizeof(ArtTile));
        int left = abs(frame % (2 * SIDE) - SIDE);
        for (int i = 0; i < SIDE * SIDE; ++i)
            art[i / SIDE * TILE + left + i % SIDE] = shared ? texture_ref(id, i) : pixels[i];
        size_t n = stream_write(sender, v, 0, 0, 0, raw, STREAM_BYTES);
        if (!n)
            goto done;
        size_t size = encode_packet(raw, n, packet, capacity);
        if (!size || encode_read(raw, STREAM_BYTES, packet, size) != n ||
            !stream_read(client, 0, (StreamLimits){0}, raw, n))
            goto done;
        bytes += size;
        for (int i = 0; i < SIDE * SIDE; ++i) {
            Texel ref = stream_texel(&client->tiles[0], i / SIDE * TILE + left + i % SIDE);
            if (skin_resolve(&client->skins, NULL, ref) != pixels[i])
                goto done;
        }
    }
    printf("moving %s %dx%d, %d views: %.3f CPU ms, %zu encoded bytes\n",
           shared ? "skin" : "inline", SIDE, SIDE, FRAMES,
           (clock() - start) * 1000.0 / CLOCKS_PER_SEC, bytes);
    ok = true;
done:
    free(packet);
    free(raw);
    free(v);
    free(client);
    free(sender);
    return ok;
}

int main(void) {
    Session *s = malloc(sizeof *s);
    Net host, peers[VIEWERS];
    Game game = {0}, clients[VIEWERS] = {0};
    int opened = 0, result = EXIT_FAILURE;
    if (!s || !open_view(&host, &game, NULL, 0))
        goto done;
    if (!game_start_world(&game, ROOM_SEED) ||
        !session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, game.textures))
        goto close_host;
    for (; opened < VIEWERS; ++opened)
        if (!open_view(&peers[opened], &clients[opened], "127.0.0.1", host.host->address.port))
            goto close_net;
    printf("%d images per scene, %d loopback viewers\n", IMAGES, VIEWERS);
    if (drain(&host, s, peers, texture_binding(host.textures, TEXTURE_SPRAY), true) &&
        scene(&host, s, peers, 50000, 1, PUSH) && scene(&host, s, peers, 52000, SIDE, PUSH) &&
        scene(&host, s, peers, 54000, SIDE, PULL) && scene(&host, s, peers, 56000, SIDE, MASKED))
        result = EXIT_SUCCESS;
close_net:
    while (opened) {
        net_close(&peers[--opened]);
        game_close(&clients[opened]);
    }
    session_close(s);
close_host:
    net_close(&host);
    game_close(&game);
done:
    free(s);
    if (result == EXIT_SUCCESS && (!moving_image(false) || !moving_image(true)))
        result = EXIT_FAILURE;
    return result;
}
