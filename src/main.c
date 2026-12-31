#define _POSIX_C_SOURCE 200809L

#include "catalogue.h"
#include "discovery.h"
#include "launcher.h"
#include "net_enet.h"
#include "game.h"
#include "game_menu.h"
#include "game_play.h"
#include "log.h"
#include "console.h"
#include "seed.h"
#include "view.h"
#include "frontier.h"
#include "regions.h"
#include "rigid.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <glib/gstdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

typedef enum { LAUNCH, RUN, LIST, LOOKUP, LICENSES } Command;

typedef struct {
    Command command;
    const char *game, *ip, *replay, *record, *log_level;
    const char *broadcast, *lobby_name;
    uint16_t port, broadcast_port;
    bool no_advertise;
    unsigned workers;
    uint64_t ticks, seed;
    Route route;
    bool seeded, help, debug, solo, direct;
    bool headless, demo, loss, beam, beam_test, delay_load, slow_chunks, local_share;
} Options;

static unsigned number(const char *s, unsigned max) {
    uint64_t value;
    return seed_parse(s, &value) && value <= max ? (unsigned)value : 0;
}

static bool help_requested(const char *arg) {
    return !strcmp(arg, "--help") || !strcmp(arg, "-h");
}

// Return an option diagnostic, or NULL on success.
static const char *parse(Options *o, int argc, char **argv) {
    if (argc == 1) {
        o->command = LAUNCH;
        return NULL;
    }
    if (argc >= 2 && help_requested(argv[1])) {
        o->help = true;
        return NULL;
    }
    if (argc == 2 && !strcmp(argv[1], "--licenses")) {
        o->command = LICENSES;
        return NULL;
    }
    if (argc == 2 && !strcmp(argv[1], "list")) {
        o->command = LIST;
        return NULL;
    }
    if (argc == 3 && !strcmp(argv[1], "lookup") && *argv[2]) {
        o->command = LOOKUP;
        o->game = argv[2];
        return NULL;
    }
    if (argc < 2 || strcmp(argv[1], "run"))
        return "Expected run GAME, list or lookup ID. Run pixelfall --help for usage.";
    o->command = RUN;
    if (argc >= 3 && help_requested(argv[2])) {
        o->help = true;
        return NULL;
    }
    if (argc < 3 || !*argv[2] || *argv[2] == '-')
        return "Missing game name or path. Run pixelfall --help for usage.";
    o->game = argv[2];

    const char *invalid = "Invalid options. Run pixelfall --help for usage.";
    for (int i = 3; i < argc; ++i) {
        const char *arg = argv[i];
        if (help_requested(arg)) {
            o->help = true;
            return NULL;
        } else if (!strcmp(arg, "--host") || !strcmp(arg, "--join")) {
            if (o->port)
                return invalid;
            if (!strcmp(arg, "--join") && ++i < argc)
                o->ip = argv[i];
            if (++i >= argc || !(o->port = number(argv[i], 65535)))
                return invalid;
        } else if (!strcmp(arg, "--broadcast")) {
            if (o->broadcast || i + 2 >= argc || !lobby_valid_address(argv[i + 1]) ||
                !(o->broadcast_port = number(argv[i + 2], UINT16_MAX)))
                return "Expected --broadcast IPv4 PORT";
            o->broadcast = argv[i + 1];
            i += 2;
        } else if (!strcmp(arg, "--lobby-name")) {
            if (o->lobby_name || ++i >= argc || !discovery_valid_name(argv[i]))
                return "Expected a lobby name of 1-64 printable ASCII characters";
            o->lobby_name = argv[i];
        } else if (!strcmp(arg, "--no-advertise")) {
            o->no_advertise = true;
        } else if (!strcmp(arg, "--workers")) {
            if (o->workers || ++i >= argc || !(o->workers = number(argv[i], WORKERS_MAX)))
                return invalid;
        } else if (!strcmp(arg, "--seed")) {
            if (o->seeded || ++i >= argc || !seed_parse(argv[i], &o->seed))
                return invalid;
            o->seeded = true;
        } else if (!strcmp(arg, "--log-level") && !o->log_level && ++i < argc) {
            o->log_level = argv[i];
        } else if (!strcmp(arg, "--debug")) {
            o->debug = true;
        } else if (!strcmp(arg, "--direct")) {
            o->direct = true;
        } else if (!strcmp(arg, "--local"))
            o->local_share = true;
        else if (!strcmp(arg, "--solo"))
            o->solo = true;
        else if (!strcmp(arg, "--regions") && !o->route && ++i < argc) {
            if (!strcmp(argv[i], "shared"))
                o->route = SHARED;
            else if (!strcmp(argv[i], "split"))
                o->route = SPLIT;
            else if (!strcmp(argv[i], "travel"))
                o->route = TRAVEL;
            else
                return invalid;
        } else if (!strcmp(arg, "--beam"))
            o->beam = true;
        else if (!strcmp(arg, "--beam-test"))
            o->beam_test = o->beam = true;
        else if (!strcmp(arg, "--record") || !strcmp(arg, "--replay")) {
            const char **path = !strcmp(arg, "--record") ? &o->record : &o->replay;
            if (*path || ++i >= argc || !*argv[i] || !strncmp(argv[i], "--", 2))
                return invalid;
            *path = argv[i];
        } else if (!strcmp(arg, "--ticks") && !o->ticks && ++i < argc) {
            if (!seed_parse(argv[i], &o->ticks) || !o->ticks)
                return invalid;
        } else if (!strcmp(arg, "--demo"))
            o->demo = true;
        else if (!strcmp(arg, "--headless"))
            o->headless = true;
        else if (!strcmp(arg, "--slow-chunks"))
            o->slow_chunks = true;
        else if (!strcmp(arg, "--delay-load"))
            o->delay_load = true;
        else if (!strcmp(arg, "--loss-test"))
            o->loss = true;
        else
            return invalid;
    }
    if (o->local_share && (o->solo || o->port || o->record || o->replay || o->route || o->beam))
        return invalid;
    if (o->slow_chunks && (o->ip || o->route || o->replay))
        return invalid;
    if (o->delay_load && (o->route != TRAVEL || o->ip))
        return invalid;
    if (o->route && (o->beam || o->demo || o->record || o->replay))
        return invalid;
    if (o->beam_test && o->demo)
        return "--beam-test runs a read-only script and cannot use --demo.";
    if ((o->solo && (o->port || o->replay)) || (o->record && o->ip) ||
        (o->replay && (o->record || o->port || o->demo || o->beam)) ||
        (o->loss && (!o->port || o->ip)) || (o->headless && !o->ticks && !o->port && !o->replay))
        return invalid;
    return NULL;
}

enum { CLOSE_TIMEOUT_MS = 2500 };
static volatile sig_atomic_t interrupted;

static void interrupt(int signal_number) {
    (void)signal_number;
    interrupted = 1;
}

typedef struct {
    Prediction pending;
    Input scripted;
    uint32_t sent, accepted;
} LocalPlayer;

static bool queue_action(void *queue, Input in) {
    LocalPlayer *player = queue;
    if (player->sent == UINT32_MAX || player->sent - player->accepted >= STREAM_PRESSES)
        return false;
    in.action = player->sent + 1;
    player->pending.presses[player->sent++ % STREAM_PRESSES] =
        (StreamPress){in, player->pending.sent};
    return true;
}

// Each confirmed view can supply a held sample for the next send. Number
// taps immediately, so coalesced views cannot overwrite a pending action.
static bool client_input(void *context, Input in, uint32_t accepted) {
    LocalPlayer *player = context;
    // View callbacks run inside net_pump, before the main loop sees the ack.
    player->accepted = accepted;
    if (in.action) {
        if (!queue_action(player, in))
            return false;
        in = frame_idle(in);
    }
    player->scripted = in;
    return true;
}

static bool sample(Session *s, Net *net, GameLocal *local, uint64_t t, bool demo) {
    LocalPlayer *player = local->queue;
    Input in = player->scripted;
    if (!in.radius && local->press) {
        PlayerLocation viewer = s ? (PlayerLocation){s->world.origin, s->world.players[0]}
                                  : stream_viewer(&net->view->state, local->slot);
        int64_t left =
            viewer.player.spawned ? (int64_t)viewer.origin.x + sim_view_left(&viewer.player) : 0;
        local->pending = player->sent - player->accepted;
        local->flying = viewer.player.flying;
        if (!game_local_sample(local, t, left, demo, local->game->window != NULL, &in))
            return false;
    }
    if (!in.radius && player->accepted == player->sent)
        return true;
    Origin target = {in.x, in.y};
    const Origin *drag = NULL;
    bool send_drag = false;
    if (player->accepted < player->sent) {
        Input press = player->pending.presses[player->accepted % STREAM_PRESSES].input;
        if (in.op == DRAG)
            drag = &target;
        // Replay knows the full queue. The host only knows the oldest press,
        // so never send it a target that might belong to a later pickup.
        send_drag = press.op == GRAB && player->sent - player->accepted == 1;
        in = in.radius ? frame_steer(press, in.controls) : press;
    }
    player->scripted = (Input){0};
    if (s)
        return session_input(s, 0, in);
    if (!net_input(net, in, send_drag ? drag : NULL))
        return false;
    stream_record(&player->pending, net->samples[net->slot], in, drag);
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
        log_write(LOG_INFO, "Delayed first cold load by 100 ms");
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

typedef struct {
    uint64_t since, bytes;
} Traffic;

static bool overlay(const Game *game) {
    return game->render_world && game->debug_render;
}

// Start a fresh sample on each activation, excluding traffic while hidden.
static void sample_traffic(Stats *stats, Traffic *traffic, uint64_t bytes, uint64_t now) {
    if (!traffic->since)
        stats->bytes_sec = 0;
    else if (now - traffic->since < SDL_NS_PER_SECOND)
        return;
    else
        stats->bytes_sec = (bytes - traffic->bytes) * SDL_NS_PER_SECOND / (now - traffic->since);
    *traffic = (Traffic){now, bytes};
}

// ENet publishes complete views independently of the input and render clocks.
// Only the renderer uses a temporary solver for local prediction.
static bool stream_client(const Options *o, Net *net, View *view) {
    LocalPlayer player = {0};
    Lobby *l = net->lobby;
    uint32_t generation = l ? l->generation[l->slot] : 0;
    if (!net->script && (!l || l->roles[l->slot] == PLAYER)) {
        net->game->submit = client_input;
        net->game->controller = &player;
    }
    Prediction *pending = &player.pending;
    const StreamView *cache = net->view;
    const StreamState *state = &cache->state;
    Stats stats = {.mode = o->route       ? "REGIONS"
                           : o->beam_test ? "BEAM TEST"
                                          : "STREAM",
                   .demo = o->demo};
    Traffic traffic = {0};
    uint64_t start = SDL_GetTicksNS(), steps = 0, draw = 0;
    uint64_t closing = 0, arrival = start, displayed = UINT64_MAX;
    bool quit = false;
    while (!quit && !net->ending && (!o->ticks || state->frame.tick < o->ticks)) {
        uint64_t previous_tick = state->frame.tick;
        int previous_slot = net->slot;
        if (view)
            net->widths[0] = view_width(view);
        if (!net_pump(net, NULL)) {
            if (!l || !l->notice || o->headless)
                return false;
            l->returning = true;
            break;
        }
        if (l && !lobby_active(l))
            break;
        if (l && generation != l->generation[l->slot]) {
            generation = l->generation[l->slot];
            uint32_t sent = pending->sent;
            player = (LocalPlayer){.sent = l->accepted, .accepted = l->accepted};
            pending->sent = pending->discarded = sent;
            game_play_discard_requests(net->game);
            net->request_views = 0;
            log_write(LOG_INFO, "Lobby role changed to %s",
                      l->roles[l->slot] == PLAYER ? "player" : "spectator");
        }
        if (!game_menu_notify(net->game))
            return false;
        bool spectator = l && l->roles[l->slot] == SPECTATOR;
        if (l) {
            net->game->submit = spectator ? NULL : client_input;
            net->game->controller = &player;
        }
        uint64_t now = SDL_GetTicksNS();
        if (previous_tick != state->frame.tick || previous_slot != net->slot)
            arrival = now;
        quit = interrupted && !closing;
        if (!quit && !net->slot && now - start > 10 * SDL_NS_PER_SECOND) {
            log_write(LOG_ERROR, "Stream connection timed out on UDP %u.", o->port);
            if (!l || o->headless)
                return false;
            l->notice = "Stream timed out";
            l->returning = true;
            break;
        }
        if (state->accepted > player.accepted)
            player.accepted = state->accepted;
        bool finished = net->ending || (o->ticks && state->frame.tick >= o->ticks);
        bool can_edit = !spectator && !net->script && net->slot && !closing && !finished;
        GameLocal local = {.game = net->game,
                           .manifest = &cache->manifest,
                           .queue = &player,
                           .press = can_edit ? queue_action : NULL,
                           .pending = player.sent - player.accepted,
                           .slot = net->slot,
                           .flying = stream_viewer(state, net->slot).player.flying};
        if (view && !view_poll(view, local, &quit))
            return false;
        if (l && l->returning)
            break;
        if (!net->slot && console_pending(net->game))
            console_run(net->game); // No view context while connecting.
        bool requests = game_play_pending(net->game) || net->request_views;
        bool draining = player.accepted < player.sent || requests;
        if (quit && !closing && draining) {
            closing = SDL_GetTicks() + CLOSE_TIMEOUT_MS;
            quit = false;
        }
        if (closing && (!draining || SDL_GetTicks() >= closing))
            quit = true;
        if (quit && requests)
            log_write(LOG_WARN, "Leaving before the host confirmed local messages.");
        uint64_t target = (now - start) * HZ / SDL_NS_PER_SECOND;
        if (!spectator && !net->script && !finished && !quit && net->slot && target > steps) {
            steps = target;
            if (closing)
                local.press = NULL;
            if (!sample(NULL, net, &local, steps, o->demo))
                return false;
        }
        if (view && (target >= draw || finished)) {
            stats.debug_render = net->slot && overlay(net->game);
            if (net->slot && (net->game->frame_metrics || stats.debug_render))
                stats.rtt = net_rtt(net);
            if (net->slot && net->game->frame_metrics)
                sample_traffic(&stats, &traffic, net->received, now);
            else
                traffic.since = 0;
            stats.view_seed = net->view_seed;
            const StreamView *picture = stream_display(cache, finished ? UINT64_MAX : displayed);
            stats.widths = picture->state.widths;
            stats.slot = net->slot && net->script ? -1 : net->slot;
            stats.focus = net->script && !o->beam_test ? -1 : net->slot;
            stats.verified = state->frame.tick;
            stats.local_tick = target;
            stats.waiting = closing || now - arrival > SDL_NS_PER_SECOND / 5;
            if (finished)
                pending->sent = state->sample;
            stats.unconfirmed = stream_unconfirmed(pending, state->sample);
            stats.camera = picture->state.camera;
            if (!view_stream(view, picture, pending, &stats))
                return false;
            if (net->slot)
                displayed = picture->state.frame.tick;
            draw = target + 1;
        }
        SDL_Delay(1);
    }
    if (player.accepted < player.sent)
        log_write(LOG_WARN, "Session ended with %u unconfirmed edits.",
                  player.sent - player.accepted);
    log_write(LOG_INFO, "tick=%" PRIu64 " stream rx=%" PRIu64 " tx=%" PRIu64 " actions=%u",
              state->frame.tick, net->received, net->bytes, player.accepted);
    return true;
}

// A local callback can change the host's role while submitting an action.
// Keep the last sealed action number and retire everything still queued.
static void sync_host_controls(Game *game, Net *net, Session *s, LocalPlayer *player) {
    Lobby *l = game->lobby;
    if (!l || net->generation[0] == l->generation[0])
        return;
    net->generation[0] = l->generation[0];
    player->sent = player->accepted;
    s->controls[0] = (Control){.accepted = player->accepted};
    game_play_discard_requests(game);
}

static bool loop(const Options *o, Game *game, Session *s, Net *net, View *view, FILE *file,
                 Costs *costs) {
    LocalPlayer player = {0};
    Traffic traffic = {0};
    uint64_t start = SDL_GetTicksNS(), draw = 0, steps = 0;
    uint64_t closing = 0;
    bool script = o->beam_test || s->regions;
    Stats stats = {.host = s,
                   .view_seed = s->world.seeds.view,
                   .demo = o->demo,
                   .hash_state = s->world.hash_state,
                   .mode = s->regions  ? "REGIONS"
                           : script    ? "BEAM TEST"
                           : o->replay ? "REPLAY"
                           : o->port   ? "HOST"
                                       : "SOLO"};
    // As in the replay header, only the beam scene starts with a solver.
    // Ordinary rooms can acquire one later as props load or players place them.
    const char *scene = s->world.rigid ? "beam" : "room";
    RigidProfile profile = {0};
    uint64_t ejected = 0, landed = 0, spills = 0, trace = 0;
    bool quit = false, fast = o->headless && !o->port;
    Lobby *l = game->lobby;
    bool waiting = (o->beam || s->regions) && o->port;
    while (!quit && (!o->ticks || s->verified < o->ticks)) {
        quit = interrupted && !closing;
        if (l && l->returning)
            break;
        if (l && l->link == HOSTING)
            discovery_poll(l, SDL_GetTicks());
        sync_host_controls(game, net, s, &player);
        bool can_edit =
            !waiting && !script && !closing && !o->replay && (!l || l->roles[0] == PLAYER);
        GameLocal local = {.game = game,
                           .queue = &player,
                           .press = can_edit ? queue_action : NULL,
                           .pending = player.sent - player.accepted,
                           .slot = can_edit ? 0 : -1,
                           .flying = s->world.players[0].flying};
        if (view && !view_poll(view, local, &quit))
            return false;
        if (view)
            net->widths[0] = view_width(view);
        if (console_pending(game)) {
            // The recording header fixes whether the session has script state.
            // Without a gameplay step, keep the local VM and window APIs usable.
            if (waiting || s->regions || (!s->script && file))
                console_run(game);
            else if (!s->script)
                game_play_attach(game, s);
        }
        // Input and quit can arrive in the same poll. Seal queued actions first.
        if (quit && !closing && (player.accepted < player.sent || game_play_pending(game))) {
            closing = SDL_GetTicks() + CLOSE_TIMEOUT_MS;
            quit = false;
        }
        if (closing)
            local.press = NULL;
        if (net->host && !net_pump(net, s))
            return false;
        if (!game_menu_notify(game))
            return false;
        // A lobby callback may revoke controls after receiving this batch of
        // input. Apply that decision before sealing even the first due tick.
        if (l && net->host && (l->dirty || l->kicks) && !net_sync(net, s))
            return false;
        if (l && l->returning)
            break;
        uint64_t now = SDL_GetTicksNS();
        if (waiting) {
            int viewers = 0;
            for (int i = 1; i < PLAYERS; ++i)
                viewers += net->streams[i] != NULL;
            waiting = viewers < (s->regions ? PLAYERS - 1 : 1);
            if (!waiting) {
                start = now;
                draw = 0;
            }
        }
        uint64_t target = fast ? UINT64_MAX : (now - start) * HZ / SDL_NS_PER_SECOND;
        for (int i = 0; i < 8 && !quit && !waiting; ++i) {
            if (l && l->returning)
                break;
            if (steps >= target || (o->ticks && s->verified >= o->ticks))
                break;
            bool timing = costs || (view && (game->frame_metrics || overlay(game)));
            uint64_t begin = timing || (i && !fast) ? SDL_GetTicksNS() : 0;
            // A burst of expensive liquid impacts can leave several ticks due.
            // Service input, packets and drawing between slow ticks. The next
            // iteration resumes at the same fixed step without dropping work.
            if (i && !fast && begin - now >= SDL_NS_PER_SECOND / HZ)
                break;
            ++steps;
            if (o->replay) {
                if (!session_load(s, file, &quit)) {
                    log_write(LOG_ERROR, "%s: invalid or incomplete replay after tick %" PRIu64,
                              o->replay, s->verified);
                    return false;
                }
            } else {
                if (l) {
                    sync_host_controls(game, net, s, &player);
                    bool playing = l->roles[0] == PLAYER && !closing;
                    local.press = playing ? queue_action : NULL;
                    local.slot = playing ? 0 : -1;
                }
                if (!(s->regions ? regions_demo(s)
                      : script   ? session_beam_demo(s)
                                 : sample(s, net, &local, steps, o->demo)))
                    return false;
                sync_host_controls(game, net, s, &player);
                if (!(o->record ? session_record(s, file) : session_seal(s))) {
                    if (o->record && ferror(file))
                        log_write(LOG_ERROR, "%s: %s", o->record, strerror(errno));
                    return false;
                }
                if (!script)
                    player.accepted = s->controls[0].accepted;
                if (net->host) {
                    if (l && !net_sync(net, s))
                        return false;
                    net_broadcast(net, s);
                }
            }
            if (s->world.rigid && !quit) {
                rigid_accumulate(&s->world, &profile);
                Transfers a = s->world.transfers;
                ejected += a.ejected;
                landed += a.landed;
                spills += a.spills;
                if (stats.hash_state)
                    trace = sim_mix(trace, s->world.digest);
            }
            if (timing) {
                uint64_t elapsed = SDL_GetTicksNS() - begin;
                stats.step_us = elapsed / 1000;
                if (costs && !quit)
                    measure(costs, elapsed, regions_stats(s));
            } else
                stats.step_us = 0;
            if (closing && player.accepted == player.sent)
                quit = true;
        }
        if (closing && SDL_GetTicks() >= closing)
            quit = true;
        bool finished = quit || (o->ticks && s->verified >= o->ticks);
        uint64_t ready = SDL_GetTicksNS();
        // Draw on the tick schedule. Starting a new interval after each
        // redraw would accumulate scheduling delays and skip regular ticks.
        if (view && (target >= draw || finished)) {
            stats.widths = net->widths;
            stats.slot = waiting || script || o->replay ? -1 : 0;
            stats.verified = s->verified;
            if (s->regions) {
                RegionStats regions = regions_stats(s);
                stats.frozen = regions.frozen;
                stats.footprint = regions.tiles;
            }
            stats.waiting = waiting || closing;
            // Show the result of the local controls sealed just above.
            stats.debug_render = overlay(game);
            bool latest = stats.slot == 0 || finished || stats.debug_render;
            const Snapshot *displayed = session_view(s, latest ? UINT64_MAX : s->verified);
            stats.focus = s->regions ? -1 : session_focus(displayed, stats.slot);
            if (!s->regions) {
                if (!game_local_characters(game, stats.slot, session_spawned(displayed)))
                    return false;
                stats.camera = game->camera;
                displayed = frontier_camera(s, displayed, stats.camera);
            }
            // on_characters can request metrics for this very frame.
            if (game->frame_metrics) {
                if (net->host) {
                    stats.rtt = net_rtt(net);
                    sample_traffic(&stats, &traffic, net->bytes, ready);
                }
                stats.digest = s->world.digest;
            } else
                traffic.since = 0;
            if (!view_draw(view, displayed, &stats))
                return false;
            draw = target + 1;
        }
        if (!fast && ready - now < SDL_NS_PER_SECOND / HZ)
            SDL_Delay(1);
    }
    if (player.accepted < player.sent)
        log_write(LOG_WARN, "Session ended with %u unconfirmed edits.",
                  player.sent - player.accepted);
    if (o->record && !session_finish(file)) {
        log_write(LOG_ERROR, "%s: %s", o->record, strerror(errno));
        return false;
    }
    // A tick limit closes the session, even in a lobby. Send a final view
    // in case normal pacing or the loss test skipped that tick.
    if (net->host && (!l || (o->ticks && s->verified == o->ticks))) {
        if (!net_finish(net, s))
            return false;
        uint64_t deadline = SDL_GetTicks() + CLOSE_TIMEOUT_MS;
        while (net->host->connectedPeers && SDL_GetTicks() < deadline) {
            if (!net_pump(net, s))
                return false;
            SDL_Delay(1);
        }
    }
    if (s->world.rigid) {
        char trace_field[sizeof " trace=" + 16] = "";
        if (stats.hash_state)
            snprintf(trace_field, sizeof trace_field, " trace=%016" PRIx64, trace);
        log_write(LOG_INFO,
                  "%s%s ejected=%" PRIu64 " landed=%" PRIu64 " spills=%" PRIu64 " builds=%" PRIu64
                  " collider_ms=%.3f solver_ms=%.3f",
                  scene, trace_field, ejected, landed, spills, profile.builds, profile.build_ms,
                  profile.step_ms);
    }
    if (costs && costs->count) {
        log_write(LOG_INFO,
                  "grace_room_ticks=%" PRIu64 " grace_us=%" PRIu64 " crossings=%" PRIu64
                  " loaded=%" PRIu64 " stored=%" PRIu64 " sleeping_tiles=%" PRIu64,
                  costs->abandoned, costs->grace_ns / 1000, costs->crossings, costs->loaded,
                  costs->stored, costs->sleeping);
        log_write(LOG_INFO,
                  "regions ticks=%" PRIu64 " mean_us=%" PRIu64
                  " p50_us=%u p95_us=%u p99_us=%u max_us=%" PRIu64 " changed=%" PRIu64
                  " tested=%" PRIu64 " colliders=%" PRIu64 " ejected=%" PRIu64 " landed=%" PRIu64
                  " spills=%" PRIu64,
                  costs->count, costs->total / costs->count, percentile(costs, 50),
                  percentile(costs, 95), percentile(costs, 99), costs->max, costs->changed,
                  costs->tested, costs->colliders, costs->ejected, costs->landed, costs->spills);
    }
    char digest_field[sizeof " digest=" + 16] = "";
    if (stats.hash_state)
        snprintf(digest_field, sizeof digest_field, " digest=%016" PRIx64, s->world.digest);
    log_write(LOG_INFO, "tick=%" PRIu64 "%s dropped=%" PRIu64 " tx=%" PRIu64 " actions=%u",
              s->verified, digest_field, net->dropped, net->bytes, player.accepted);
    return true;
}

// Replays initialize the session from their header.
// For a new game, wait until the viewer is ready before creating the recording.
static bool open_recording(Session *s, FILE **file, const char *path, bool write, Game *game) {
    *file = g_fopen(path, write ? "wb" : "rb");
    if (*file && !write) {
        uint64_t seed;
        if (!session_read_seed(*file, &seed) || !game_start_world(game, seed)) {
            log_write(LOG_ERROR, "Cannot initialize replay %s", path);
            return false;
        }
        s->world.textures = game->textures;
    }
    if (*file && session_header(s, *file, write))
        return true;
    if (!*file || ferror(*file))
        log_write(LOG_ERROR, "%s: %s", path, strerror(errno));
    else
        log_write(LOG_ERROR, "%s: invalid or incompatible recording header", path);
    return false;
}

static void usage(void) {
    fputs(
        "Usage: pixelfall              Open the game launcher\n"
        "       pixelfall list\n"
        "       pixelfall lookup ID\n"
        "       pixelfall --licenses   Print the embedded font license\n"
        "       pixelfall run GAME [--solo | --local | --host PORT | --join IPv4 PORT | --replay "
        "FILE]\n"
        "  [--record FILE] [--beam] [--demo | --beam-test] [--headless] [--ticks N] [--loss-test]\n"
        "  [--direct] [--seed N] [--workers N] [--debug] [--log-level LEVEL]\n"
        "\nGAME is a game ID or a path to a directory containing init.lua.\n"
        "list shows directory IDs with optional names and descriptions from game.json.\n"
        "Use PIXELFALL_PATH for extra absolute catalogue paths separated by semicolons.\n"
        "The last catalogue containing an ID wins.\n"
        "\nGames opt into menu and coop independently in game.json.\n"
        "Menu games start offline. Use --host or --join to open a shared lobby.\n"
        "Direct games start independently unless you select a network mode.\n\n"
        "  --local      Host or join on loopback UDP 24680 (PIXELFALL_PORT).\n"
        "               Requires --direct for games with a menu.\n"
        "  --broadcast IPv4 PORT  LAN discovery destination (default 255.255.255.255 24681).\n"
        "  --lobby-name NAME      Advertised name (default computer hostname).\n"
        "  --no-advertise         Start with LAN host announcements disabled.\n"
        "  --direct     Skip the menu for games that can run init.lua independently.\n"
        "               Required for recordings, replays and scripted scenes in menu games.\n"
        "  --seed N     Start a new game with an unsigned 64-bit decimal seed (overrides "
        "init.lua).\n"
        "               Joins and replays use the host or recording seed.\n"
        "  --workers N  Use 1-8 host threads including the main thread (default up to 5).\n"
        "  --debug      Set the local Lua game.debug flag.\n"
        "  --log-level  Set minimum severity (debug, info, warn, error, off).\n"
        "               Overrides PIXELFALL_LOG_LEVEL (default info).\n"
        "  --slow-chunks  Simulate 3-4 second tile loads when hosting or playing solo.\n"
        "  --solo       Play an independent room.\n"
        "  --beam       Start with a beam over the tank. Network hosts wait for a peer.\n"
        "  --demo       Request the game's automatic controls.\n"
        "  --beam-test  Run the read-only two-player beam script. Includes --beam.\n"
        "  --record     Save the solo or host session. --replay plays it read-only.\n"
        "  --headless   Skip the window. --ticks N stops at tick N.\n"
        "  --regions shared|split|travel  Five scripted players. Hosts wait for four peers.\n"
        "  --delay-load  Stall the travel simulation for 100 ms on its first cold load.\n"
        "  --loss-test  Skip selected host views to exercise coalescing.\n"
        "\nF8 toggles the Lua console. The game defines the other controls.\n",
        stdout);
}

typedef enum { PLAY_FAILED, PLAY_EXIT, PLAY_MENU } PlayResult;

static PlayResult play(Options options, const char *directory, View **view, Net *net, Lobby *l) {
    Session *s = NULL;
    bool ok = false;

    FILE *file = NULL;
    Game game = {.lobby = l, .debug = options.debug, .interactive = !options.headless};
    Costs *costs = NULL;
    NetScript script = options.beam_test         ? BEAM_SCRIPT
                       : options.route == SHARED ? SHARED_SCRIPT
                       : options.route == SPLIT  ? SPLIT_SCRIPT
                       : options.route == TRAVEL ? TRAVEL_SCRIPT
                                                 : INTERACTIVE;
    if (!l && options.port && !net_open(net, options.ip, options.port, options.local_share)) {
        log_write(LOG_ERROR, "Cannot open ENet on port %u", options.port);
        goto done;
    }
    if (!game_load(directory, net->server ? GAME_CLIENT : GAME_HOST, &game))
        goto done;
    if (!options.seeded && game.seeded) {
        options.seed = game.seed;
        options.seeded = true;
    }
    if (!options.seeded && !options.ip && !options.replay) {
        if (!seed_random(&options.seed)) {
            log_write(LOG_ERROR, "Cannot choose a game seed");
            goto done;
        }
    }
    net->join_limit = options.ticks;
    if (l) {
        l->changed = true;
        if (!game_menu_notify(&game))
            goto done;
    }
    if (options.port && !net_start(net, &game, options.loss, script)) {
        log_write(LOG_ERROR, "Cannot start network session");
        goto done;
    }
    if (net->server) {
        if (!options.headless && !view_start(view, &game))
            goto done;
        log_write(LOG_INFO, "Joining %s on UDP %u", options.ip ? options.ip : "127.0.0.1",
                  options.port);
        ok = stream_client(&options, net, *view);
        game.submit = NULL;
        game.controller = NULL;
        if (ok && (!l || net->ending || lobby_active(l)))
            net_leave(net, CLOSE_TIMEOUT_MS);
        if (ok && l && net->ending && !options.headless && !options.ticks) {
            l->notice = "Host ended the session";
            l->returning = true;
        }
        goto done;
    }
    s = calloc(1, sizeof *s);
    if (!s) {
        log_write(LOG_ERROR, "Cannot allocate session: %s", strerror(errno));
        goto done;
    }
    // Region streams rasterize each viewer's crop separately.
    bool headless = options.headless && (!options.port || options.route);
    LoadMode mode = options.slow_chunks ? SLOW_CHUNKS : ON_DEMAND;
    bool hash_state = options.record || options.beam_test;
    if (options.replay) {
        s->headless = headless;
        if (!open_recording(s, &file, options.replay, false, &game))
            goto done;
    } else {
        if (!game_start_world(&game, options.seed) ||
            !session_init_assets(s, options.seed, headless, mode, hash_state, game.textures)) {
            log_write(LOG_ERROR, "Cannot initialize world");
            goto done;
        }
    }
    s->workers = workers_open(options.workers);
    if (options.workers > 1 && !s->workers) {
        log_write(LOG_ERROR, "Cannot start %u host threads", options.workers);
        goto done;
    }
    log_write(LOG_DEBUG, "Host workers=%u", workers_count(s->workers));
    game_play_attach(&game, s);
    if (options.route && (!regions_open(s, options.route) || !(costs = calloc(1, sizeof *costs))))
        goto done;
    if (costs) {
        costs->delay_load = options.delay_load;
        regions_configure(s, false, observe, costs);
    }
    if (options.beam && !session_beam(s)) {
        log_write(LOG_ERROR, "Cannot initialize beam scene");
        goto done;
    }
    if (!options.route && !options.replay && !options.beam_test && !frontier_open(s))
        goto done;
    log_write(LOG_INFO, "Game seed=%" PRIu64, s->world.seeds.game);
    if (!options.headless && !view_start(view, &game))
        goto done;
    if (options.record && !open_recording(s, &file, options.record, true, &game))
        goto done;
    if (options.port) {
        log_write(LOG_INFO, "Listening on UDP %u", options.port);
        if (options.beam)
            log_write(LOG_INFO, "Waiting for a peer%s",
                      options.beam_test ? " using --beam-test" : "");
    }
    ok = loop(&options, &game, s, net, *view, file, costs);
done:
    if (!game_play_stop(&game))
        ok = false;
    if (file && fclose(file)) {
        log_write(LOG_ERROR, "%s: %s", options.record ? options.record : options.replay,
                  strerror(errno));
        ok = false;
    }
    uint64_t tick = s ? s->world.tick : net->view ? net->view->state.frame.tick : 0;
    if (!ok)
        log_write(LOG_ERROR, "Session failed at tick %" PRIu64, tick);
    if (*view)
        view_detach(*view);
    if (net->host)
        net_reset(net);
    free(costs);
    if (s) {
        session_close(s);
        free(s);
    }
    game_close(&game);
    if (!ok)
        return PLAY_FAILED;
    // The process limit wins even when the final callback requested another round.
    if (interrupted || (options.ticks && tick == options.ticks) || !l || lobby_active(l))
        return PLAY_EXIT;
    return PLAY_MENU;
}

static void disconnect_lobby(Net *net, Lobby *l, const char *notice) {
    if (net->host)
        net_close(net);
    discovery_close(&l->discovery);
    lobby_reset(l, notice);
}

static void connect_lobby(Net *net, Game *game) {
    Lobby *l = game->lobby;
    discovery_close(&l->discovery);
    bool join = l->command == CONNECT;
    l->command = NO_COMMAND;
    if (!net_open_lobby(net, game, join ? l->address : NULL, l->port)) {
        log_write(LOG_WARN, "Cannot open lobby on UDP %u", l->port);
        lobby_reset(l, "Cannot open network");
        return;
    }
    l->notice = NULL;
    l->slot = join ? -1 : 0;
    l->link = join ? CONNECTING : HOSTING;
    if (join)
        l->roles[0] = ABSENT;
    lobby_changed(l);
    log_write(LOG_INFO, join ? "Joining lobby on UDP %u" : "Hosting lobby on UDP %u", l->port);
}

static bool show_menu(const Options *o, const char *directory, View **view, Net *net, Lobby *l,
                      Game *game) {
    *game = (Game){.interactive = !o->headless, .debug = o->debug, .lobby = l, .in_menu = true};
    if (l->command)
        connect_lobby(net, game);
    if (net->host)
        net->game = game;
    bool ok = false, quit = false;
    l->changed = l->redraw = true;
    uint64_t since = SDL_GetTicks();
    log_write(LOG_INFO, "Menu opened: %s", l->name);
    if (o->headless && l->notice)
        goto done;
    if (!game_load(directory, GAME_HOST, game) || (game->interactive && !view_start(view, game)))
        goto done;
    while (!quit && !interrupted && !lobby_active(l)) {
        if (l->command == LOBBY_LEAVE)
            disconnect_lobby(net, l, NULL);
        else if (l->command) {
            connect_lobby(net, game);
            since = SDL_GetTicks();
        }
        discovery_poll(l, SDL_GetTicks());
        if (net->host &&
            (!net_pump(net, NULL) || (l->link == CONNECTING && SDL_GetTicks() - since > 10000))) {
            if (!net->server)
                goto done;
            disconnect_lobby(net, l, l->notice ? l->notice : "Connection lost");
            if (o->headless)
                goto done;
        }
        if (lobby_active(l))
            break;
        if (!game_menu_notify(game))
            goto done;
        if (*view && !lobby_active(l)) {
            if (!view_poll(*view, (GameLocal){.game = game, .slot = -1}, &quit))
                goto done;
            if (console_pending(game))
                console_run(game);
            if (!quit && !lobby_active(l) && !view_menu(*view))
                goto done;
        }
        SDL_Delay(5);
    }
    if (quit || interrupted)
        l->returning = true;
    // The first gameplay pump publishes admission together with the host's
    // initial on_change data. A client must not enter with a partial roster.
    ok = true;
done:
    if (*view)
        view_detach(*view);
    net->game = NULL;
    game_close(game);
    return ok;
}

static bool menu_session(Options o, const char *directory, View **view, Net *net,
                         CatalogueLaunch launch, Lobby *l) {
    if (o.record || o.replay || o.route || o.beam) {
        log_write(LOG_ERROR, "Recordings, replays and benchmark scenes require --direct.");
        return false;
    }
    l->coop = launch.coop && !o.solo;
    l->seed = o.seed;
    l->port = o.port ? o.port : 24680;
    if (!o.seeded && !seed_random(&l->seed))
        return false;
    strcpy(l->name, *launch.name ? launch.name : "Pixelfall");
    strcpy(l->modes[0], "default");
    lobby_reset(l, NULL);
    if (o.ip && !lobby_valid_address(o.ip)) {
        log_write(LOG_ERROR, "Expected an IPv4 address for --join");
        return false;
    }
    strcpy(l->address, o.ip ? o.ip : "127.0.0.1");
    if (o.port)
        l->command = o.ip ? CONNECT : LISTEN;
    for (;;) {
        Game menu;
        if (!show_menu(&o, directory, view, net, l, &menu))
            return false;
        if (!lobby_active(l))
            return true;
        if (l->link == OFFLINE)
            discovery_close(&l->discovery);
        // A disconnect or failed connection belongs to the menu that showed it.
        l->notice = NULL;
        o.seeded = true;
        o.seed = l->seed;
        o.port = net->host ? l->port : 0;
        o.ip = net->server ? l->address : NULL;
        PlayResult result = play(o, directory, view, net, l);
        if (result != PLAY_MENU)
            return result == PLAY_EXIT;
        if (net->server) {
            if (l->returning) {
                disconnect_lobby(net, l, l->notice);
                if (o.headless)
                    return true;
            }
        } else {
            lobby_end(l);
            if (net->host && !net_sync(net, NULL))
                return false;
        }
    }
}

// Borrow the launcher view, if present, and detach the game before returning.
static int run(Options options, const char *directory, View *view) {
    log_write(LOG_DEBUG,
              "Session settings: headless=%d tick_limit=%" PRIu64 " port=%u local_share=%d",
              options.headless, options.ticks, options.port, options.local_share);
    bool from_launcher = view != NULL;
#ifdef _WIN32
    void (*previous)(int) = signal(SIGINT, interrupt);
    if (previous == SIG_ERR) {
#else
    struct sigaction action = {.sa_handler = interrupt, .sa_flags = SA_RESTART}, previous;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, &previous) < 0) {
#endif
        log_write(LOG_ERROR, "Cannot handle Ctrl+C: %s", strerror(errno));
        return EXIT_FAILURE;
    }
    CatalogueLaunch config = catalogue_launch(directory);
    Net net = {0};
    Lobby lobby = {0};
    bool ok = false;
    if (!config.coop && (options.port || options.local_share)) {
        log_write(LOG_ERROR, "Networking requires coop in game.json");
    } else if (config.menu && !options.direct && options.local_share) {
        log_write(LOG_ERROR, "--local requires --direct for games with a menu");
    } else if (config.menu && !options.direct) {
        discovery_init(&lobby.discovery, options.broadcast ? options.broadcast : "255.255.255.255",
                       options.broadcast_port ? options.broadcast_port : 24681, options.lobby_name);
        lobby.discovery.advertise = !options.no_advertise;
        ok = menu_session(options, directory, &view, &net, config, &lobby);
        discovery_close(&lobby.discovery);
    } else {
        if (options.local_share) {
            const char *port = getenv("PIXELFALL_PORT");
            options.port = port ? number(port, 65535) : 24680;
            if (!options.port) {
                log_write(LOG_ERROR, "PIXELFALL_PORT must be between 1 and 65535");
                goto done;
            }
        }
        ok = play(options, directory, &view, &net, NULL) == PLAY_EXIT;
    }
done:
    if (!from_launcher && view)
        view_close(view);
    if (net.host)
        net_close(&net);
#ifdef _WIN32
    if (signal(SIGINT, previous) == SIG_ERR) {
#else
    if (sigaction(SIGINT, &previous, NULL) < 0) {
#endif
        log_write(LOG_ERROR, "Cannot restore Ctrl+C handler: %s", strerror(errno));
        ok = false;
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

static int launch(Options options, const Catalogue *catalogue) {
    SDL_Renderer *renderer;
    View *view = view_open_launcher(&renderer);
    if (!view)
        return EXIT_FAILURE;
    const CatalogueGame *game = NULL;
    int result = EXIT_SUCCESS;
    while (result == EXIT_SUCCESS && !interrupted) {
        if (!launcher_select(renderer, catalogue, &game)) {
            result = EXIT_FAILURE;
            break;
        }
        if (!game)
            break;
        log_write(LOG_INFO, "Launching game: %s", game->name);
        result = run(options, game->path, view);
    }
    view_close(view);
    return result;
}

static unsigned listing_columns(void) {
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
        return 0;
    return info.srWindow.Right - info.srWindow.Left + 1;
#else
    if (!isatty(STDOUT_FILENO))
        return 0;
    struct winsize size;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col)
        return size.ws_col;
    return 80;
#endif
}

static int application(int argc, char **argv) {
    Options options = {0};
    const char *error = parse(&options, argc, argv);
    if (options.help) {
        usage();
        return EXIT_SUCCESS;
    }
    if (options.command == LICENSES) {
        static const unsigned char license[] = {
#include "../build/embedded/launcher/OFL.txt.inc"
        };
        return fwrite(license, 1, sizeof license, stdout) == sizeof license && fflush(stdout) == 0
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    }
    if (!log_set_level(options.log_level ? options.log_level : getenv("PIXELFALL_LOG_LEVEL"))) {
        log_write(LOG_ERROR, "Log level must be debug, info, warn, error or off.");
        return EXIT_FAILURE;
    }
    if (error) {
        log_write(LOG_ERROR, "%s", error);
        return EXIT_FAILURE;
    }
    if (options.command == RUN && catalogue_is_path(options.game))
        return run(options, options.game, NULL);

    Catalogue catalogue = {0};
    const char *base = SDL_GetBasePath();
    if (!base && log_enabled(LOG_WARN))
        fprintf(stderr, "Cannot locate executable directory: %s\n", SDL_GetError());
    if (!catalogue_list(&catalogue, base)) {
        fprintf(stderr, "Cannot allocate game catalogue\n");
        return EXIT_FAILURE;
    }
    int result = EXIT_SUCCESS;
    if ((options.command == LIST || options.command == LAUNCH) && !catalogue_describe(&catalogue)) {
        fprintf(stderr, "Cannot allocate game metadata\n");
        result = EXIT_FAILURE;
    } else if (options.command == LAUNCH) {
        result = launch(options, &catalogue);
    } else if (options.command == LIST) {
        unsigned columns = listing_columns();
        for (size_t i = 0; i < catalogue.count; ++i) {
            if (!catalogue_print_game(&catalogue.games[i], stdout, columns)) {
                fprintf(stderr, "Cannot print game catalogue\n");
                result = EXIT_FAILURE;
                break;
            }
        }
    } else {
        const char *path = catalogue_lookup(&catalogue, options.game);
        if (!path) {
            fprintf(stderr, "Game not found: %s\n", options.game);
            result = EXIT_FAILURE;
        } else if (options.command == LOOKUP)
            puts(path);
        else
            result = run(options, path, NULL);
    }
    catalogue_close(&catalogue);
    return result;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    // The LAN browser runs before ENet opens its first transport.
    WSADATA data;
    int error = WSAStartup(MAKEWORD(2, 2), &data);
    if (error) {
        log_write(LOG_ERROR, "Cannot initialize Winsock: %d", error);
        return EXIT_FAILURE;
    }
#endif
    int result = application(argc, argv);
#ifdef _WIN32
    WSACleanup();
#endif
    return result;
}
