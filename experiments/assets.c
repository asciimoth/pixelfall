#include "net_enet.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
    if (side < 1 || side > SIDE || first <= TEXTURE_WORLD_LAST || first > UINT16_MAX - IMAGES + 1)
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
    if (!game_load("demo", address ? GAME_CLIENT : GAME_HOST, game))
        return false;
    if (net_open(net, address, port, false)) {
        if (net_start(net, game, false, INTERACTIVE))
            return true;
        net_close(net);
    }
    game_close(game);
    return false;
}

int main(void) {
    Session *s = malloc(sizeof *s);
    Net host, peers[VIEWERS];
    Game game = {0}, clients[VIEWERS] = {0};
    int opened = 0, result = EXIT_FAILURE;
    if (!s || !session_init(s, ROOM_SEED))
        goto done;
    if (!open_view(&host, &game, NULL, 0))
        goto close_session;
    if (!game_start_world(&game, s->world.seeds.game))
        goto close_net;
    s->world.textures = game.textures;
    for (; opened < VIEWERS; ++opened)
        if (!open_view(&peers[opened], &clients[opened], "127.0.0.1", host.host->address.port))
            goto close_net;
    printf("%d images per scene, %d loopback viewers\n", IMAGES, VIEWERS);
    if (drain(&host, s, peers, TEXTURE_SPRAY, true) && scene(&host, s, peers, 50000, 1, PUSH) &&
        scene(&host, s, peers, 52000, SIDE, PUSH) && scene(&host, s, peers, 54000, SIDE, PULL) &&
        scene(&host, s, peers, 56000, SIDE, MASKED))
        result = EXIT_SUCCESS;
close_net:
    while (opened) {
        net_close(&peers[--opened]);
        game_close(&clients[opened]);
    }
    net_close(&host);
close_session:
    session_close(s);
    game_close(&game);
done:
    free(s);
    return result;
}
