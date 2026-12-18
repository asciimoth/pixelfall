#include "net_enet.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

enum Channel { CONTROL, INPUT, LIVE, REPAIR, CHANNELS };
enum Message {
    HELLO,
    JOIN,
    READY,
    SAMPLE,
    BATCH,
    GAP,
    BACKFILL,
    END,
    CHECKPOINT,
    RESYNC,
    TARGET,
    EXPIRED,
    WINDOW,
    WINDOW_ACK
};
enum { BAD_VERSION = 1, BAD_PACKET, STOPPING, NO_CHECKPOINT, PAST_TICK };
enum {
    PROTOCOL = 19,
    SCRIPT_PROTOCOL = 20,
    STREAM_PROTOCOL = 22,
    MAX_ATTEMPTS = 3,
    CHECKPOINT_HEADER = 5
};

static unsigned protocol(const Net *net) {
    return net->mode == NET_STREAM   ? STREAM_PROTOCOL
           : net->mode == NET_SCRIPT ? SCRIPT_PROTOCOL
                                     : PROTOCOL;
}

// Keep the committed hashes beside the frame history on the host. Only a
// diverging peer sends its breakdown, and only for the first failed tick.
typedef struct TickHashes {
    uint64_t tick, tiles[TILES];
    SimHashes parts;
} TickHashes;

enum { REPORT_HEADER = 1 + 8 * 7, REPORT_BYTES = REPORT_HEADER + 8 * TILES };

static void report_mismatch(int slot, const TickHashes *history, const uint8_t *data) {
    uint64_t tick = frame_get(data + 1, 8);
    const TickHashes *entry = &history[tick % HISTORY];
    if (!tick || entry->tick != tick) {
        fprintf(stderr, "Player %d mismatch at tick %" PRIu64 " outside history\n", slot + 1, tick);
        return;
    }
    SimHashes h = entry->parts;
    const uint64_t expected[] = {h.activity, h.players, h.solver, h.masks, h.particles, h.rigid};
    const char *names[] = {"activity", "players", "solver", "masks", "particles", "rigid"};
    fprintf(stderr, "Player %d mismatch at tick %" PRIu64, slot + 1, tick);
    for (int i = 0; i < 6; ++i)
        if (frame_get(data + 9 + 8 * i, 8) != expected[i])
            fprintf(stderr, " %s", names[i]);
    for (int i = 0; i < TILES; ++i) {
        if (frame_get(data + REPORT_HEADER + 8 * i, 8) != entry->tiles[i]) {
            fprintf(stderr, " first differing tile (%d,%d)", i % COLS, i / COLS);
            break;
        }
    }
    fputc('\n', stderr);
}

static bool send_packet(Net *net, ENetPeer *peer, int channel, const uint8_t *data, size_t size) {
    bool reliable = channel == CONTROL || channel == REPAIR;
    ENetPacket *packet = enet_packet_create(data, size, reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
    if (!packet)
        return false;
    if (enet_peer_send(peer, channel, packet) < 0) {
        enet_packet_destroy(packet);
        return false;
    }
    net->bytes += size;
    return true;
}

bool net_open(Net *net, const char *address, uint16_t port, bool loss_test, bool local,
              NetMode mode) {
    *net = (Net){.loss_test = loss_test, .mode = mode};
    if (enet_initialize() != 0)
        return false;
    ENetAddress endpoint = {ENET_HOST_ANY, port};
    bool join = !local && address != NULL;
    if (local)
        address = "127.0.0.1";
    if (address && enet_address_set_host_ip(&endpoint, address) < 0)
        goto fail;
    if (local) {
        // Bind the actual game socket so simultaneous launches cannot both win.
        net->host = enet_host_create(NULL, PLAYERS - 1, CHANNELS, 0, 0);
        if (!net->host)
            goto fail;
        if (enet_socket_bind(net->host->socket, &endpoint) == 0)
            net->host->address = endpoint;
        else {
            if (errno != EADDRINUSE)
                goto fail;
            enet_host_destroy(net->host);
            net->host = NULL;
            join = true;
        }
    } else if (!join) {
        net->host = enet_host_create(&endpoint, PLAYERS - 1, CHANNELS, 0, 0);
    }
    if (join)
        net->host = enet_host_create(NULL, 1, CHANNELS, 0, 0);
    if (!net->host)
        goto fail;
    if (mode == NET_STREAM) {
        net->raw = malloc(STREAM_BYTES);
        if (join)
            net->streams[0] = calloc(1, sizeof(StreamView));
        else
            net->compressed = malloc(1 + ZSTD_compressBound(STREAM_BYTES));
        if (!net->raw || (join ? !net->streams[0] : !net->compressed))
            goto fail;
    }
    net->host->checksum = enet_crc32;
    net->host->maximumPacketSize = net->mode == NET_STREAM
                                       ? 1 + ZSTD_compressBound(STREAM_BYTES)
                                       : CHECKPOINT_HEADER + ZSTD_compressBound(CHECKPOINT_LIMIT);
    net->host->maximumWaitingData = 4 * net->host->maximumPacketSize;
    if (join) {
        net->server = enet_host_connect(net->host, &endpoint, CHANNELS, protocol(net));
        if (!net->server)
            goto fail;
    } else if (net->mode != NET_STREAM) {
        net->history = calloc(HISTORY, sizeof *net->history);
        if (!net->history)
            goto fail;
    }
    return true;
fail:
    net_close(net);
    return false;
}

void net_close(Net *net) {
    for (int i = 0; i < PLAYERS; ++i)
        free(net->streams[i]);
    free(net->compressed);
    free(net->raw);
    free(net->history);
    if (net->host) {
        for (size_t i = 0; i < net->host->peerCount; ++i)
            enet_peer_disconnect_now(&net->host->peers[i], 0);
        enet_host_destroy(net->host);
    }
    enet_deinitialize();
    *net = (Net){0};
}

unsigned net_rtt(const Net *net) {
    unsigned worst = 0;
    for (size_t i = 0; i < net->host->peerCount; ++i) {
        const ENetPeer *p = &net->host->peers[i];
        if (p->state == ENET_PEER_STATE_CONNECTED && p->roundTripTime > worst)
            worst = p->roundTripTime;
    }
    return worst;
}

static void hello(uint8_t *data, uint64_t initial) {
    data[0] = HELLO;
    frame_put(data + 1, sim_fingerprint(), 8);
    frame_put(data + 9, initial, 8);
}

static bool send_checkpoint(Net *net, ENetPeer *peer, const Session *s) {
    size_t size;
    uint8_t *raw = session_checkpoint(s, &size);
    size_t capacity = ZSTD_compressBound(size);
    uint8_t *data = raw ? malloc(CHECKPOINT_HEADER + capacity) : NULL;
    bool ok = false;
    if (data) {
        data[0] = CHECKPOINT;
        int slot = peer->incomingPeerID + 1;
        frame_put(data + 1, net->mode == NET_SCRIPT ? 0 : s->controls[slot].accepted, 4);
        size_t n = ZSTD_compress(data + CHECKPOINT_HEADER, capacity, raw, size, 1);
        ok = !ZSTD_isError(n) && send_packet(net, peer, CONTROL, data, CHECKPOINT_HEADER + n);
    }
    free(data);
    free(raw);
    return ok;
}

static bool welcome(Net *net, ENetPeer *peer, const Session *s) {
    // Both scenes have already been constructed locally at tick zero.
    if (!s->world.tick) {
        uint8_t start[9] = {JOIN};
        frame_put(start + 1, s->initial, 8);
        if (send_packet(net, peer, CONTROL, start, sizeof start))
            return true;
    } else if (send_checkpoint(net, peer, s)) {
        return true;
    }
    // A failed or oversized snapshot must not end the existing game.
    fprintf(stderr, "Cannot send join checkpoint at tick %" PRIu64 "\n", s->world.tick);
    enet_peer_disconnect_now(peer, NO_CHECKPOINT);
    return false;
}

static size_t batch(uint8_t data[1 + BATCH_BYTES], const Session *s, uint64_t first, bool repair) {
    if (!first || first > s->world.tick)
        return 0;
    const Record *records[MAX_BATCH];
    size_t count = 0;
    while (count < MAX_BATCH && count <= s->world.tick - first) {
        records[count] = session_find(s, first + count);
        ++count;
    }
    data[0] = repair ? BACKFILL : BATCH;
    size_t size = session_pack(data + 1, records, count);
    return size ? 1 + size : 0;
}

// WINDOW and END share one reliable ordered channel. The preceding queued
// view is therefore the exact decoder baseline. Bound application backlog
// independently per peer, coalescing unsent ticks into the next delta.
static bool send_window(Net *net, const Session *s, int slot, bool final) {
    StreamView *base = net->streams[slot];
    uint64_t tick = s->verified;
    uint32_t accepted = s->controls[slot].accepted;
    if (base->state.cached.right) {
        uint64_t last = base->state.frame.tick;
        if (tick == last || (net->limits[slot] && last >= net->limits[slot]))
            return true;
        if (!final && tick != net->limits[slot] &&
            (net->outstanding[slot] >= 3 || (tick - last < 2 && accepted == base->state.accepted)))
            return true;
    }
    if (s->headless)
        return false;
    size_t size = stream_write(base, session_view(s, UINT64_MAX), slot, accepted,
                               net->samples[slot], net->raw, STREAM_BYTES);
    if (!size)
        return false;
    net->compressed[0] = WINDOW;
    size_t n = ZSTD_compress(net->compressed + 1, ZSTD_compressBound(STREAM_BYTES), net->raw, size,
                             STREAM_COMPRESSION);
    if (ZSTD_isError(n) ||
        !send_packet(net, &net->host->peers[slot - 1], CONTROL, net->compressed, n + 1))
        return false;
    ++net->outstanding[slot];
    return true;
}

static bool receive_window(Net *net, const uint8_t *data, size_t n) {
    int slot = net->server->outgoingPeerID + 1;
    if (slot >= PLAYERS || net->ending || !n)
        return false;
    StreamView *view = net->streams[0];
    if (data[0] == END && n == 9 && net->slot) {
        net->ending = true;
        net->end_tick = frame_get(data + 1, 8);
        return net->end_tick == view->state.frame.tick ||
               (net->join_limit && view->state.frame.tick == net->join_limit &&
                net->end_tick > net->join_limit);
    }
    if (data[0] != WINDOW || n <= 1)
        return false;
    size_t size = ZSTD_decompress(net->raw, STREAM_BYTES, data + 1, n - 1);
    StreamLimits limits = {net->join_limit, net->samples[slot], net->sent_action};
    if (ZSTD_isError(size) || !stream_read(view, slot, limits, net->raw, size)) {
        fprintf(stderr, "Invalid streamed view after tick %" PRIu64 "\n", view->state.frame.tick);
        return false;
    }
    if (!net->slot)
        fprintf(stderr, "Joined as player %d at tick %" PRIu64 " (stream)\n", slot + 1,
                view->state.frame.tick);
    net->slot = slot;
    net->accepted = view->state.accepted;
    net->received += n;
    return send_packet(net, net->server, CONTROL, (uint8_t[]){WINDOW_ACK}, 1);
}

static void release_slot(Net *net, Session *s, int slot);

bool net_broadcast(Net *net, Session *s) {
    uint64_t tick = s->world.tick;
    // The only peer may be restoring. Keep diagnostics for the frames it
    // will replay between the checkpoint and its catch-up target.
    if (net->history && !s->regions && net->host->connectedPeers) {
        TickHashes *entry = &net->history[tick % HISTORY];
        entry->tick = tick;
        entry->parts = s->world.hashes;
        for (int i = 0; i < TILES; ++i)
            entry->tiles[i] = s->world.tiles[i].hash;
    }
    uint8_t data[1 + BATCH_BYTES];
    size_t size = 0;
    for (int i = 1; i < PLAYERS; ++i) {
        if (!net->ready[i])
            continue;
        if (net->loss_test && tick != net->limits[i] &&
            (tick % 60 == 9 || (tick % 60 >= 24 && tick % 60 < 30))) {
            ++net->dropped;
            continue;
        }
        if (net->mode == NET_STREAM) {
            if (!send_window(net, s, i, false)) {
                fprintf(stderr, "Cannot send view to player %d\n", i + 1);
                release_slot(net, s, i);
                enet_peer_disconnect_now(&net->host->peers[i - 1], NO_CHECKPOINT);
            }
            continue;
        }
        if (!size)
            size = batch(data, s, tick > 2 ? tick - 2 : 1, false);
        if (!size || !send_packet(net, &net->host->peers[i - 1], LIVE, data, size))
            return false;
    }
    enet_host_flush(net->host);
    return true;
}

bool net_input(Net *net, Input input) {
    if (!net->slot || net->sync != NET_PLAYING || net->ending)
        return false;
    uint8_t data[5 + INPUT_BYTES] = {SAMPLE};
    if (net->mode == NET_STREAM && net->samples[net->slot] == UINT32_MAX)
        return false;
    uint32_t sequence =
        net->mode == NET_STREAM ? net->samples[net->slot] + 1 : net->generation[net->slot];
    frame_put(data + 1, sequence, 4);
    if (!frame_write_input(data + 5, INPUT_BYTES, input) ||
        !send_packet(net, net->server, INPUT, data, sizeof data))
        return false;
    if (net->mode == NET_STREAM) {
        net->samples[net->slot] = sequence;
        if (input.action > net->sent_action)
            net->sent_action = input.action;
    }
    enet_host_flush(net->host);
    return true;
}

bool net_has_peer(const Net *net) {
    for (int slot = 1; slot < PLAYERS; ++slot)
        if (net->ready[slot])
            return true;
    return false;
}

static void release_slot(Net *net, Session *s, int slot) {
    net->host->peers[slot - 1].data = NULL;
    net->ready[slot] = false;
    net->generation[slot] = 0;
    net->limits[slot] = net->samples[slot] = net->outstanding[slot] = 0;
    free(net->streams[slot]);
    net->streams[slot] = NULL;
    // In the beam test the host owns both action sequences. Connected
    // viewers only consume the frames, even when assigned slot two.
    if (net->mode != NET_SCRIPT)
        s->controls[slot] = (Control){0};
}

static bool receive_client(Net *net, Session *s, int slot, const uint8_t *data, size_t n,
                           int channel) {
    ENetPeer *peer = &net->host->peers[slot - 1];
    Input input;
    if (net->ending && !peer->data) {
        enet_peer_disconnect_now(peer, STOPPING);
        return true;
    }
    if (n == 17 && data[0] == HELLO && channel == CONTROL && !peer->data) {
        uint8_t expected[17];
        // A stream client never builds the initial world. The final eight
        // bytes carry its optional stop tick instead of a scene digest.
        hello(expected, s->initial);
        if (memcmp(expected, data, net->mode == NET_STREAM ? 9 : 17)) {
            enet_peer_disconnect_now(peer, BAD_VERSION);
            return true;
        }
        if (net->mode == NET_STREAM) {
            uint64_t stop = frame_get(data + 9, 8);
            if (stop && s->verified > stop) {
                enet_peer_disconnect_now(peer, PAST_TICK);
                return true;
            }
            net->limits[slot] = stop;
            net->streams[slot] = calloc(1, sizeof(StreamView));
            if (!net->streams[slot] || !send_window(net, s, slot, false)) {
                release_slot(net, s, slot);
                enet_peer_disconnect_now(peer, NO_CHECKPOINT);
                return true;
            }
            peer->data = net;
            net->ready[slot] = true;
            fprintf(stderr, "Player %d joined (stream)\n", slot + 1);
        } else if (welcome(net, peer, s))
            peer->data = net;
        return true;
    }
    if (net->mode == NET_STREAM) {
        if (peer->data && channel == CONTROL && n == 1 && data[0] == WINDOW_ACK &&
            net->outstanding[slot]) {
            --net->outstanding[slot];
            return true;
        }
        if (peer->data && channel == INPUT && n == 5 + INPUT_BYTES && data[0] == SAMPLE &&
            frame_read_input(&input, data + 5, INPUT_BYTES)) {
            uint32_t sample = frame_get(data + 1, 4);
            if (sample <= net->samples[slot])
                return true;
            if (session_input(s, slot, input)) {
                net->samples[slot] = sample;
                return true;
            }
        }
        goto invalid;
    }
    if ((n == 1 || n == REPORT_BYTES) && data[0] == RESYNC && channel == CONTROL && peer->data &&
        !s->regions && s->world.tick) {
        if (n == REPORT_BYTES)
            report_mismatch(slot, net->history, data);
        // Preserve the connection's action sequence across the checkpoint.
        // Any unsealed stamp will be retried by the client after catch-up.
        if (net->mode != NET_SCRIPT)
            s->controls[slot].latest = (Input){0};
        ++net->generation[slot];
        net->ready[slot] = false;
        if (!welcome(net, peer, s))
            release_slot(net, s, slot);
        return true;
    }
    if (n == 1 && data[0] == READY && channel == CONTROL && peer->data && !net->ready[slot]) {
        net->ready[slot] = true;
        fprintf(stderr, "Player %d %s\n", slot + 1,
                net->generation[slot] ? "restored a checkpoint" : "joined");
        uint8_t target[9] = {TARGET};
        frame_put(target + 1, s->world.tick, 8);
        return send_packet(net, peer, CONTROL, target, sizeof target);
    }
    if (net->mode != NET_SCRIPT && n == 5 + INPUT_BYTES && data[0] == SAMPLE && channel == INPUT &&
        frame_read_input(&input, data + 5, INPUT_BYTES)) {
        if (!net->ready[slot] || frame_get(data + 1, 4) != net->generation[slot] ||
            session_input(s, slot, input))
            return true;
    }
    if (n == 9 && data[0] == GAP && channel == REPAIR && peer->data) {
        if (!net->ready[slot])
            return true;
        uint64_t first = frame_get(data + 1, 8);
        if (first && first <= s->world.tick) {
            if (session_find(s, first)) {
                uint8_t reply[1 + BATCH_BYTES];
                size_t size = batch(reply, s, first, true);
                return size && send_packet(net, peer, REPAIR, reply, size);
            }
            uint8_t expired[9] = {EXPIRED};
            frame_put(expired + 1, first, 8);
            return send_packet(net, peer, REPAIR, expired, sizeof expired);
        }
    }
invalid:
    // A malformed remote input must not stop other players.
    release_slot(net, s, slot);
    enet_peer_disconnect_now(peer, BAD_PACKET);
    return true;
}

static bool request_checkpoint(Net *net, const Session *s) {
    if (!net->server || !net->slot || s->regions)
        return false;
    if (net->sync != NET_RESTORING && s->verified - s->start >= HISTORY)
        net->attempts = 0;
    if (++net->attempts > MAX_ATTEMPTS) {
        fprintf(stderr, "Repeated checkpoint recovery failed at tick %" PRIu64 "\n", s->verified);
        return false;
    }
    uint8_t request[REPORT_BYTES];
    request[0] = RESYNC;
    size_t size = 1;
    if (s->mismatch && net->sync != NET_RESTORING) {
        SimHashes h = s->world.hashes;
        const uint64_t fields[] = {s->world.tick, h.activity,  h.players, h.solver,
                                   h.masks,       h.particles, h.rigid};
        for (int i = 0; i < 7; ++i)
            frame_put(request + 1 + 8 * i, fields[i], 8);
        for (int i = 0; i < TILES; ++i)
            frame_put(request + REPORT_HEADER + 8 * i, s->world.tiles[i].hash, 8);
        size = REPORT_BYTES;
    }
    fprintf(stderr, "Requesting checkpoint after verified tick %" PRIu64 "\n", s->verified);
    ++net->generation[net->slot];
    net->sync = NET_RESTORING;
    net->requested = 0;
    return send_packet(net, net->server, CONTROL, request, size);
}

NetStep net_advance(Net *net, Session *s) {
    if (net->sync == NET_RESTORING || !session_find(s, s->verified + 1))
        return NET_WAITING;
    if (session_advance(s))
        return NET_ADVANCED;
    if (s->mismatch && request_checkpoint(net, s))
        return NET_WAITING;
    return NET_FAILED;
}

static JoinResult restore_checkpoint(Session *s, const uint8_t *data, size_t n, uint64_t limit) {
    // Zstandard also returns out-of-range sentinels for unknown or invalid sizes.
    unsigned long long size = ZSTD_getFrameContentSize(data, n);
    if (!size || size > CHECKPOINT_LIMIT) {
        fprintf(stderr, "Invalid checkpoint size.\n");
        return JOIN_INVALID;
    }
    uint8_t *raw = malloc(size);
    if (!raw) {
        perror("Cannot allocate checkpoint");
        return JOIN_INVALID;
    }
    JoinResult result = JOIN_INVALID;
    if (ZSTD_decompress(raw, size, data, n) == size)
        result = session_join_until(s, raw, size, limit);
    free(raw);
    return result;
}

static bool receive_join(Net *net, Session *s, const uint8_t *data, size_t n) {
    if (data[0] == JOIN) {
        if (n != 9 || frame_get(data + 1, 8) != s->initial)
            return false;
    } else if (data[0] == CHECKPOINT) {
        JoinResult result = JOIN_INVALID;
        if (n > CHECKPOINT_HEADER)
            result = restore_checkpoint(s, data + CHECKPOINT_HEADER, n - CHECKPOINT_HEADER,
                                        net->join_limit);
        if (result == JOIN_TOO_LATE)
            return false;
        if (result == JOIN_INVALID) {
            fprintf(stderr, "Rejected invalid or incompatible checkpoint.\n");
            return net->slot && request_checkpoint(net, s);
        }
        net->accepted = frame_get(data + 1, 4);
        fprintf(stderr, "Restored checkpoint at tick %" PRIu64 " (%zu bytes)\n", s->start, n);
    } else {
        return false;
    }
    int slot = net->server->outgoingPeerID + 1;
    if (slot >= PLAYERS || !send_packet(net, net->server, CONTROL, (uint8_t[]){READY}, 1))
        return false;
    net->slot = slot;
    net->sync = NET_WAIT_TARGET;
    if (net->ending)
        s->latest = net->end_tick;
    if (!net->generation[slot])
        fprintf(stderr, "Joined as player %d\n", slot + 1);
    return true;
}

static bool receive_server(Net *net, Session *s, const uint8_t *data, size_t n, int channel) {
    if (net->mode == NET_STREAM)
        return channel == CONTROL && receive_window(net, data, n);
    if (!n)
        return false;
    if (!net->slot)
        return channel == CONTROL && receive_join(net, s, data, n);
    if (channel == CONTROL && data[0] == END && n == 9 && !net->ending) {
        net->ending = true;
        net->end_tick = frame_get(data + 1, 8);
        if (net->end_tick < s->latest)
            return false;
        s->latest = net->end_tick;
        if (net->sync != NET_RESTORING && s->latest - s->verified > HISTORY)
            return request_checkpoint(net, s);
        return true;
    }
    if (net->sync == NET_RESTORING) {
        // CONTROL is ordered. In-flight live records and gap replies precede
        // the new snapshot and cannot repair a divergent world.
        if (channel == CONTROL && data[0] == CHECKPOINT)
            return receive_join(net, s, data, n);
        return channel == LIVE || channel == REPAIR || (channel == CONTROL && data[0] == TARGET);
    }
    if (channel == CONTROL && data[0] == TARGET && n == 9 && net->sync == NET_WAIT_TARGET) {
        net->target = frame_get(data + 1, 8);
        if (net->target < s->start)
            return false;
        if (net->target > s->latest)
            s->latest = net->target;
        if (s->latest - s->verified > HISTORY)
            return request_checkpoint(net, s);
        net->sync = NET_CATCHING_UP;
        return true;
    }
    if (channel == REPAIR && data[0] == EXPIRED && n == 9) {
        uint64_t first = frame_get(data + 1, 8);
        if (first != net->requested || first <= s->verified || session_find(s, first))
            return true;
        return request_checkpoint(net, s);
    }
    bool repair = channel == REPAIR && data[0] == BACKFILL;
    if (!repair && !(channel == LIVE && data[0] == BATCH))
        return false;
    if (!session_receive_batch(s, data + 1, n - 1))
        return s->expired && request_checkpoint(net, s);
    if (repair)
        ++net->repairs;
    return true;
}

bool net_pump(Net *net, Session *s) {
    ENetEvent ev;
    for (int i = 0; i < 128; ++i) {
        int result = enet_host_service(net->host, &ev, 0);
        if (result < 0)
            return false;
        if (!result)
            break;
        int slot = ev.peer->incomingPeerID + 1;
        if (ev.type == ENET_EVENT_TYPE_CONNECT) {
            // Keep the slot through an outage longer than the frame ring.
            // ENet can otherwise time out a low-RTT peer after five seconds.
            if (net->mode == NET_STREAM || !s->regions)
                enet_peer_timeout(ev.peer, 0, 2 * HISTORY * 1000 / HZ, 0);
            ev.peer->data = NULL;
            if (net->server) {
                uint8_t data[17];
                hello(data, net->mode == NET_STREAM ? net->join_limit : s->initial);
                if (!send_packet(net, net->server, CONTROL, data, sizeof data))
                    return false;
            } else if (ev.data != protocol(net) || net->ending) {
                enet_peer_disconnect_now(ev.peer, net->ending ? STOPPING : BAD_VERSION);
            }
        } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
            if (net->server) {
                if (ev.data == PAST_TICK) {
                    fprintf(stderr, "Host is past requested tick %" PRIu64 "\n", net->join_limit);
                    return false;
                }
                const char *reason = ev.data == BAD_VERSION ? "Incompatible protocol or room"
                                     : ev.data == NO_CHECKPOINT
                                         ? "Host could not send a join checkpoint"
                                     : ev.data == BAD_PACKET ? "Invalid input"
                                                             : "Host disconnected";
                fprintf(stderr, "%s.\n", reason);
                return false;
            }
            release_slot(net, s, slot);
        } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
            ENetPacket *p = ev.packet;
            bool ok = net->server
                          ? receive_server(net, s, p->data, p->dataLength, ev.channelID)
                          : receive_client(net, s, slot, p->data, p->dataLength, ev.channelID);
            enet_packet_destroy(p);
            if (!ok)
                return false;
        }
    }
    if (net->mode == NET_STREAM) {
        enet_host_flush(net->host);
        return true;
    }
    if (net->sync == NET_CATCHING_UP && s->verified >= net->target &&
        s->latest - s->verified <= DELAY) {
        net->sync = NET_PLAYING;
        if (net->generation[net->slot])
            fprintf(stderr, "Resumed at verified tick %" PRIu64 "\n", s->verified);
    }
    uint64_t next = s->verified + 1;
    // GAP is on a different channel from READY. TARGET confirms the host
    // can serve it, even if END arrived during the checkpoint transfer.
    if (net->slot && (net->sync == NET_PLAYING || net->sync == NET_CATCHING_UP) &&
        next <= s->latest && !session_find(s, next) && net->requested != next) {
        uint8_t gap[9] = {GAP};
        frame_put(gap + 1, next, 8);
        net->requested = next;
        if (!send_packet(net, net->server, REPAIR, gap, sizeof gap))
            return false;
    }
    enet_host_flush(net->host);
    return true;
}

bool net_finish(Net *net, const Session *s) {
    uint64_t tick = s->verified;
    net->ending = true;
    uint8_t end[9] = {END};
    frame_put(end + 1, tick, 8);
    for (int i = 1; i < PLAYERS; ++i)
        if (net->host->peers[i - 1].data &&
            ((net->mode == NET_STREAM && !send_window(net, s, i, true)) ||
             !send_packet(net, &net->host->peers[i - 1], CONTROL, end, sizeof end)))
            return false;
    enet_host_flush(net->host);
    return true;
}
