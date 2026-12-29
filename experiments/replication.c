// A real ENet host and client, sharing only the clock and the scoring code.
#define _POSIX_C_SOURCE 200809L
#include "net_enet.h"
#include "forecast.h"
#include "../tests/scenarios.h"
#include "../tests/stream_check.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <time.h>

typedef struct {
    Net host, peer;
    Game server, client;
    Session session;
    Forecast forecast;
} Trial;

static uint64_t us(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        abort();
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static bool pump(Trial *r, uint64_t until) {
    do {
        if (!net_pump(&r->host, &r->session) || !net_pump(&r->peer, NULL))
            return false;
        if (us() >= until)
            return true;
        nanosleep(&(struct timespec){.tv_nsec = 200000}, NULL);
    } while (true);
}

typedef struct {
    unsigned holds, stalls;
    uint64_t mismatch, sum;
    double player, peak;
    int last_x, last_y;
    uint64_t previous[CELLS / 64];
} Score;

typedef struct {
    unsigned draws, skips, max_age, misses;
    uint64_t encode, preview, forecast;
    Score projected, confirmed;
    uint64_t previous_host[CELLS / 64];
} Results;

static void score_player(Score *s, Player p, Player shown, bool measure) {
    if (measure) {
        s->player += hypot(p.x - shown.x, p.y - shown.y) / SUBCELL;
        double step = hypot(shown.x - s->last_x, shown.y - s->last_y) / SUBCELL;
        if (step > s->peak)
            s->peak = step;
    }
    s->last_x = shown.x;
    s->last_y = shown.y;
}

static bool score_row(Score *s, unsigned i, uint64_t truth, uint64_t shown, bool measure) {
    bool moved = s->previous[i] != shown;
    s->previous[i] = shown;
    if (measure) {
        s->mismatch += work_count(truth ^ shown);
        s->sum += work_count(truth) + work_count(shown);
    }
    return moved;
}

static void score(Results *r, const Forecast *f, const Snapshot *truth, const StreamView *view,
                  Player shown, Player input_only) {
    // Seed the preceding draw so the first scored transition compares
    // against the real scene, including any stationary foreground.
    bool measure = truth->frame.tick >= EVENT;
    Player p = truth->players[1];
    score_player(&r->projected, p, shown, measure);
    score_player(&r->confirmed, p, input_only, measure);
    bool moved = false, confirmed_moved = false, host_moved = false;
    TileRect live = view->state.live;
    for (int y = live.top; y < live.bottom; ++y)
        for (int x = live.left; x < live.right; ++x) {
            int index = stream_index(x, y);
            const StreamTile *tile = forecast_tile(f, view, index);
            int first = (y * COLS + x) * TILE;
            for (int j = 0; j < TILE; ++j) {
                int i = first + j;
                uint64_t a = truth->overlay.foreground[i];
                moved |= score_row(&r->projected, i, a, tile->foreground[j], measure);
                confirmed_moved |=
                    score_row(&r->confirmed, i, a, view->tiles[index].foreground[j], measure);
                host_moved |= a != r->previous_host[i];
                r->previous_host[i] = a;
            }
        }
    if (!measure)
        return;
    unsigned age = truth->frame.tick - view->state.frame.tick;
    if (age > r->max_age)
        r->max_age = age;
    r->projected.holds += !moved;
    r->confirmed.holds += !confirmed_moved;
    r->projected.stalls += host_moved && !moved;
    r->confirmed.stalls += host_moved && !confirmed_moved;
    ++r->draws;
}

static void report(const char *scene, const char *link, const char *mode, const Results *r,
                   const Score *s, uint64_t bytes, uint64_t draw) {
    printf("RESULT %-7s %-5s %-9s %4u %5u %4u %4u %4u %6.2f %6.2f %7.1f %6.1f %6.1f %6.2f\n", scene,
           link, mode, s->holds, s->stalls, r->skips, r->max_age, r->misses,
           s->sum ? 100. * s->mismatch / s->sum : 0, s->player / r->draws,
           bytes * 8. * HZ / 1000 / DURATION, (double)r->encode / DURATION, (double)draw / DURATION,
           s->peak);
}

static bool run(Trial *r, Scenario scene, uint16_t port, uint16_t relay, Results *scores) {
    Session *s = &r->session;
    Net *host = &r->host, *peer = &r->peer;
    if (!game_load("demos/default", GAME_HOST, &r->server) ||
        !game_start_world(&r->server, ROOM_SEED) || !scene_open(s, scene, r->server.textures) ||
        !net_open(host, NULL, port, false) || !net_start(host, &r->server, false, INTERACTIVE) ||
        !game_load("demos/default", GAME_CLIENT, &r->client) ||
        !net_open(peer, "127.0.0.1", relay ? relay : host->host->address.port, false))
        return false;
    r->client.interactive = true;
    if (!net_start(peer, &r->client, false, INTERACTIVE))
        return false;
    uint64_t limit = us() + 5000000;
    while (!peer->slot || host->outstanding[1])
        if (us() > limit || !pump(r, us() + 500))
            return false;
    if (peer->slot != 1 || !peer->view->history)
        return false;
    const Materials *materials = material_catalog(r->client.textures);
    Prediction pending = {0};
    uint64_t start = us(), last = 0, bytes = host->bytes;
    bool lifted = false;
    for (unsigned t = 1; t <= DURATION; ++t) {
        uint64_t due = start + (uint64_t)(t - 1) * 1000000 / HZ;
        if (!pump(r, due))
            return false;
        Input input =
            scene == SELF ? scene_grab(t, peer->view->state.accepted) : (Input){.radius = 1};
        pending.sent = t;
        pending.inputs[t % STREAM_HISTORY] = input;
        if (!net_input(peer, input) || !pump(r, 0) || !scene_step(s, scene, t))
            return false;
        GripPose grip = rigid_grip(&s->world, scene == SELF ? 1 : 0);
        lifted |= grip.id && grip.y < FLOOR_Y - 40;
        uint64_t encode = us();
        net_broadcast(host, s);
        scores->encode += us() - encode;
        if (!pump(r, due + 10000))
            return false;
        const StreamView *picture = stream_display(peer->view, last);
        uint64_t tick = picture->state.frame.tick;
        uint64_t before = us();
        StreamPreview preview = stream_predict(materials, picture, 1, &pending);
        Player input_only = preview.player;
        uint64_t predicted = us();
        forecast_update(&r->forecast, picture, materials, 1, &preview);
        scores->preview += predicted - before;
        scores->forecast += us() - predicted;
        if (t >= EVENT) {
            scores->skips += tick > last + 1;
            scores->misses += us() > due + 1000000 / HZ;
        }
        if (t >= EVENT - 1)
            score(scores, &r->forecast, session_view(s, UINT64_MAX), picture, preview.player,
                  input_only);
        last = tick;
    }
    bytes = host->bytes - bytes;
    if (!net_finish(host, s))
        return false;
    limit = us() + 5000000;
    while (!peer->ending)
        if (us() > limit || !pump(r, us() + 500))
            return false;
    check_view(peer->view, session_view(s, UINT64_MAX), 1);
    if (scores->draws != DURATION - EVENT + 1 || (scene != CEILING && scene != TROLLEY && !lifted))
        return false;
    static const char *const names[] = {"self", "other", "ceiling", "trolley", "storm"};
    const char *link = relay ? "bad" : "local";
    report(names[scene], link, "confirmed", scores, &scores->confirmed, bytes, scores->preview);
    report(names[scene], link, "forecast", scores, &scores->projected, bytes,
           scores->preview + scores->forecast);
    return true;
}

static bool parse(const char *arg, unsigned max, unsigned *value) {
    if (!*arg || strspn(arg, "0123456789") != strlen(arg))
        return false;
    unsigned long parsed = strtoul(arg, NULL, 10);
    if (parsed > max)
        return false;
    *value = parsed;
    return true;
}

int main(int argc, char **argv) {
    unsigned scene, port, relay;
    if (argc != 4 || !parse(argv[1], SCENARIOS - 1, &scene) || !parse(argv[2], UINT16_MAX, &port) ||
        !parse(argv[3], UINT16_MAX, &relay) || (relay && !port)) {
        fprintf(stderr, "Usage: %s SCENE HOST_PORT RELAY_PORT\n", argv[0]);
        return 2;
    }
    Trial *r = calloc(1, sizeof *r);
    Results *scores = calloc(1, sizeof *scores);
    bool ok = r && scores && run(r, scene, port, relay, scores);
    if (!ok)
        fprintf(stderr, "Replication scenario %u failed at tick %" PRIu64 "\n", scene,
                r ? r->session.verified : 0);
    if (r) {
        net_close(&r->peer);
        net_close(&r->host);
        session_close(&r->session);
        game_close(&r->client);
        game_close(&r->server);
    }
    free(scores);
    free(r);
    return !ok;
}
