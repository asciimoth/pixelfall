#define _POSIX_C_SOURCE 200809L
#include "frontier.h"
#include "game_play.h"
#include "encode.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zstd.h>

enum { MAX_TICKS = 600, BUSY_CHANGED_CELLS = 64 };

typedef struct {
    const char *path;
    int ticks, peers;
    bool sample_cuts;
    int min_grids, min_blasts, min_grips, min_shots, min_falling, min_busy_ticks, min_regroups;
    unsigned min_ejected;
} Scene;

static const Scene scenes[] = {
    {.path = "experiments/falling_props", .ticks = 480, .sample_cuts = true, .min_falling = 1},
    {.path = "experiments/floodworks", .ticks = 540},
    {.path = "experiments/sawmill_fire", .ticks = 540},
    {.path = "experiments/survey_expedition", .ticks = MAX_TICKS, .peers = 2, .min_grids = 2},
    {.path = "experiments/quarry_blasts",
     .ticks = 540,
     .min_blasts = 12,
     .min_falling = 1,
     .min_ejected = 1},
    {.path = "experiments/freight_yard", .ticks = 510, .peers = 4, .min_grips = 5},
    {.path = "experiments/castle_siege", .ticks = 540, .peers = 4, .min_shots = 220},
    {.path = "experiments/foundry", .ticks = 540},
    {.path = "experiments/salvage_docks", .ticks = 540, .peers = 2, .min_ejected = 1000},
    {.path = "experiments/timber_slide", .ticks = 540, .sample_cuts = true, .min_ejected = 30},
    {.path = "experiments/storm_response",
     .ticks = 540,
     .peers = 4,
     .min_grids = 5,
     .min_busy_ticks = 120,
     .min_regroups = 2},
};

typedef struct {
    RigidProfile profile;
    uint64_t changed, tested, support, ejected, landed, spills, converted;
    int peak_active, peak_props, peak_falling, props;
    int blasts, peak_blasts, fractures, shots, drag_steps, peak_grips, slippery_steps, coated_steps;
} Workload;

typedef struct {
    StreamSender *senders;
    uint8_t *raw[PLAYERS - 1], *packet[PLAYERS - 1];
    size_t capacity, bytes, peak_packet;
} Streams;

static double now_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) ? -1 : 1000.0 * t.tv_sec + t.tv_nsec / 1e6;
}

static int compare(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void report(const char *label, double *times, int count) {
    qsort(times, count, sizeof *times, compare);
    printf("%-12s %3d samples   p50 %.3f   p95 %.3f   p99 %.3f   max %.3f ms\n", label, count,
           times[(count * 50 - 1) / 100], times[(count * 95 - 1) / 100],
           times[(count * 99 - 1) / 100], times[count - 1]);
}

static int observe(const Session *s, int peers, Workload *work, int *busy) {
    const World *grids[PLAYERS];
    int count = 0, active = 0, falling = 0;
    *busy = 0;
    work->props = 0;
    for (int slot = 0; slot <= peers; ++slot) {
        const World *w = frontier_world(s, slot);
        int j = 0;
        while (j < count && grids[j] != w)
            ++j;
        if (j < count)
            continue;
        grids[count++] = w;

        if (w->rigid)
            rigid_accumulate(w, &work->profile);
        work->changed += w->work.changed;
        // Count sustained activity across grids, excluding trivial one-cell edits.
        *busy += w->work.changed >= BUSY_CHANGED_CELLS;
        work->tested += w->work.tested;
        work->support += w->work.support_visits;
        work->ejected += w->transfers.ejected;
        work->landed += w->transfers.landed;
        work->spills += w->transfers.spills;
        work->converted += w->transfers.converted;
        active += w->active;
        PieceInfo piece;
        for (int i = 0; rigid_piece(w, i, &piece); ++i) {
            if (piece.background || piece.anchored || !piece.enabled)
                continue;
            ++work->props;
            falling += piece.vy > 0.5f;
        }
    }
    if (active > work->peak_active)
        work->peak_active = active;
    if (work->props > work->peak_props)
        work->peak_props = work->props;
    if (falling > work->peak_falling)
        work->peak_falling = falling;
    return count;
}

static bool send_views(Streams *stream, const Session *s, int peers) {
    EncodeView views[PLAYERS - 1];
    for (int i = 0; i < peers; ++i)
        views[i] = (EncodeView){.sender = &stream->senders[i],
                                .view = frontier_view(s, i + 1),
                                .slot = i + 1,
                                .accepted = s->controls[i + 1].accepted,
                                .sample = s->verified,
                                .raw = stream->raw[i],
                                .packet = stream->packet[i],
                                .capacity = stream->capacity};
    encode_views(s->workers, views, peers);
    for (int i = 0; i < peers; ++i) {
        size_t n = views[i].bytes;
        if (!n)
            return false;
        stream->bytes += n;
        if (n > stream->peak_packet)
            stream->peak_packet = n;
    }
    return true;
}

static void count_chunk(void *context, Origin origin) {
    (void)origin;
    ++*(unsigned *)context;
}

static int observe_actions(const Session *s, int peers, Workload *work) {
    int grips = 0, blasts = 0;
    for (int slot = 0; slot <= peers; ++slot) {
        const World *w = frontier_world(s, slot);
        const Player *p = &w->players[slot];
        if (!p->spawned)
            continue;
        Operation op = w->previous[slot].op;
        work->shots += op == SHOOT_ARROW || op == SHOOT_FIRE_ARROW;
        grips += op == DRAG && rigid_grip(w, slot).id != 0;
        work->slippery_steps += p->grounded && p->slippery_support;
        work->coated_steps += p->oil_ticks != 0;
    }
    work->drag_steps += grips;
    if (grips > work->peak_grips)
        work->peak_grips = grips;
    if (s->script_state) {
        const RigidEvents *events = &s->script_state->events;
        for (size_t i = 0; i < events->count; ++i) {
            bool exploded = events->items[i].exploded;
            blasts += exploded;
            work->fractures += !exploded;
        }
    }
    work->blasts += blasts;
    if (blasts > work->peak_blasts)
        work->peak_blasts = blasts;
    return blasts;
}

static bool measure(const Scene *scene, Session *s, Streams *stream) {
    int ticks = scene->ticks;
    if (ticks < 1 || ticks > MAX_TICKS)
        return false;
    double tick_ms[MAX_TICKS], cut_ms[MAX_TICKS], blast_ms[MAX_TICKS], move_ms[MAX_TICKS];
    double split_ms[MAX_TICKS], regroup_ms[MAX_TICKS];
    double stream_ms[MAX_TICKS / 2], publish_ms[MAX_TICKS / 2];
    int cuts = 0, blasts = 0, moves = 0, streams = 0, peak_grids = 0, split_ticks = 0;
    int splits = 0, regroups = 0, busy_ticks = 0, last_grids = 0;
    int over_budget = 0, publish_over_budget = 0;
    const double budget_ms = 1000.0 / HZ;
    Origin previous[PLAYERS] = {0};
    Workload work = {0};
    World *w = &s->world;
    for (int i = 0; i < ticks; ++i) {
        double start = now_ms();
        if (start < 0 || !session_seal(s)) {
            fprintf(stderr, "%s stopped before tick %d\n", scene->path, i + 1);
            return false;
        }
        double end = now_ms();
        if (end < 0)
            return false;
        tick_ms[i] = end - start;
        over_budget += tick_ms[i] > budget_ms;
        if (scene->sample_cuts && w->previous[0].op == CUSTOM)
            cut_ms[cuts++] = tick_ms[i];

        if (scene->peers) {
            bool moved = false;
            for (int slot = 0; slot <= scene->peers; ++slot) {
                Origin origin = frontier_world(s, slot)->origin;
                moved |= origin.x != previous[slot].x || origin.y != previous[slot].y;
                previous[slot] = origin;
            }
            if (i && moved)
                move_ms[moves++] = tick_ms[i];
        }
        if (scene->peers && (i + 1) % 2 == 0) {
            start = now_ms();
            if (start < 0 || !send_views(stream, s, scene->peers))
                return false;
            end = now_ms();
            if (end < 0)
                return false;
            stream_ms[streams] = end - start;
            publish_ms[streams] = tick_ms[i] + stream_ms[streams];
            publish_over_budget += publish_ms[streams++] > budget_ms;
        }

        int busy;
        int grids = observe(s, scene->peers, &work, &busy);
        if (observe_actions(s, scene->peers, &work))
            blast_ms[blasts++] = tick_ms[i];
        if (i && grids > last_grids)
            split_ms[splits++] = tick_ms[i];
        if (grids == 1 && last_grids > 1)
            regroup_ms[regroups++] = tick_ms[i];
        busy_ticks += grids > 1 && grids == scene->peers + 1 && busy == grids;
        last_grids = grids;
        split_ticks += grids > 1;
        if (grids > peak_grids)
            peak_grids = grids;
    }

    // Hash the final primary grid after the timing samples.
    w->hash_state = true;
    sim_commit(w, true);
    printf("%s   seed=%" PRIu64 "   world_digest=%016" PRIx64 "\n", scene->path, w->seeds.game,
           w->digest);
    printf("Host threads   %u including the caller\n", workers_count(s->workers));
    report("Host tick", tick_ms, ticks);
    printf("Over 60 Hz budget   %d/%d ticks\n", over_budget, ticks);
    if (cuts)
        report("Cut tick", cut_ms, cuts);
    if (blasts)
        report("Blast tick", blast_ms, blasts);
    if (moves)
        report("Grid move", move_ms, moves);
    if (splits)
        report("Grid split", split_ms, splits);
    if (regroups)
        report("Grid regroup", regroup_ms, regroups);
    printf("Terrain   peak_active=%d   changed=%" PRIu64 "   tested=%" PRIu64
           "   support_visits=%" PRIu64 "\n",
           work.peak_active, work.changed, work.tested, work.support);
    printf("Loose props   peak=%d   peak_falling=%d   final=%d\n", work.peak_props,
           work.peak_falling, work.props);
    printf("Matter   ejected=%" PRIu64 "   landed=%" PRIu64 "   spills=%" PRIu64
           "   converted=%" PRIu64 "\n",
           work.ejected, work.landed, work.spills, work.converted);
    printf("Physics   builds=%" PRIu64 "   collider_ms=%.3f   solver_ms=%.3f\n",
           work.profile.builds, work.profile.build_ms, work.profile.step_ms);
    if (scene->min_blasts)
        printf("Blasts   total=%d   peak_per_tick=%d\n", work.blasts, work.peak_blasts);
    if (scene->min_grips)
        printf("Hauling   drag_steps=%d   peak_grips=%d   slippery_steps=%d   coated_steps=%d"
               "   fractures=%d\n",
               work.drag_steps, work.peak_grips, work.slippery_steps, work.coated_steps,
               work.fractures);
    if (scene->min_shots)
        printf("Archery   shot_inputs=%d\n", work.shots);
    if (streams) {
        unsigned sleeping = 0;
        frontier_chunks(s, count_chunk, &sleeping);
        report("Peer views", stream_ms, streams);
        report("Tick + views", publish_ms, streams);
        printf("Over 60 Hz budget with views   %d/%d publication ticks\n", publish_over_budget,
               streams);
        printf("Frontier   peak_grids=%d   split_ticks=%d   busy_split_ticks=%d   "
               "sleeping_chunks=%u\n",
               peak_grids, split_ticks, busy_ticks, sleeping);
        printf("Encoded peer views   peers=%d   total_bytes=%zu   peak_packet_bytes=%zu\n",
               scene->peers, stream->bytes, stream->peak_packet);
    }
    if ((scene->sample_cuts && !cuts) || work.peak_falling < scene->min_falling ||
        peak_grids < scene->min_grids ||
        (scene->min_blasts && (work.blasts < scene->min_blasts || work.peak_blasts < 2)) ||
        (scene->min_grips && (work.peak_grips < scene->min_grips || !work.slippery_steps ||
                              !work.coated_steps || !work.fractures || !work.spills)) ||
        work.shots < scene->min_shots || busy_ticks < scene->min_busy_ticks ||
        regroups < scene->min_regroups || work.ejected < scene->min_ejected) {
        fprintf(stderr, "%s did not reach its workload targets\n", scene->path);
        return false;
    }
    return true;
}

static bool run(const Scene *scene, unsigned workers) {
    Game game = {0};
    Session *s = calloc(1, sizeof *s);
    Streams stream = {0};
    bool ok = false;
    if (!s || !game_load(scene->path, GAME_HOST, &game) || !game_start_world(&game, game.seed) ||
        !session_init_assets(s, game.seed, !scene->peers, ON_DEMAND, false, game.textures))
        goto done;

    s->workers = workers_open(workers);
    if (workers > 1 && !s->workers) {
        fprintf(stderr, "Cannot start %u host threads\n", workers);
        goto done;
    }
    game_play_attach(&game, s);
    if (!frontier_open(s))
        goto done;
    s->members = (1u << (scene->peers + 1)) - 1;
    if (scene->peers) {
        stream.capacity = 1 + ZSTD_compressBound(STREAM_BYTES);
        stream.senders = calloc(scene->peers, sizeof *stream.senders);
        if (!stream.senders)
            goto done;
        for (int i = 0; i < scene->peers; ++i) {
            stream.raw[i] = malloc(STREAM_BYTES);
            stream.packet[i] = malloc(stream.capacity);
            if (!stream.raw[i] || !stream.packet[i])
                goto done;
            stream_manifest(&stream.senders[i].view.manifest, game.textures);
        }
    }
    ok = measure(scene, s, &stream);

done:
    for (int i = 0; i < scene->peers; ++i) {
        free(stream.packet[i]);
        free(stream.raw[i]);
    }
    free(stream.senders);
    if (s)
        session_close(s);
    game_close(&game);
    free(s);
    if (!ok)
        fprintf(stderr, "%s benchmark failed\n", scene->path);
    return ok;
}

int main(int argc, char **argv) {
    const char *program = argv[0];
    unsigned workers = 0;
    if (argc >= 2 && !strcmp(argv[1], "--workers")) {
        uint64_t count;
        if (argc < 3 || !seed_parse(argv[2], &count) || !count || count > WORKERS_MAX) {
            fprintf(stderr, "--workers requires an integer from 1 to %d\n", WORKERS_MAX);
            return EXIT_FAILURE;
        }
        workers = count;
        argc -= 2;
        argv += 2;
    }
    for (size_t i = 0; i < sizeof scenes / sizeof *scenes; ++i) {
        if (argc == 1 && !run(&scenes[i], workers))
            return EXIT_FAILURE;
        if (argc == 2 && !strcmp(argv[1], scenes[i].path))
            return run(&scenes[i], workers) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 1)
        return EXIT_SUCCESS;
    fprintf(stderr, "Usage: %s [--workers N] [scene directory]\n", program);
    return EXIT_FAILURE;
}
