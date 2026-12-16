#include "net_enet.h"
#include "player.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

enum Channel { CONTROL, INPUT, LIVE, REPAIR, CHANNELS };
enum Message { HELLO, JOIN, READY, SAMPLE, BATCH, GAP, BACKFILL, END };
enum { BAD_VERSION = 1, BAD_PACKET, EXPIRED, STOPPING };
enum { MAX_BATCH = 12, SNAP_HEADER = 17 + PLAYERS * PLAYER_BYTES };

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

bool net_open(Net *net, const char *address, uint16_t port, bool loss_test, bool local) {
    *net = (Net){.loss_test = loss_test};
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
    net->host->maximumPacketSize = SNAP_HEADER + ZSTD_compressBound(CELLS);
    net->host->maximumWaitingData = 4 * net->host->maximumPacketSize;
    if (join) {
        net->server = enet_host_connect(net->host, &endpoint, CHANNELS, PROTOCOL);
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

static bool welcome(Net *net, ENetPeer *peer, const World *w) {
    size_t capacity = ZSTD_compressBound(CELLS);
    uint8_t *data = malloc(SNAP_HEADER + capacity);
    if (!data)
        return false;
    data[0] = JOIN;
    frame_put(data + 1, w->tick, 8);
    frame_put(data + 9, w->digest, 8);
    for (int i = 0; i < PLAYERS; ++i)
        player_encode(data + 17 + i * PLAYER_BYTES, PLAYER_BYTES, &w->players[i]);
    size_t n = ZSTD_compress(data + SNAP_HEADER, capacity, w->cells, CELLS, 1);
    bool ok = !ZSTD_isError(n) && send_packet(net, peer, CONTROL, data, SNAP_HEADER + n);
    free(data);
    return ok;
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
        return welcome(net, peer, &s->world);
    }
    if (n == 1 && data[0] == READY && channel == CONTROL && peer->data && !net->ready[slot]) {
        net->ready[slot] = true;
        fprintf(stderr, "Player %d joined\n", slot + 1);
        return true;
    }
    if (n == 1 + INPUT_BYTES && data[0] == SAMPLE && channel == INPUT &&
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
            net->ready[slot] = false;
            s->controls[slot] = (Control){0};
            enet_peer_disconnect_now(peer, EXPIRED);
            return true;
        }
    }
    // A malformed remote input must not stop other players.
    net->ready[slot] = false;
    s->controls[slot] = (Control){0};
    enet_peer_disconnect_now(peer, BAD_PACKET);
    return true;
}

static bool receive_server(Net *net, Session *s, const uint8_t *data, size_t n, int channel) {
    if (!n)
        return false;
    if (!net->slot) {
        if (channel != CONTROL || data[0] != JOIN || n <= SNAP_HEADER)
            return false;
        uint64_t tick = frame_get(data + 1, 8);
        // This is a fresh session. Nothing is presented before validation.
        for (int i = 0; i < PLAYERS; ++i)
            if (!player_decode(&s->world.players[i], data + 17 + i * PLAYER_BYTES, PLAYER_BYTES))
                return false;
        if (tick > UINT64_MAX - HISTORY ||
            ZSTD_decompress(s->world.cells, CELLS, data + SNAP_HEADER, n - SNAP_HEADER) != CELLS ||
            !sim_restore(&s->world, ROOM_SEED, tick) || s->world.digest != frame_get(data + 9, 8))
            return false;
        session_start(s);
        net->slot = net->server->outgoingPeerID + 1;
        if (net->slot >= PLAYERS)
            return false;
        fprintf(stderr, "Joined as player %d\n", net->slot + 1);
        return send_packet(net, net->server, CONTROL, (uint8_t[]){READY}, 1);
    }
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
            } else if (ev.data != PROTOCOL || net->ending) {
                enet_peer_disconnect_now(ev.peer, net->ending ? STOPPING : BAD_VERSION);
            }
        } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
            if (net->server) {
                const char *reason = ev.data == BAD_VERSION  ? "Incompatible protocol or room"
                                     : ev.data == EXPIRED    ? "History expired"
                                     : ev.data == BAD_PACKET ? "Invalid input"
                                                             : "Host disconnected";
                fprintf(stderr, "%s. Restart to rejoin.\n", reason);
                return false;
            }
            net->ready[slot] = false;
            s->controls[slot] = (Control){0};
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
    if (net->server && next <= s->latest && !session_find(s, next) && net->requested != next) {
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
