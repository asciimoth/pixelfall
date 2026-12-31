#include "session.h"
#include "checkpoint.h"
#include "frontier.h"
#include "log.h"
#include "player.h"
#include "regions.h"
#include "rigid.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

KickPose session_kick(KickPose previous, Input input, bool facing_left) {
    if (input.op == KICK)
        return (KickPose){KICK_POSE_TICKS, facing_left};
    if (previous.ticks_left <= 1)
        return (KickPose){0};
    --previous.ticks_left;
    return previous;
}

void session_capture(const World *w, Snapshot *v, const Snapshot *previous, TileSet *pending) {
    v->origin = w->origin;
    v->neighbor_count = 0;
    memset(v->remote, 0, sizeof v->remote);
    v->active_tiles = sim_active_tiles(w);
    v->loaded_tiles = (TileSet){0};
    for (int t = 0; t < TILES; ++t)
        if (!w->activity.wait[t])
            sim_mark(&v->loaded_tiles, t);
    v->active_cells = w->active;
    *pending = rigid_refresh(w, v->cells, &v->overlay, pending);
    v->frame.tick = w->tick;
    memcpy(v->frame.slots, w->previous, sizeof w->previous);
    for (int i = 0; i < PLAYERS; ++i) {
        v->grips[i] = rigid_grip(w, i);
        // Track the ride every host tick. The jump that ends it can be
        // hidden by cursor filtering or skipped when a peer falls behind.
        // A frontier grid may reuse its previous snapshot in place.
        bool riding = previous && (previous->supports[i].moving || previous->coasting[i]);
        const Player *p = &w->players[i];
        v->supports[i] = rigid_support(w, i);
        v->coasting[i] = riding && !v->supports[i].moving && p->spawned && !p->flying &&
                         !p->swimming && w->previous[i].op != JUMP &&
                         (!p->grounded || abs(p->vx) > PLAYER_SPEED);
        KickPose pose = previous ? previous->kicks[i] : (KickPose){0};
        v->kicks[i] = w->players[i].spawned
                          ? session_kick(pose, v->frame.slots[i], w->players[i].facing_left)
                          : (KickPose){0};
    }
    memcpy(v->players, w->players, sizeof v->players);
}

static void publish(Session *s, const Input slots[PLAYERS]) {
    uint64_t tick = s->world.tick;
    int slot = tick % (DELAY + 1);
    Snapshot *v = &s->views[slot];
    if (s->headless) {
        v->frame.tick = tick;
        for (int i = 0; i < PLAYERS; ++i)
            v->frame.slots[i] = slots[i].op == DESPAWN ? (Input){0} : slots[i];
    } else if (s->regions) {
        regions_draw(s, v, 0);
    } else {
        const Snapshot *previous = NULL;
        if (tick == s->start) {
            TileSet all = {0};
            sim_include(&all, (TileRect){0, 0, COLS, ROWS});
            for (int i = 0; i <= DELAY; ++i)
                s->pending[i] = all;
        } else {
            previous = &s->views[s->verified % (DELAY + 1)];
            // Each delayed view keeps its own stale tiles. Reuse never writes into
            // the other verified views.
            for (int i = 0; i <= DELAY; ++i)
                for (int j = 0; j < TILE_WORDS; ++j)
                    s->pending[i].words[j] |= s->world.redraw.words[j];
        }
        s->world.redraw = (TileSet){0};
        session_capture(&s->world, v, previous, &s->pending[slot]);
        if (s->frontier)
            frontier_publish(s, v);
    }
    s->verified = tick;
}

void session_start(Session *s) {
    s->start = s->world.tick;
    memset(s->controls, 0, sizeof s->controls);
    // A checkpoint of this view must carry the same stroke origins as the world.
    publish(s, s->world.previous);
}

void session_close(Session *s) {
    frontier_close(s);
    regions_close(s);
    workers_close(s->workers);
    s->workers = NULL;
    sim_close(&s->world);
}

bool session_init_room(Session *s, uint64_t seed, bool headless, LoadMode mode, bool hash_state) {
    return session_init_assets(s, seed, headless, mode, hash_state, NULL);
}

bool session_init_assets(Session *s, uint64_t seed, bool headless, LoadMode mode, bool hash_state,
                         const TextureCatalog *textures) {
    for (int i = 0; i <= DELAY; ++i)
        art_reset(&s->views[i].overlay.texel);
    s->headless = headless;
    s->workers = NULL;
    s->beam = false;
    s->frontier = NULL;
    s->regions = NULL;
    s->members = 1;
    s->script = NULL;
    s->script_commit = NULL;
    s->script_context = NULL;
    s->script_state = NULL;
    if (!sim_init_assets(&s->world, seed, mode, hash_state, textures))
        return false;
    session_start(s);
    return true;
}

bool session_init(Session *s, uint64_t seed) {
    return session_init_room(s, seed, false, ON_DEMAND, true);
}

bool session_init_headless(Session *s, uint64_t seed) {
    return session_init_room(s, seed, true, ON_DEMAND, true);
}

bool session_beam(Session *s) {
    World *w = &s->world;
    if (s->regions || w->tick || !rigid_open(w))
        return false;
    for (int y = SURFACE_Y + 71; y < SURFACE_Y + 84; ++y)
        for (int x = 465; x < 600; ++x)
            sim_write(w, x, y, w->mat->liquid);
    for (int y = SURFACE_Y + 38; y < SURFACE_Y + 44; ++y)
        for (int x = 480; x < 486; ++x) {
            sim_write(w, x, y, w->mat->solid);
            sim_write(w, x + 98, y, w->mat->solid);
        }
    if (!rigid_add(w, 480, SURFACE_Y + 28, 104, 10, 0, 0)) {
        rigid_close(w);
        return false;
    }
    s->beam = true;
    session_start(s);
    return true;
}

bool session_beam_demo(Session *s) {
    uint64_t tick = s->world.tick + 1;
    for (int slot = 0; slot < 2; ++slot) {
        Input in = {.radius = 4, .controls = MOVE_DOWN | HIDE_CURSOR};
        if (tick == 2)
            in = (Input){slot ? 380 : 260, SURFACE_Y + 127, CUT, 4, 1, MOVE_DOWN};
        if (!slot && tick == 75)
            in = (Input){507, SURFACE_Y + 33, IGNITE, 4, 2, MOVE_DOWN};
        if (!slot && tick == 80)
            in = (Input){536, SURFACE_Y + 31, CUT, 4, 3, MOVE_DOWN};
        if (tick == 92)
            in = (Input){slot ? 581 : 482, SURFACE_Y + 41, ERASE, 5, slot ? 2 : 4, MOVE_DOWN};
        if (!session_input(s, slot, in))
            return false;
    }
    return true;
}

const Snapshot *session_view(const Session *s, uint64_t estimate) {
    if (estimate < s->verified)
        estimate = s->verified;
    uint64_t target = estimate - s->start > DELAY ? estimate - DELAY : s->start;
    if (target > s->verified)
        target = s->verified;
    return &s->views[target % (DELAY + 1)];
}

Player session_project_player(PlayerLocation location, Origin origin) {
    Player p = location.player;
    int64_t x = ((int64_t)location.origin.x - origin.x) * SUBCELL + p.x;
    int64_t y = ((int64_t)location.origin.y - origin.y) * SUBCELL + p.y;
    if (!p.spawned || x < 0 || y < 0 || x > (ROOM_W - PLAYER_W) * SUBCELL ||
        y > (ROOM_H - PLAYER_H) * SUBCELL)
        return (Player){0};
    p.x = (int)x;
    p.y = (int)y;
    return p;
}

unsigned session_spawned(const Snapshot *view) {
    unsigned slots = 0;
    for (int i = 0; i < PLAYERS; ++i)
        if (view->players[i].spawned || view->remote[i].player.spawned)
            slots |= 1u << i;
    return slots;
}

Camera session_free_camera(Origin origin, Origin center) {
    int64_t x = (int64_t)center.x - origin.x, y = (int64_t)center.y - origin.y;
    int col = x < 0 ? 0 : x >= ROOM_W ? ROOM_W - 1 : (int)x;
    int row = y < 0 ? 0 : y >= ROOM_H ? ROOM_H - 1 : (int)y;
    return (Camera){col - VIEW_W / 2, row - VIEW_H / 2};
}

int session_focus(const Snapshot *view, int slot) {
    if (slot != -1)
        return slot;
    // Prefer a player with live controls. Lua can also place characters
    // in a recording without any input samples.
    int first = PLAYERS;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!view->players[i].spawned)
            continue;
        if (view->frame.slots[i].radius)
            return i;
        if (first == PLAYERS)
            first = i;
    }
    return first;
}

Camera session_camera(const Snapshot *view, int slot) {
    slot = session_focus(view, slot);
    return session_follow((unsigned)slot < PLAYERS ? &view->players[slot] : NULL);
}

Camera session_follow(const Player *p) {
    if (!p || !p->spawned)
        return (Camera){0, SURFACE_Y};
    return (Camera){p->x / SUBCELL + PLAYER_W / 2 - VIEW_W / 2,
                    p->y / SUBCELL + PLAYER_H / 2 - VIEW_H / 2};
}

MapPlayers session_local_players(const Player players[PLAYERS], Camera chart) {
    MapPlayers map = {0};
    for (int i = 0; i < PLAYERS; ++i) {
        if (!players[i].spawned)
            continue;
        map.slots |= 1u << i;
        map.centers[i] = (Origin){players[i].x / SUBCELL + PLAYER_W / 2 - chart.left,
                                  players[i].y / SUBCELL + PLAYER_H / 2 - chart.top};
    }
    return map;
}

void session_add_neighbor(Snapshot *host, const Snapshot *v) {
    MapPlayers map = session_local_players(v->players, (Camera){0});
    host->neighbors[host->neighbor_count++] = (MapLayer){v->origin, map};
}

MapPlayers session_map_players(const Snapshot *v, Camera chart) {
    MapPlayers map = session_local_players(v->players, chart);
    for (int i = 0; i < v->neighbor_count; ++i) {
        const MapLayer *layer = &v->neighbors[i];
        int64_t dx = (int64_t)layer->origin.x - v->origin.x - chart.left;
        int64_t dy = (int64_t)layer->origin.y - v->origin.y - chart.top;
        if (dx < -ROOM_W || dx > ROOM_W || dy < -ROOM_H || dy > ROOM_H)
            continue;
        for (int j = 0; j < PLAYERS; ++j) {
            if (!(layer->map.slots & (1u << j)))
                continue;
            map.slots |= 1u << j;
            map.centers[j] = (Origin){layer->map.centers[j].x + dx, layer->map.centers[j].y + dy};
        }
    }
    return map;
}

static bool valid_slot(const Session *s, Input input) {
    if (!(s->frontier ? frame_valid_slot(input) : frame_local_slot(input)))
        return false;
    if (frame_fills(input.op))
        return frame_material(input.op) <= s->world.mat->count;
    if (!frame_places_prop(input.op))
        return true;
    const PropDef *def = prop_placement(s->world.textures, input.op);
    return def && (!(input.controls & BACKGROUND_PROP) || def->allow_background);
}

bool session_input(Session *s, int slot, Input input) {
    if ((unsigned)slot >= PLAYERS || !input.radius || !valid_slot(s, input))
        return false;
    Control *c = &s->controls[slot];
    if (input.action) {
        if (input.action < c->accepted || input.action < c->latest.action)
            return true;
        // A retry carries fresh movement. Keep a live drag at its last target
        // without replaying the action or picking up a released piece.
        if (input.action == c->accepted) {
            input = frame_idle(input);
            if (c->latest.op == DRAG || c->latest.op == PAINT) {
                uint8_t controls = input.controls;
                input = c->latest;
                input.controls = controls;
            }
        } else if (input.action != c->accepted + 1)
            return false;
    } else if (!c->latest.action) {
        // An ordinary sample supersedes retries of the last accepted press.
        c->accepted_grab = false;
    }
    uint8_t movement = input.controls & MOVEMENT;
    c->steady = movement && movement == (c->latest.controls & MOVEMENT);
    if (c->latest.action) {
        // Preserve the original tap location until the host seals it.
        c->latest = frame_steer(c->latest, movement);
    } else {
        c->latest = input;
    }
    s->members |= 1u << slot;
    c->sampled = s->world.tick;
    return true;
}

bool session_grab(Session *s, int slot, Input grab, Origin target) {
    if (grab.op != GRAB ||
        (!s->frontier && ((unsigned)target.x >= ROOM_W || (unsigned)target.y >= ROOM_H)) ||
        !session_input(s, slot, grab))
        return false;
    Control *c = &s->controls[slot];
    if (c->latest.op == GRAB && c->latest.action == grab.action) {
        // Several samples can arrive before one seal. Keep the pickup point
        // intact and save the most recent target in case the next sample is lost.
        c->drag_target = target;
        c->has_target = true;
    } else if (c->latest.op == DRAG && c->accepted_grab && c->accepted == grab.action) {
        c->latest.x = target.x;
        c->latest.y = target.y;
    }
    return true;
}

void session_depart(Session *s, int slot) {
    const World *w = s->frontier ? frontier_world(s, slot) : &s->world;
    s->members &= ~(1u << slot);
    // Even spectators can have slot-specific script state. A replacement
    // must see a new join after the old member's leave has been sealed.
    bool observed = s->script_state && (s->script_state->members & (1u << slot));
    s->controls[slot] = (Control){.departing = w->players[slot].spawned || observed};
    if (s->script_state) {
        MessageQueue *queue = &s->script_state->incoming[slot];
        queue->count = queue->size = 0;
    }
}

TileSet session_zone_tiles(const Session *s, const World *w) {
    TileSet tiles = {0};
    if (!s->script_state)
        return tiles;
    const ActiveZones *zones = session_zones(s->script_state);
    int col = w->origin.x / TILE, row = w->origin.y / TILE;
    for (size_t i = 0; i < zones->count; ++i) {
        TileRect b = zones->items[i].bounds;
        sim_include(&tiles, (TileRect){b.left - col, b.top - row, b.right - col, b.bottom - row});
    }
    return tiles;
}

static bool simulate(Session *s, Frame *frame) {
    if (s->regions)
        return regions_step(s, frame, false);
    if (s->frontier)
        return frontier_step(s, frame);
    World *world = &s->world;
    CharacterEdit edits[PLAYERS] = {0};
    if (s->script && !s->script(s->script_context, s, &world, 1, NULL, frame, edits))
        return false;
    for (int i = 0; i < PLAYERS; ++i) {
        CharacterEdit edit = edits[i];
        if (!edit.place && (!edit.remove || !world->players[i].spawned))
            continue;
        Player player = edit.remove ? (Player){0} : world->players[i];
        sim_despawn(world, i);
        if (edit.place)
            sim_place_player(world, i, player, edit.position);
    }
    Footprint area = {.active = session_zone_tiles(s, world)};
    world->workers = s->workers;
    bool ok = sim_step_room(world, frame, false, &area);
    world->workers = NULL;
    return ok;
}

static bool advance(Session *s, Frame *frame) {
    bool ok = simulate(s, frame);
    ScriptState *state = s->script_state;
    if (state && state->pending_zones.items) {
        ActiveZones edits = state->pending_zones;
        state->pending_zones = (ActiveZones){0};
        if (ok) {
            free(state->zones.items);
            state->zones = edits.count ? edits : (ActiveZones){.serial = edits.serial};
        }
        if (!ok || !edits.count)
            free(edits.items);
    }
    if (ok && s->script_commit)
        s->script_commit(s->script_context);
    return ok;
}

enum { RECORD_BYTES = 1 + FRAME_BYTES + 8 };

// Verify game decisions that have not yet produced a visible edit.
static uint64_t record_digest(const Session *s) {
    uint64_t hash = s->world.digest;
    const ScriptState *state = s->script_state;
    if (!state)
        return hash;
    hash = sim_mix(hash, checkpoint_checksum(state->bytes, state->size));
    hash = sim_mix(hash, replica_digest(&state->replica));
    const MessageQueue *local = &state->incoming[0];
    if (local->size)
        hash = sim_mix(hash, checkpoint_checksum(local->data, local->size));
    for (int slot = 1; slot < PLAYERS; ++slot) {
        const MessageQueue *in = &state->incoming[slot];
        hash = sim_mix(hash, checkpoint_checksum(in->data, in->size));
        const Messages *out = &state->outgoing[slot];
        hash = sim_mix(hash, checkpoint_checksum(out->data, out->size));
    }
    hash = sim_mix(hash, state->members);
    hash = sim_mix(hash, state->timers.serial);
    hash = sim_mix(hash, state->timers.count);
    hash = sim_mix(hash, state->zones.serial);
    hash = sim_mix(hash, state->zones.count);
    for (size_t i = 0; i < state->zones.count; ++i) {
        ActiveZone z = state->zones.items[i];
        hash = sim_mix(hash, z.id);
        hash = sim_mix(hash, z.bounds.left);
        hash = sim_mix(hash, z.bounds.top);
        hash = sim_mix(hash, z.bounds.right);
        hash = sim_mix(hash, z.bounds.bottom);
    }
    hash = sim_mix(hash, state->events.count);
    for (size_t i = 0; i < state->events.count; ++i) {
        RigidEvent e = state->events.items[i];
        hash = sim_mix(sim_mix(hash, e.instance), 2 * e.fragments + e.exploded);
    }
    return hash;
}

void session_clear_output(ScriptState *state) {
    for (int i = 1; i < PLAYERS; ++i)
        state->outgoing[i].count = state->outgoing[i].size = 0;
}

static void clear_requests(ScriptState *state) {
    if (state)
        for (int i = 0; i < PLAYERS; ++i)
            state->incoming[i].size = state->incoming[i].count = 0;
}

// One bit per sender slot with requests, then length-prefixed batches in slot order.
static bool write_requests(const ScriptState *state, FILE *file) {
    unsigned mask = 0;
    for (int i = 0; i < PLAYERS; ++i)
        if (state->incoming[i].size)
            mask |= 1u << i;
    if (fputc(state->members, file) == EOF || fputc(mask, file) == EOF)
        return false;
    for (int i = 0; i < PLAYERS; ++i) {
        const MessageQueue *queue = &state->incoming[i];
        if (!queue->size)
            continue;
        uint8_t size[2];
        frame_put(size, queue->size, 2);
        if (fwrite(size, 1, 2, file) != 2 ||
            fwrite(queue->data, 1, queue->size, file) != queue->size)
            return false;
    }
    return true;
}

static bool read_requests(ScriptState *state, unsigned members, FILE *file) {
    unsigned mask = fgetc(file);
    if (!session_valid_members(members) || (mask & ~members))
        return false;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(mask & (1u << i)))
            continue;
        MessageQueue *queue = &state->incoming[i];
        uint8_t size[2];
        if (fread(size, 1, 2, file) != 2)
            return false;
        size_t n = frame_get(size, 2);
        if (!n || n > sizeof queue->data || fread(queue->data, 1, n, file) != n)
            return false;
        MessageSpan batch = {queue->data, n};
        int count = messages_count(batch);
        if (count < 0)
            return false;
        queue->size = n;
        queue->count = count;
    }
    return true;
}

static bool write_record(const Session *s, uint8_t data[RECORD_BYTES], FILE *file) {
    frame_put(data + 1 + data[0], record_digest(s), 8);
    size_t n = data[0] + 9;
    if (fwrite(data, 1, n, file) != n)
        return false;
    if (s->script_state && !write_requests(s->script_state, file))
        return false;
    uint8_t hashes[TILES * 8];
    for (int i = 0; i < TILES; ++i)
        frame_put(hashes + i * 8, s->world.tile_hashes[i], 8);
    return fwrite(hashes, 1, sizeof hashes, file) == sizeof hashes;
}

// Resume at the solver's actual target after a tap or a script override.
static void resume_drag(Session *s, int slot, bool allow_retry) {
    Control *c = &s->controls[slot];
    bool held = s->frontier ? frontier_resume_drag(s, slot, &c->latest)
                            : rigid_resume_drag(&s->world, slot, &c->latest);
    c->accepted_grab = held && allow_retry;
    if (!held)
        c->latest.op = IDLE;
    else if (c->accepted_grab && c->has_target) {
        c->latest.x = c->drag_target.x;
        c->latest.y = c->drag_target.y;
    }
    c->has_target = false;
}

// Scripts can use direction buttons for tools or replace them with their own
// steering. Only extend movement the remote character actually received.
static uint8_t held_movement(const Session *s, int slot, uint64_t missed) {
    const Control *c = &s->controls[slot];
    if (!slot || !c->steady || missed > HZ / 5)
        return 0;
    const World *w = s->frontier ? frontier_world(s, slot) : &s->world;
    uint8_t movement = c->latest.controls & MOVEMENT;
    if (!w->players[slot].spawned || (w->previous[slot].controls & MOVEMENT) != movement)
        return 0;
    return movement;
}

static bool seal(Session *s, uint8_t data[RECORD_BYTES]) {
    if (s->verified != s->world.tick || s->world.tick == UINT64_MAX)
        return false;
    Frame frame = {.tick = s->world.tick + 1};
    for (int i = 0; i < PLAYERS; ++i) {
        Control *c = &s->controls[i];
        uint64_t missed = s->world.tick - c->sampled;
        if (missed > 2) {
            uint8_t movement = held_movement(s, i, missed);
            if (i && c->latest.op == DRAG && missed <= 8)
                c->latest = frame_steer(c->latest, movement);
            else {
                c->latest = movement ? (Input){.radius = 1, .controls = movement | HIDE_CURSOR}
                                     : (Input){0};
                c->accepted_grab = false;
            }
        }
        frame.slots[i] = c->departing ? (Input){.op = DESPAWN} : c->latest;
    }
    if (data) {
        data[0] = frame_encode(data + 1, FRAME_BYTES, &frame);
        if (!data[0] || !frame_decode(&frame, data + 1, data[0]))
            return false;
    }
    if (!advance(s, &frame))
        return false;
    publish(s, frame.slots);
    // A keyboard action can interrupt a drag for one frame. Resume it only
    // if the anchor survived all players' edits and the ensuing fracture.
    for (int i = 0; i < PLAYERS; ++i) {
        Control *c = &s->controls[i];
        // A replacement connection can already have queued its first input.
        // Apply it on the tick after removing the old avatar.
        if (c->departing) {
            c->departing = false;
            continue;
        }
        Input applied = frame.slots[i];
        if (c->latest.action) {
            // Host Lua can replace a grab with a keyboard tap that leaves an
            // older grip intact. Only steer a pickup at the requested point.
            bool pickup = c->latest.op == GRAB && applied.op == GRAB && applied.x == c->latest.x &&
                          applied.y == c->latest.y;
            c->accepted = c->latest.action;
            c->accepted_grab = false;
            c->latest.action = 0;
            c->latest.controls &= ~BACKGROUND_PROP;
            // Keep the brush down across retries until release or the sample timeout.
            if (c->latest.op == PAINT)
                continue;
            resume_drag(s, i, pickup);
        } else if (c->accepted_grab && c->latest.op == DRAG && applied.op != DRAG) {
            // A later script tick can release or replace the grip before
            // confirmation. Retries still belong to the original pickup.
            resume_drag(s, i, applied.op != GRAB);
        }
    }
    return true;
}

bool session_seal(Session *s) {
    bool ok = seal(s, NULL);
    if (ok)
        clear_requests(s->script_state);
    return ok;
}

bool session_record(Session *s, FILE *file) {
    uint8_t data[RECORD_BYTES];
    if (!file || !s->world.hash_state || s->regions || !seal(s, data))
        return false;
    bool ok = write_record(s, data, file);
    clear_requests(s->script_state);
    return ok;
}

// The script envelope is present only for sessions with gameplay callbacks.
// Keep validation and staging independent from the active VM until commit.
enum {
    SCRIPT_HEADER = 8 + 4 + 2 + 1 + 8 + 4 + 8 + 4,
    EVENT_BYTES = 8 + 1 + 2,
    ZONE_BYTES = 8 + 2 * 4
};

// Only fixed rooms support checkpoints. Validate before replacing the live list.
static bool read_zones(ActiveZones *zones, const uint8_t *p) {
    if (!zones->count)
        return true;
    if (zones->count > SIZE_MAX / sizeof *zones->items)
        return false;
    ActiveZone *items = malloc(zones->count * sizeof *items);
    if (!items)
        return false;
    uint64_t previous = 0;
    for (size_t i = 0; i < zones->count; ++i, p += ZONE_BYTES) {
        uint64_t id = frame_get(p, 8);
        TileRect b = {frame_get(p + 8, 2), frame_get(p + 10, 2), frame_get(p + 12, 2),
                      frame_get(p + 14, 2)};
        if (id <= previous || id > zones->serial || b.left >= b.right || b.right > COLS ||
            b.top >= b.bottom || b.bottom > ROWS) {
            free(items);
            return false;
        }
        items[i] = (ActiveZone){id, b};
        previous = id;
    }
    zones->items = items;
    zones->capacity = zones->count;
    return true;
}

static bool script_busy(const Session *s) {
    if (s->script_state->timers.count)
        return true;
    for (int i = 0; i < PLAYERS; ++i)
        if (s->script_state->incoming[i].size)
            return true;
    return false;
}

uint8_t *session_checkpoint(const Session *s, size_t *size) {
    if (s->regions || s->frontier || !s->world.tick || s->verified != s->world.tick) {
        *size = 0;
        return NULL;
    }
    const ScriptState *state = s->script_state;
    if (!state)
        return checkpoint_encode(&s->world, SIZE_MAX, size);
    *size = 0;
    if (script_busy(s))
        return NULL;
    size_t prefix = SCRIPT_HEADER + EVENT_BYTES * state->events.count;
    if (state->size > SIZE_MAX - prefix)
        return NULL;
    prefix += state->size;
    if (state->replica.size > SIZE_MAX - prefix)
        return NULL;
    prefix += state->replica.size;
    if (state->zones.count > UINT32_MAX || state->zones.count > (SIZE_MAX - prefix) / ZONE_BYTES)
        return NULL;
    prefix += ZONE_BYTES * state->zones.count;
    size_t world_size;
    uint8_t *world = checkpoint_encode(&s->world, SIZE_MAX - prefix, &world_size);
    if (!world)
        return NULL;
    uint8_t *data = realloc(world, world_size + prefix);
    if (!data) {
        free(world);
        return NULL;
    }
    memmove(data + prefix, data, world_size);
    frame_put(data + 8, state->size, 4);
    frame_put(data + 12, state->events.count, 2);
    data[14] = state->members;
    frame_put(data + 15, state->timers.serial, 8);
    frame_put(data + 23, state->replica.size, 4);
    frame_put(data + 27, state->zones.serial, 8);
    frame_put(data + 35, state->zones.count, 4);
    if (state->size)
        memcpy(data + SCRIPT_HEADER, state->bytes, state->size);
    uint8_t *p = data + SCRIPT_HEADER + state->size;
    if (replica_write(&state->replica, NULL, p, state->replica.size) != state->replica.size) {
        free(data);
        return NULL;
    }
    p += state->replica.size;
    for (size_t i = 0; i < state->events.count; ++i) {
        RigidEvent e = state->events.items[i];
        frame_put(p, e.instance, 8);
        p[8] = e.exploded;
        frame_put(p + 9, e.fragments, 2);
        p += EVENT_BYTES;
    }
    for (size_t i = 0; i < state->zones.count; ++i) {
        ActiveZone z = state->zones.items[i];
        frame_put(p, z.id, 8);
        frame_put(p + 8, z.bounds.left, 2);
        frame_put(p + 10, z.bounds.top, 2);
        frame_put(p + 12, z.bounds.right, 2);
        frame_put(p + 14, z.bounds.bottom, 2);
        p += ZONE_BYTES;
    }
    *size = world_size + prefix;
    frame_put(data, checkpoint_checksum(data + 8, *size - 8), 8);
    return data;
}

bool session_join(Session *s, const uint8_t *data, size_t size) {
    if (s->regions || s->frontier)
        return false;
    ScriptState *state = s->script_state;
    const uint8_t *payload = NULL;
    size_t length = 0, replica = 0, count = 0;
    unsigned members = 0;
    uint64_t serial = 0;
    ActiveZones zones = {0};
    if (state) {
        if (script_busy(s) || size < SCRIPT_HEADER || !session_valid_members(data[14]) ||
            frame_get(data + 15, 8) > TIMER_SERIAL_MAX ||
            frame_get(data, 8) != checkpoint_checksum(data + 8, size - 8))
            return false;
        members = data[14];
        serial = frame_get(data + 15, 8);
        length = frame_get(data + 8, 4);
        count = frame_get(data + 12, 2);
        replica = frame_get(data + 23, 4);
        zones.serial = frame_get(data + 27, 8);
        zones.count = frame_get(data + 35, 4);
        if (length > size - SCRIPT_HEADER || count > RIGID_EVENTS || zones.serial > ZONE_ID_MAX ||
            zones.count > zones.serial)
            return false;
        size_t offset = SCRIPT_HEADER + length;
        if (count > (size - offset) / EVENT_BYTES)
            return false;
        offset += EVENT_BYTES * count;
        if (replica > size - offset)
            return false;
        offset += replica;
        if (zones.count > (size - offset) / ZONE_BYTES)
            return false;
        size_t prefix = offset + zones.count * ZONE_BYTES;
        payload = data + SCRIPT_HEADER;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t *p = payload + length + replica + i * EVENT_BYTES;
            if (!frame_get(p, 8) || p[8] > 1 || frame_get(p + 9, 2) > 2048)
                return false;
        }
        data += prefix;
        size -= prefix;
    }
    World *staged = checkpoint_decode(data, size, s->world.seeds.game, s->verified,
                                      s->world.rigid != NULL, s->world.textures);
    if (!staged)
        return false;
    Replica restored = {0};
    uint8_t *bytes = length ? malloc(length) : NULL;
    if ((length && !bytes) || staged->tick == UINT64_MAX ||
        (payload && (!replica_read(&restored, NULL, (MessageSpan){payload + length, replica}) ||
                     !read_zones(&zones, payload + length + replica + EVENT_BYTES * count)))) {
        free(bytes);
        replica_close(&restored);
        sim_close(staged);
        free(staged);
        return false;
    }
    if (state) {
        session_clear_output(state);
        s->members = state->members = members;
        state->timers.serial = serial;
        free(state->zones.items);
        state->zones = zones;
        if (length)
            memcpy(bytes, payload, length);
        free(state->bytes);
        state->bytes = bytes;
        state->size = length;
        replica_close(&state->replica);
        state->replica = restored;
        state->events.count = count;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t *p = payload + length + replica + i * EVENT_BYTES;
            state->events.items[i] = (RigidEvent){frame_get(p, 8), p[8], frame_get(p + 9, 2)};
        }
        rigid_bind_events(staged, &state->events);
    }
    sim_close(&s->world);
    memcpy(&s->world, staged, offsetof(World, wall));
    art_clone(&s->world.wall, &staged->wall);
    free(staged);
    // Publish the completed frame without replaying its edits or inheriting held inputs.
    session_start(s);
    return true;
}

// Recordings contain encoded peer requests. Reject incompatible bytes before
// executing any script callbacks.
#define RECORDING_MAGIC "PF3"

bool session_read_seed(FILE *file, uint64_t *seed) {
    uint8_t header[28];
    if (fread(header, 1, sizeof header, file) != sizeof header ||
        memcmp(header, RECORDING_MAGIC, 3) || fseek(file, 0, SEEK_SET))
        return false;
    *seed = frame_get(header + 12, 8);
    return true;
}

bool session_header(Session *s, FILE *file, bool write) {
    if (s->regions)
        return false;
    uint8_t header[28];
    if (write) {
        if (!s->world.hash_state || s->world.tick)
            return false;
        memcpy(header, RECORDING_MAGIC, 3);
        // Bit 7 selects signed world coordinates, bit 0 the beam, bits 1-6 the load schedule.
        header[3] = 2 * s->world.activity.mode + s->beam + (s->frontier ? 128 : 0);
        frame_put(header + 4, (sim_fingerprint() ^ texture_rules(s->world.textures)), 8);
        frame_put(header + 12, s->world.seeds.game, 8);
        frame_put(header + 20, s->world.digest, 8);
        return fwrite(header, 1, sizeof header, file) == sizeof header;
    }
    if (fread(header, 1, sizeof header, file) != sizeof header ||
        memcmp(header, RECORDING_MAGIC, 3) || (header[3] & 127) / 2 > SLOW_CHUNKS ||
        frame_get(header + 4, 8) != (sim_fingerprint() ^ texture_rules(s->world.textures)))
        return false;
    const TextureCatalog *textures = s->world.textures;
    session_close(s);
    if (!session_init_assets(s, frame_get(header + 12, 8), s->headless, (header[3] & 127) / 2, true,
                             textures))
        return false;
    if ((header[3] & 1) && !session_beam(s))
        return false;
    if ((header[3] & 128) && !frontier_open(s))
        return false;
    return s->world.digest == frame_get(header + 20, 8);
}

bool session_finish(FILE *file) {
    return fputc(0, file) != EOF && fflush(file) == 0;
}

bool session_load(Session *s, FILE *file, bool *done) {
    uint8_t hashes[TILES * 8];
    uint64_t next = s->world.tick + 1;
    uint8_t data[RECORD_BYTES];
    *done = false;
    if (!s->world.hash_state || s->verified != s->world.tick || fread(data, 1, 1, file) != 1)
        return false;
    if (!data[0]) {
        *done = fgetc(file) == EOF && !ferror(file);
        return *done;
    }
    size_t frame_size = data[0], n = frame_size + 8;
    if (frame_size > FRAME_BYTES || fread(data + 1, 1, n, file) != n)
        return false;
    int members = s->script_state ? fgetc(file) : 0;
    Frame frame;
    if (!frame_decode(&frame, data + 1, frame_size) || frame.tick != next)
        return false;
    // Check the same catalog and grid as live input before Lua or the
    // simulation can observe a placement that the host would have rejected.
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame.slots[i];
        if (!valid_slot(s, in))
            return false;
        if (s->script_state) {
            bool present = members & (1u << i);
            if ((!present && in.radius) || (present && in.op == DESPAWN))
                return false;
        }
    }
    clear_requests(s->script_state);
    if ((s->script_state && !read_requests(s->script_state, members, file)) ||
        fread(hashes, 1, sizeof hashes, file) != sizeof hashes) {
        clear_requests(s->script_state);
        return false;
    }
    if (s->script_state)
        s->members = members;
    if (!advance(s, &frame))
        return false;
    uint64_t actual = record_digest(s);
    clear_requests(s->script_state);
    for (int i = 0; i < TILES; ++i) {
        if (s->world.tile_hashes[i] != frame_get(hashes + i * 8, 8)) {
            log_write(LOG_ERROR, "First differing tile (%d,%d), material/lifetime at tick %" PRIu64,
                      i % COLS, i / COLS, frame.tick);
            return false;
        }
    }
    uint64_t expected = frame_get(data + 1 + frame_size, 8);
    if (expected != actual) {
        log_write(LOG_ERROR,
                  "Digest mismatch at tick %" PRIu64 " expected %016" PRIx64 " got %016" PRIx64,
                  frame.tick, expected, actual);
        char hex[2 * FRAME_BYTES + 1];
        for (size_t i = 0; i < frame_size; ++i)
            snprintf(hex + 2 * i, 3, "%02x", data[1 + i]);
        log_write(LOG_ERROR, "Sealed frame %s", hex);
        return false;
    }
    publish(s, frame.slots);
    return true;
}
