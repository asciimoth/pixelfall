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
    EXPIRED
};
enum { BAD_VERSION = 1, BAD_PACKET, STOPPING, NO_CHECKPOINT };
enum { PROTOCOL = 19, SCRIPT_PROTOCOL = 20, MAX_ATTEMPTS = 3, CHECKPOINT_HEADER = 5 };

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
              bool script) {
    *net = (Net){.loss_test = loss_test, .script = script};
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
    net->host->checksum = enet_crc32;
    net->host->maximumPacketSize = CHECKPOINT_HEADER + ZSTD_compressBound(CHECKPOINT_LIMIT);
    net->host->maximumWaitingData = 4 * net->host->maximumPacketSize;
    if (join) {
        net->server =
            enet_host_connect(net->host, &endpoint, CHANNELS, script ? SCRIPT_PROTOCOL : PROTOCOL);
        if (!net->server)
            goto fail;
    } else {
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
        frame_put(data + 1, net->script ? 0 : s->controls[slot].accepted, 4);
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

bool net_broadcast(Net *net, const Session *s) {
    uint64_t tick = s->world.tick;
    // The only peer may be restoring. Keep diagnostics for the frames it
    // will replay between the checkpoint and its catch-up target.
    if (!s->regions && net->host->connectedPeers) {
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
        if (net->loss_test && (tick % 60 == 9 || (tick % 60 >= 24 && tick % 60 < 30))) {
            ++net->dropped;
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
    frame_put(data + 1, net->generation[net->slot], 4);
    if (!frame_write_input(data + 5, INPUT_BYTES, input) ||
        !send_packet(net, net->server, INPUT, data, sizeof data))
        return false;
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
    // In the beam test the host owns both action sequences. Connected
    // viewers only consume the frames, even when assigned slot two.
    if (!net->script)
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
        hello(expected, s->initial);
        if (memcmp(expected, data, 17)) {
            enet_peer_disconnect_now(peer, BAD_VERSION);
            return true;
        }
        if (welcome(net, peer, s))
            peer->data = net;
        return true;
    }
    if ((n == 1 || n == REPORT_BYTES) && data[0] == RESYNC && channel == CONTROL && peer->data &&
        !s->regions && s->world.tick) {
        if (n == REPORT_BYTES)
            report_mismatch(slot, net->history, data);
        // Preserve the connection's action sequence across the checkpoint.
        // Any unsealed stamp will be retried by the client after catch-up.
        if (!net->script)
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
    if (!net->script && n == 5 + INPUT_BYTES && data[0] == SAMPLE && channel == INPUT &&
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
            if (!s->regions)
                enet_peer_timeout(ev.peer, 0, 2 * HISTORY * 1000 / HZ, 0);
            ev.peer->data = NULL;
            if (net->server) {
                uint8_t data[17];
                hello(data, s->initial);
                if (!send_packet(net, net->server, CONTROL, data, sizeof data))
                    return false;
            } else if (ev.data != (net->script ? SCRIPT_PROTOCOL : PROTOCOL) || net->ending) {
                enet_peer_disconnect_now(ev.peer, net->ending ? STOPPING : BAD_VERSION);
            }
        } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
            if (net->server) {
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

bool net_finish(Net *net, uint64_t tick) {
    net->ending = true;
    uint8_t end[9] = {END};
    frame_put(end + 1, tick, 8);
    for (int i = 1; i < PLAYERS; ++i)
        if (net->host->peers[i - 1].data &&
            !send_packet(net, &net->host->peers[i - 1], CONTROL, end, sizeof end))
            return false;
    enet_host_flush(net->host);
    return true;
}
