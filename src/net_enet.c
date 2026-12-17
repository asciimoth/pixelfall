#include "net_enet.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

enum Channel { CONTROL, INPUT, LIVE, REPAIR, CHANNELS };
enum Message { HELLO, JOIN, READY, SAMPLE, BATCH, GAP, BACKFILL, END, CHECKPOINT };
enum { BAD_VERSION = 1, BAD_PACKET, EXPIRED, STOPPING, NO_CHECKPOINT };
enum { PROTOCOL = 15, SCRIPT_PROTOCOL = 16 };
enum { MAX_BATCH = 12 };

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
    net->host->maximumPacketSize = 1 + ZSTD_compressBound(CHECKPOINT_LIMIT);
    net->host->maximumWaitingData = 4 * net->host->maximumPacketSize;
    if (join) {
        net->server =
            enet_host_connect(net->host, &endpoint, CHANNELS, script ? SCRIPT_PROTOCOL : PROTOCOL);
        if (!net->server)
            goto fail;
    }
    return true;
fail:
    net_close(net);
    return false;
}

void net_close(Net *net) {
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
    uint8_t *data = raw ? malloc(1 + capacity) : NULL;
    bool ok = false;
    if (data) {
        data[0] = CHECKPOINT;
        size_t n = ZSTD_compress(data + 1, capacity, raw, size, 1);
        ok = !ZSTD_isError(n) && send_packet(net, peer, CONTROL, data, 1 + n);
    }
    free(data);
    free(raw);
    return ok;
}

static void welcome(Net *net, ENetPeer *peer, const Session *s) {
    // Both scenes have already been constructed locally at tick zero.
    if (!s->world.tick) {
        uint8_t start[9] = {JOIN};
        frame_put(start + 1, s->initial, 8);
        if (send_packet(net, peer, CONTROL, start, sizeof start))
            return;
    } else if (send_checkpoint(net, peer, s)) {
        return;
    }
    // A failed or oversized snapshot must not end the existing game.
    fprintf(stderr, "Cannot send join checkpoint at tick %" PRIu64 "\n", s->world.tick);
    enet_peer_disconnect_now(peer, NO_CHECKPOINT);
}

static bool batch(Net *net, ENetPeer *peer, const Session *s, uint64_t first, uint64_t last,
                  bool repair) {
    uint8_t data[1 + MAX_BATCH * RECORD_BYTES];
    size_t used = 1;
    data[0] = repair ? BACKFILL : BATCH;
    for (uint64_t tick = first; tick <= last && tick - first < MAX_BATCH; ++tick) {
        const Record *r = session_find(s, tick);
        if (!r)
            return false;
        size_t n = r->bytes[0] + 9;
        memcpy(data + used, r->bytes, n);
        used += n;
    }
    return send_packet(net, peer, repair ? REPAIR : LIVE, data, used);
}

bool net_broadcast(Net *net, const Session *s) {
    uint64_t tick = s->world.tick;
    for (int i = 1; i < PLAYERS; ++i) {
        if (!net->ready[i])
            continue;
        if (net->loss_test && (tick % 60 == 9 || (tick % 60 >= 24 && tick % 60 < 30))) {
            ++net->dropped;
            continue;
        }
        if (!batch(net, &net->host->peers[i - 1], s, tick > 2 ? tick - 2 : 1, tick, false))
            return false;
    }
    enet_host_flush(net->host);
    return true;
}

bool net_input(Net *net, Input input) {
    uint8_t data[1 + INPUT_BYTES] = {SAMPLE};
    if (!frame_write_input(data + 1, INPUT_BYTES, input) ||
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
    net->ready[slot] = false;
    // In the beam test the host owns both action sequences. Connected
    // viewers only consume the frames, even when assigned slot two.
    if (!net->script)
        s->controls[slot] = (Control){0};
}

static bool receive_client(Net *net, Session *s, int slot, const uint8_t *data, size_t n,
                           int channel) {
    ENetPeer *peer = &net->host->peers[slot - 1];
    Input input;
    if (net->ending && !net->ready[slot]) {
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
        peer->data = net;
        welcome(net, peer, s);
        return true;
    }
    if (n == 1 && data[0] == READY && channel == CONTROL && peer->data && !net->ready[slot]) {
        net->ready[slot] = true;
        fprintf(stderr, "Player %d joined\n", slot + 1);
        return true;
    }
    if (!net->script && n == 1 + INPUT_BYTES && data[0] == SAMPLE && channel == INPUT &&
        frame_read_input(&input, data + 1, INPUT_BYTES)) {
        // An unreliable sample can overtake READY. Its action will be repeated.
        if (!net->ready[slot] || session_input(s, slot, input))
            return true;
    }
    if (n == 9 && data[0] == GAP && channel == REPAIR && net->ready[slot]) {
        uint64_t first = frame_get(data + 1, 8);
        if (first && first <= s->world.tick) {
            if (session_find(s, first))
                return batch(net, peer, s, first, s->world.tick, true);
            release_slot(net, s, slot);
            enet_peer_disconnect_now(peer, EXPIRED);
            return true;
        }
    }
    // A malformed remote input must not stop other players.
    release_slot(net, s, slot);
    enet_peer_disconnect_now(peer, BAD_PACKET);
    return true;
}

static bool restore_checkpoint(Session *s, const uint8_t *data, size_t n) {
    // Zstandard also returns out-of-range sentinels for unknown or invalid sizes.
    unsigned long long size = ZSTD_getFrameContentSize(data, n);
    if (size < CELLS || size > CHECKPOINT_LIMIT) {
        fprintf(stderr, "Invalid join checkpoint size.\n");
        return false;
    }
    uint8_t *raw = malloc(size);
    if (!raw) {
        perror("Cannot allocate join checkpoint");
        return false;
    }
    bool ok = ZSTD_decompress(raw, size, data, n) == size && session_join(s, raw, size);
    free(raw);
    if (!ok)
        fprintf(stderr, "Invalid or incompatible join checkpoint. Check both builds.\n");
    return ok;
}

static bool receive_join(Net *net, Session *s, const uint8_t *data, size_t n) {
    if (data[0] == JOIN) {
        if (n != 9 || frame_get(data + 1, 8) != s->initial)
            return false;
    } else if (data[0] == CHECKPOINT) {
        if (!restore_checkpoint(s, data + 1, n - 1))
            return false;
        if (net->join_limit && s->start > net->join_limit) {
            fprintf(stderr, "Room at tick %" PRIu64 ", past requested tick %" PRIu64 "\n", s->start,
                    net->join_limit);
            return false;
        }
        fprintf(stderr, "Restored checkpoint at tick %" PRIu64 " (%zu bytes)\n", s->start, n);
    } else {
        return false;
    }
    int slot = net->server->outgoingPeerID + 1;
    if (slot >= PLAYERS || !send_packet(net, net->server, CONTROL, (uint8_t[]){READY}, 1))
        return false;
    net->slot = slot;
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
        if (net->end_tick < s->latest || net->end_tick - s->world.tick > HISTORY)
            return false;
        s->latest = net->end_tick;
        return true;
    }
    bool repair = channel == REPAIR && data[0] == BACKFILL;
    if (!repair && !(channel == LIVE && data[0] == BATCH))
        return false;
    if (n == 1 || n > 1 + MAX_BATCH * RECORD_BYTES)
        return false;
    for (size_t pos = 1; pos < n;) {
        size_t size = data[pos] + 9;
        if (size > n - pos || !session_receive(s, data + pos, size))
            return false;
        pos += size;
    }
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
                                     : ev.data == EXPIRED    ? "History expired"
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
    uint64_t next = s->world.tick + 1;
    if (net->slot && next <= s->latest && !session_find(s, next) && net->requested != next) {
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
        if (net->ready[i] && !send_packet(net, &net->host->peers[i - 1], CONTROL, end, sizeof end))
            return false;
    enet_host_flush(net->host);
    return true;
}
