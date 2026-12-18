#include "net_enet.h"
#include "view.h"
#include "regions.h"
#include "rigid.h"

#include <SDL3/SDL.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *ip, *replay, *record;
    uint16_t port;
    uint64_t ticks;
    Route route;
    bool headless, demo, loss, beam, beam_test, delay_load, stream;
} Options;

static unsigned number(const char *s, unsigned max) {
    if (!*s || strspn(s, "0123456789") != strlen(s))
        return 0;
    unsigned long value = strtoul(s, NULL, 10);
    return value > max ? 0 : (unsigned)value;
}

static bool parse(Options *o, int argc, char **argv) {
    if (argc == 1) {
        const char *port = getenv("PIXELFALL_PORT");
        o->port = port ? number(port, 65535) : 24680;
        if (!o->port)
            fprintf(stderr, "PIXELFALL_PORT must be between 1 and 65535\n");
        return o->port != 0;
    }
    bool solo = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--host") || !strcmp(arg, "--join")) {
            if (o->port)
                return false;
            if (!strcmp(arg, "--join") && ++i < argc)
                o->ip = argv[i];
            if (++i >= argc || !(o->port = number(argv[i], 65535)))
                return false;
        } else if (!strcmp(arg, "--solo"))
            solo = true;
        else if (!strcmp(arg, "--regions") && !o->route && ++i < argc) {
            if (!strcmp(argv[i], "shared"))
                o->route = SHARED;
            else if (!strcmp(argv[i], "split"))
                o->route = SPLIT;
            else if (!strcmp(argv[i], "travel"))
                o->route = TRAVEL;
            else
                return false;
        } else if (!strcmp(arg, "--beam"))
            o->beam = true;
        else if (!strcmp(arg, "--beam-test"))
            o->beam_test = o->beam = true;
        else if (!strcmp(arg, "--record") || !strcmp(arg, "--replay")) {
            const char **path = !strcmp(arg, "--record") ? &o->record : &o->replay;
            if (*path || ++i >= argc || !*argv[i] || !strncmp(argv[i], "--", 2))
                return false;
            *path = argv[i];
        } else if (!strcmp(arg, "--ticks") && !o->ticks && ++i < argc) {
            if (!(o->ticks = number(argv[i], 1000000000)))
                return false;
        } else if (!strcmp(arg, "--stream"))
            o->stream = true;
        else if (!strcmp(arg, "--demo"))
            o->demo = true;
        else if (!strcmp(arg, "--headless"))
            o->headless = true;
        else if (!strcmp(arg, "--delay-load"))
            o->delay_load = true;
        else if (!strcmp(arg, "--loss-test"))
            o->loss = true;
        else
            return false;
    }
    if (o->stream && (!o->port || o->route || o->beam_test))
        return false;
    if (o->delay_load && (o->route != TRAVEL || !o->ip))
        return false;
    if (o->route && (o->beam || o->demo || o->record || o->replay))
        return false;
    if (o->beam_test && o->demo) {
        fprintf(stderr, "--beam-test runs a read-only script and cannot use --demo.\n");
        return false;
    }
    return !(solo && (o->port || o->replay)) && !(o->record && o->ip) &&
           !(o->replay && (o->record || o->port || o->demo || o->beam)) &&
           !(o->loss && (!o->port || o->ip)) && (!o->headless || o->ticks || o->port || o->replay);
}

enum { QUEUE = 32, CLOSE_TIMEOUT_MS = 2500 };
typedef struct {
    Input cursor, items[QUEUE];
    uint32_t sent, accepted;
    uint64_t demo_cycle;
    bool demo, flight_selected;
} LocalPlayer;

static bool stamp(void *context, Input in) {
    LocalPlayer *player = context;
    // W already drives vertical movement in flight. Follow queued toggles so
    // pressing F then W in one poll does not interrupt a held brush.
    if (in.tool == JUMP && player->flight_selected)
        return true;
    if (player->sent == UINT32_MAX || player->sent - player->accepted >= QUEUE) {
        fprintf(stderr, "Action queue full. Stopping before losing an edit.\n");
        return false;
    }
    if (in.tool == TOGGLE_FLIGHT)
        player->flight_selected = !player->flight_selected;
    in.action = player->sent + 1;
    player->items[player->sent++ % QUEUE] = in;
    return true;
}

static void confirm(LocalPlayer *player, const Session *s, int slot) {
    const Snapshot *v = session_view(s, UINT64_MAX);
    if (player->sent > player->accepted && v->frame.slots[slot].action == player->accepted + 1)
        ++player->accepted;
}

static bool sample(Session *s, Net *net, LocalPlayer *player, uint64_t t, Prediction *pending) {
    Input in = player->cursor;
    if (!in.radius) // Headless spectator.
        return true;
    if (player->demo) {
        in.controls &= ~HIDE_CURSOR;
        int slot = net->slot;
        const Player *p = pending ? &net->streams[0]->state.players[slot] : &s->world.players[slot];
        in.x = sim_view_left(p) + (t * 2 + slot * 107) % VIEW_W;
        in.y = SURFACE_Y + 50 + slot * 48;
        in.tool = (t / 80 + slot) % POUR_OIL + 1;
        // Manual edits share the action queue but don't count as scripted cuts.
        // After a long takeover, resume with only the current cycle's cut.
        uint64_t cycle = t / (3 * HZ) + 1;
        if (cycle != player->demo_cycle && player->sent == player->accepted) {
            if (!stamp(player, (Input){slot % 2 ? 380 : 260, SURFACE_Y + 127, CUT, 8, 0, 0}))
                return false;
            player->demo_cycle = cycle;
        }
    }
    if (player->accepted < player->sent) {
        in = player->items[player->accepted % QUEUE];
        in.controls = (in.controls & ~MOVEMENT) | (player->cursor.controls & MOVEMENT);
    }
    if (!net->server)
        return session_input(s, 0, in);
    if (!net_input(net, in))
        return false;
    if (pending) {
        pending->sent = net->samples[net->slot];
        pending->inputs[pending->sent % STREAM_HISTORY] = in;
    }
    return true;
}

enum { HISTOGRAM = 100000 };
typedef struct {
    bool delay_load;
    uint64_t grace_start, grace_ns, abandoned, crossings, loaded, stored, sleeping;
    uint64_t buckets[HISTOGRAM], count, total, max, changed, tested, colliders, ejected, landed,
        spills;
} Costs;

static void observe(void *context, RegionEvent event) {
    Costs *c = context;
    if (event == GRACE_BEGIN)
        c->grace_start = SDL_GetTicksNS();
    else if (event == GRACE_END)
        c->grace_ns += SDL_GetTicksNS() - c->grace_start;
    else if (event == PAGE_LOAD && c->delay_load) {
        SDL_Delay(100);
        c->delay_load = false;
        fprintf(stderr, "Delayed first cold load by 100 ms\n");
    }
}

static unsigned percentile(const Costs *c, unsigned percent) {
    uint64_t target = (c->count * percent + 99) / 100;
    for (unsigned i = 0; i < HISTOGRAM; ++i) {
        if (target <= c->buckets[i])
            return i;
        target -= c->buckets[i];
    }
    return HISTOGRAM;
}

static void measure(Costs *c, uint64_t ns, RegionStats stats) {
    uint64_t us = (ns + 999) / 1000;
    ++c->count;
    c->total += us;
    ++c->buckets[us < HISTOGRAM ? us : HISTOGRAM - 1];
    if (us > c->max)
        c->max = us;
    c->abandoned += stats.abandoned;
    c->crossings += stats.crossings;
    c->loaded += stats.loaded;
    c->stored += stats.stored;
    c->sleeping += stats.sleeping;
    c->changed += stats.changed;
    c->tested += stats.tested;
    c->colliders += stats.colliders;
    c->ejected += stats.ejected;
    c->landed += stats.landed;
    c->spills += stats.spills;
}

// A stream client owns no Session, World, solver or replay history. ENet
// publishes complete views independently of the input and render clocks.
static bool stream_client(const Options *o, Net *net, View *view) {
    LocalPlayer player = {.cursor.radius = view || o->demo ? DEFAULT_RADIUS : 0};
    Prediction pending = {0};
    const StreamView *cache = net->streams[0];
    const StreamState *state = &cache->state;
    Stats stats = {.mode = "STREAM", .demo = o->demo};
    uint64_t start = SDL_GetTicksNS(), traffic = start, previous = 0, steps = 0, draw = 0;
    uint64_t closing = 0, arrival = start;
    bool quit = false;
    while (!quit && !net->ending && (!o->ticks || state->frame.tick < o->ticks)) {
        uint64_t received = net->received;
        if (!net_pump(net, NULL))
            return false;
        uint64_t now = SDL_GetTicksNS();
        if (received != net->received)
            arrival = now;
        if (!net->slot && now - start > 10 * SDL_NS_PER_SECOND) {
            fprintf(stderr, "Stream connection timed out on UDP %u.\n", o->port);
            return false;
        }
        player.accepted = net->accepted;
        bool finished = net->ending || (o->ticks && state->frame.tick >= o->ticks);
        bool can_edit = net->slot && !closing && !finished;
        if (can_edit && player.sent == player.accepted)
            player.flight_selected = state->players[net->slot].flying;
        if (view && !view_poll(view, &player.cursor, can_edit ? stamp : NULL, &player, &quit))
            return false;
        if (quit && !closing && player.accepted < player.sent) {
            closing = SDL_GetTicks() + CLOSE_TIMEOUT_MS;
            quit = false;
        }
        if (closing && (player.accepted == player.sent || SDL_GetTicks() >= closing))
            quit = true;
        uint64_t target = (now - start) * HZ / SDL_NS_PER_SECOND;
        if (!finished && !quit && net->slot && target > steps) {
            steps = target;
            player.demo = o->demo && !closing && (!view || !view_holding(view));
            if (!sample(NULL, net, &player, steps, &pending))
                return false;
        }
        if (view && (now >= draw || finished)) {
            if (now - traffic >= SDL_NS_PER_SECOND) {
                stats.bytes_sec = (net->received - previous) * SDL_NS_PER_SECOND / (now - traffic);
                traffic = now;
                previous = net->received;
            }
            stats.slot = net->slot;
            stats.verified = state->frame.tick;
            stats.rtt = net_rtt(net);
            stats.waiting = closing || now - arrival > SDL_NS_PER_SECOND / 5;
            if (finished)
                pending.sent = state->sample;
            if (!view_stream(view, cache, &pending, player.cursor, &stats)) {
                SDL_Log("Stream draw failed: %s", SDL_GetError());
                return false;
            }
            draw = now + SDL_NS_PER_SECOND / HZ;
        }
        SDL_Delay(1);
    }
    if (player.accepted < player.sent)
        fprintf(stderr, "Session ended with %u unconfirmed edits.\n",
                player.sent - player.accepted);
    printf("tick=%" PRIu64 " stream rx=%" PRIu64 " tx=%" PRIu64 " actions=%u\n", state->frame.tick,
           net->received, net->bytes, player.accepted);
    return true;
}

static bool loop(const Options *o, Session *s, Net *net, View *view, FILE *file, Costs *costs) {
    LocalPlayer player = {.cursor.radius = view || o->demo ? DEFAULT_RADIUS : 0};
    uint64_t start = SDL_GetTicksNS(), draw = 0, steps = 0, traffic = start, previous = 0;
    uint64_t arrival = start, estimate = 0, closing = 0;
    bool script = o->beam_test || s->regions;
    Stats stats = {.demo = o->demo,
                   .mode = s->regions    ? "REGIONS"
                           : script      ? "BEAM TEST"
                           : o->replay   ? "REPLAY"
                           : net->server ? "JOIN"
                           : o->port     ? "HOST"
                                         : "SOLO"};
    RigidProfile profile = {0};
    uint64_t ejected = 0, landed = 0, spills = 0, trace = 0;
    bool quit = false, fast = o->headless && !o->port;
    bool waiting = (o->beam || s->regions) && o->port && !net->server;
    while (!quit && (!o->ticks || s->verified < o->ticks)) {
        bool can_edit = !waiting && !script && !closing && !o->replay &&
                        (!net->server || (net->slot && !net->ending && net->sync == NET_PLAYING));
        if (can_edit && player.sent == player.accepted)
            player.flight_selected = s->world.players[net->slot].flying;
        if (view && !view_poll(view, &player.cursor, can_edit ? stamp : NULL, &player, &quit))
            return false;
        // A tap and Escape can be delivered in the same event poll. Give already
        // queued stamps a chance to appear in a verified frame before closing.
        if (quit && !closing && player.accepted < player.sent) {
            closing = SDL_GetTicks() + CLOSE_TIMEOUT_MS;
            quit = false;
        }
        // Placement sends just one stamp. Keep the automatic brush paused
        // until release even though subsequent held samples are idle.
        player.demo = o->demo && !closing && (!view || !view_holding(view));
        uint64_t before = s->latest;
        if (net->host && !net_pump(net, s))
            return false;
        uint64_t now = SDL_GetTicksNS();
        if (s->regions)
            s->camera = net->slot;
        if (waiting) {
            waiting = !net_has_peer(net);
            if (s->regions)
                for (int i = 1; i < PLAYERS; ++i)
                    waiting |= !net->ready[i];
            start = now;
        }
        uint64_t target = fast ? steps + 8 : (now - start) * HZ / SDL_NS_PER_SECOND;
        if (net->server) {
            // The host may have sealed our pending stamp while its confirmation
            // was missing. Retry only actions beyond the checkpoint.
            if (net->accepted > player.sent)
                return false;
            if (net->accepted > player.accepted)
                player.accepted = net->accepted;
            if (!net->slot && now - start > 10 * SDL_NS_PER_SECOND) {
                fprintf(stderr,
                        "Connection timed out on UDP %u. The room may be full or the port in use "
                        "by another application.\n",
                        o->port);
                return false;
            }
            if (!quit && net->slot && net->sync == NET_PLAYING && target > steps && !net->ending &&
                (!o->ticks || s->verified < o->ticks)) {
                steps = target;
                if (!script && !sample(s, net, &player, steps, NULL))
                    return false;
            }
        }
        for (int i = 0; i < 8 && !quit; ++i) {
            if (o->ticks && s->verified >= o->ticks)
                break;
            uint64_t begin = SDL_GetTicksNS();
            // A burst of expensive liquid impacts can leave several ticks due.
            // Service input, packets and drawing between slow ticks. The next
            // iteration resumes at the same fixed step without dropping work.
            if (i && !fast && begin - now >= SDL_NS_PER_SECOND / HZ)
                break;
            if (net->server) {
                NetStep result = net_advance(net, s);
                if (result == NET_WAITING)
                    break;
                if (result == NET_FAILED)
                    return false;
                confirm(&player, s, net->slot);
            } else {
                if (steps >= target)
                    break;
                ++steps;
                if (o->replay) {
                    if (!session_load(s, file, &quit)) {
                        fprintf(stderr, "%s: invalid or incomplete replay after tick %" PRIu64 "\n",
                                o->replay, s->verified);
                        return false;
                    }
                } else {
                    if (!(s->regions ? regions_demo(s)
                          : script   ? session_beam_demo(s)
                                     : sample(s, net, &player, steps, NULL)))
                        return false;
                    if (!session_seal(s))
                        return false;
                    confirm(&player, s, 0);
                    if (o->record && !session_save(s, file)) {
                        perror(o->record);
                        return false;
                    }
                    if (net->host && !net_broadcast(net, s))
                        return false;
                }
            }
            if (s->world.rigid && !quit) {
                rigid_accumulate(&s->world, &profile);
                Transfers a = s->world.transfers;
                ejected += a.ejected;
                landed += a.landed;
                spills += a.spills;
                trace = sim_mix(trace, s->world.digest);
            }
            uint64_t elapsed = SDL_GetTicksNS() - begin;
            stats.step_us = elapsed / 1000;
            if (costs && !quit)
                measure(costs, elapsed, regions_stats(s));
            if (closing && player.accepted == player.sent)
                quit = true;
        }
        if (closing && SDL_GetTicks() >= closing)
            quit = true;
        if (net->ending && net->end_tick == s->verified)
            quit = true;
        // Keep draining the two verified views during silence. Extrapolate only
        // the display deadline, never the input stream or simulation.
        if (before != s->latest)
            arrival = now;
        uint64_t clock_tick = s->latest;
        if (net->slot && !net->ending)
            clock_tick += (now - arrival) * HZ / SDL_NS_PER_SECOND;
        if (clock_tick > estimate) {
            uint64_t available = s->verified + DELAY;
            if (clock_tick > available)
                stats.misses += clock_tick - (estimate > available ? estimate : available);
            estimate = clock_tick;
        }
        bool finished = quit || (o->ticks && s->verified >= o->ticks);
        uint64_t ready = SDL_GetTicksNS();
        if (view && (ready >= draw || finished)) {
            if (ready - traffic >= SDL_NS_PER_SECOND) {
                stats.bytes_sec = (net->bytes - previous) * SDL_NS_PER_SECOND / (ready - traffic);
                traffic = ready;
                previous = net->bytes;
            }
            stats.slot =
                waiting || script || o->replay || (net->server && !net->slot) ? -1 : net->slot;
            stats.latest = s->latest;
            stats.verified = s->verified;
            stats.digest = s->verified_digest;
            if (s->regions) {
                RegionStats regions = regions_stats(s);
                stats.frozen = regions.frozen;
                stats.footprint = regions.tiles;
            }
            stats.rtt = net->host ? net_rtt(net) : 0;
            stats.recovering = net->attempts && net->sync != NET_PLAYING;
            stats.waiting = waiting || closing || net->sync != NET_PLAYING ||
                            (net->server && (!net->slot || estimate > s->verified + DELAY));
            const Snapshot *displayed = session_view(s, finished ? UINT64_MAX : estimate);
            stats.camera = s->regions ? (Camera){0} : session_camera(displayed, stats.slot);
            if (!view_draw(view, displayed, player.cursor, &stats)) {
                SDL_Log("Draw failed: %s", SDL_GetError());
                return false;
            }
            draw = ready + SDL_NS_PER_SECOND / HZ;
        }
        if (!fast && ready - now < SDL_NS_PER_SECOND / HZ)
            SDL_Delay(1);
    }
    if (player.accepted < player.sent)
        fprintf(stderr, "Session ended with %u unconfirmed edits.\n",
                player.sent - player.accepted);
    if (o->record && !session_finish(file)) {
        perror(o->record);
        return false;
    }
    if (net->host && !net->server) {
        if (!net_finish(net, s))
            return false;
        uint64_t deadline = SDL_GetTicks() + CLOSE_TIMEOUT_MS;
        while (net->host->connectedPeers && SDL_GetTicks() < deadline) {
            if (!net_pump(net, s))
                return false;
            SDL_Delay(1);
        }
    }
    if (s->world.rigid)
        printf("beam trace=%016" PRIx64 " ejected=%" PRIu64 " landed=%" PRIu64 " spills=%" PRIu64
               " builds=%" PRIu64 " collider_ms=%.3f solver_ms=%.3f\n",
               trace, ejected, landed, spills, profile.builds, profile.build_ms, profile.step_ms);
    if (costs && costs->count) {
        printf("grace_room_ticks=%" PRIu64 " grace_us=%" PRIu64 " crossings=%" PRIu64
               " loaded=%" PRIu64 " stored=%" PRIu64 " sleeping_tiles=%" PRIu64 "\n",
               costs->abandoned, costs->grace_ns / 1000, costs->crossings, costs->loaded,
               costs->stored, costs->sleeping);
        printf("regions ticks=%" PRIu64 " mean_us=%" PRIu64
               " p50_us=%u p95_us=%u p99_us=%u max_us=%" PRIu64 " changed=%" PRIu64
               " tested=%" PRIu64 " colliders=%" PRIu64 " ejected=%" PRIu64 " landed=%" PRIu64
               " spills=%" PRIu64 "\n",
               costs->count, costs->total / costs->count, percentile(costs, 50),
               percentile(costs, 95), percentile(costs, 99), costs->max, costs->changed,
               costs->tested, costs->colliders, costs->ejected, costs->landed, costs->spills);
    }
    printf("tick=%" PRIu64 " digest=%016" PRIx64 " repairs=%" PRIu64 " dropped=%" PRIu64
           " tx=%" PRIu64 " missed=%" PRIu64 " actions=%u\n",
           s->verified, s->verified_digest, net->repairs, net->dropped, net->bytes, stats.misses,
           player.accepted);
    return true;
}

static void usage(FILE *file) {
    fputs(
        "Usage: pixelfall [--solo | --host PORT | --join IPv4 PORT | --replay FILE]\n"
        "  [--record FILE] [--beam] [--demo | --beam-test] [--headless] [--ticks N] [--loss-test]\n"
        "  [--stream]  Use partial views on both --host and --join (interactive rooms).\n"
        "  [--regions shared|split|travel]  Five scripted players. Hosts wait for four peers.\n"
        "  --delay-load  Stall a travel peer for 100 ms on its first cold load.\n"
        "  pixelfall --hourglass\n"
        "  With no arguments, host or join a local room on UDP 24680 (PIXELFALL_PORT).\n"
        "  --solo       Play an independent room.\n"
        "  --beam       Start with a beam over the tank. Network hosts wait for a peer.\n"
        "  --demo       Auto-paint when idle. You can still move and edit.\n"
        "  --beam-test  Run the read-only two-player beam script. Includes --beam.\n"
        "  --record     Save the solo or host session. --replay plays it read-only.\n"
        "  --headless   Skip the window. --ticks N stops at tick N.\n"
        "  --loss-test  Drop selected host updates to exercise repair.\n"
        "  Click a toolbar tool or press 1 through 9 for shortcuts.\n"
        "  Use the toolbar arrows or scroll over it for more tools, including Box and Barrel.\n"
        "  Click with Fir to pin its base in the background. Erase across the trunk to fell it.\n"
        "  Select Spray and click to stamp graffiti on rock, wood or a prop.\n"
        "  Select Paint and drag to color rock, wood or props. Scroll to resize the brush.\n"
        "  Tab selects the next tool and Shift+Tab selects the previous tool.\n"
        "  Hold Shift with Beam selected for a box. Scroll over the room to resize.\n"
        "  Hold Ctrl while placing a prop to put it in the background.\n"
        "  8 or middle mouse grabs a prop. Drag and release to throw.\n"
        "  Press Q to kick near your feet in the direction you face.\n",
        file);
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        usage(stdout);
        return EXIT_SUCCESS;
    }
    if (argc == 2 && !strcmp(argv[1], "--hourglass"))
        return view_hourglass();
    Options options = {0};
    if (!parse(&options, argc, argv)) {
        usage(stderr);
        return EXIT_FAILURE;
    }
    bool streaming = options.stream && options.ip;
    Session *s = NULL;
    if (!streaming) {
        s = malloc(sizeof *s);
        if (!s) {
            perror("Cannot allocate session");
            return EXIT_FAILURE;
        }
        // Headless stream hosts still publish the tile and hit-test layers.
        if (options.headless && !options.stream)
            session_init_headless(s, ROOM_SEED);
        else
            session_init(s, ROOM_SEED);
    }
    bool ok = false;
    Net net = {0};
    FILE *file = NULL;
    View *view = NULL;
    Costs *costs = NULL;
    if (options.route && (!regions_open(s, options.route) || !(costs = calloc(1, sizeof *costs))))
        goto done;
    if (costs) {
        costs->delay_load = options.delay_load;
        regions_configure(s, false, observe, costs);
    }
    if (!streaming && options.beam && !session_beam(s)) {
        fprintf(stderr, "Cannot initialize beam scene\n");
        goto done;
    }
    NetMode mode = options.stream                       ? NET_STREAM
                   : options.beam_test || options.route ? NET_SCRIPT
                                                        : NET_ROOM;
    if (options.port && !net_open(&net, options.ip, options.port, options.loss, argc == 1, mode)) {
        fprintf(stderr, "Cannot open ENet on port %u\n", options.port);
        goto done;
    }
    if (!options.headless && !(view = view_open()))
        goto done;
    if (options.record || options.replay) {
        const char *path = options.record ? options.record : options.replay;
        file = fopen(path, options.record ? "wb" : "rb");
        if (!file) {
            perror(path);
            goto done;
        }
        if (!session_header(s, file, options.record != NULL)) {
            if (ferror(file))
                perror(path);
            else
                fprintf(stderr, "%s: invalid or incompatible recording header\n", path);
            goto done;
        }
    }
    if (net.server) {
        net.join_limit = options.ticks;
        fprintf(stderr, "Joining %s on UDP %u\n", options.ip ? options.ip : "127.0.0.1",
                options.port);
    } else if (options.port) {
        fprintf(stderr, "Listening on UDP %u\n", options.port);
        if (options.beam)
            fprintf(stderr, "Waiting for a peer using %s\n",
                    options.stream      ? "--stream"
                    : options.beam_test ? "--beam-test"
                                        : "--beam");
    }
    ok = streaming ? stream_client(&options, &net, view)
                   : loop(&options, s, &net, view, file, costs);
done:
    if (file && fclose(file)) {
        perror(options.record ? options.record : options.replay);
        ok = false;
    }
    if (!ok)
        fprintf(stderr, "Session failed at tick %" PRIu64 "\n",
                s                ? s->world.tick
                : net.streams[0] ? net.streams[0]->state.frame.tick
                                 : 0);
    if (view)
        view_close(view);
    if (net.host)
        net_close(&net);
    free(costs);
    if (s) {
        regions_close(s);
        rigid_close(&s->world);
        free(s);
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
