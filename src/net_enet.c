#include "net_enet.h"
#include "frontier.h"
#include "regions.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <zstd.h>

enum Channel { CONTROL, INPUT, CHANNELS };
enum Message { HELLO, SAMPLE, END, WINDOW, WINDOW_ACK };
enum { BAD_VERSION = 1, BAD_PACKET, STOPPING, NO_VIEW, PAST_TICK };
enum { PROTOCOL = 25, HELLO_BYTES = 18 };

static bool send_packet(Net *net, ENetPeer *peer, int channel, const uint8_t *data, size_t size) {
    bool reliable = channel == CONTROL;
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
              NetScript script) {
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
    net->raw = malloc(STREAM_BYTES);
    if (join)
        net->streams[0] = calloc(1, sizeof(StreamView));
    else {
        net->compressed = malloc(1 + ZSTD_compressBound(STREAM_BYTES));
        if (script >= SHARED_SCRIPT) {
            net->crop = malloc(sizeof *net->crop);
            if (!net->crop)
                goto fail;
        }
    }
    if (!net->raw || (join ? !net->streams[0] : !net->compressed))
        goto fail;
    if (join)
        net->streams[0]->station = script >= SHARED_SCRIPT;
    net->host->checksum = enet_crc32;
    net->host->maximumPacketSize = 1 + ZSTD_compressBound(STREAM_BYTES);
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
    for (int i = 0; i < PLAYERS; ++i)
        free(net->streams[i]);
    free(net->compressed);
    free(net->raw);
    free(net->crop);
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

// WINDOW and END share one reliable ordered channel. The preceding queued
// view is therefore the exact decoder baseline. Bound application backlog
// independently per peer, coalescing unsent ticks into the next delta.
static bool send_window(Net *net, const Session *s, int slot, bool final) {
    StreamView *base = net->streams[slot];
    uint64_t tick = s->verified;
    uint32_t accepted = net->script ? 0 : s->controls[slot].accepted;
    if (base->state.cached.right) {
        uint64_t last = base->state.frame.tick;
        if (tick == last || (net->limits[slot] && last >= net->limits[slot]))
            return true;
        if (!final && tick != net->limits[slot] &&
            (net->outstanding[slot] >= 3 || (tick - last < 2 && accepted == base->state.accepted)))
            return true;
    }
    const Snapshot *view;
    if (net->crop) {
        if (!s->regions)
            return false;
        regions_draw(s, net->crop, slot);
        view = net->crop;
    } else {
        if (s->headless || s->regions)
            return false;
        view = s->frontier ? frontier_view(s, slot) : session_view(s, UINT64_MAX);
    }
    size_t size =
        stream_write(base, view, slot, accepted, net->samples[slot], net->raw, STREAM_BYTES);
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
        uint64_t end_tick = frame_get(data + 1, 8);
        return end_tick == view->state.frame.tick ||
               (net->join_limit && view->state.frame.tick == net->join_limit &&
                end_tick > net->join_limit);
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
    net->received += n;
    return send_packet(net, net->server, CONTROL, (uint8_t[]){WINDOW_ACK}, 1);
}

static void release_slot(Net *net, Session *s, int slot) {
    net->limits[slot] = net->samples[slot] = net->outstanding[slot] = 0;
    free(net->streams[slot]);
    net->streams[slot] = NULL;
    if (!net->script)
        s->controls[slot] = (Control){0};
}

void net_broadcast(Net *net, Session *s) {
    uint64_t tick = s->verified;
    for (int i = 1; i < PLAYERS; ++i) {
        if (!net->streams[i])
            continue;
        if (net->loss_test && tick != net->limits[i] &&
            (tick % 60 == 9 || (tick % 60 >= 24 && tick % 60 < 30))) {
            ++net->dropped;
            continue;
        }
        if (!send_window(net, s, i, false)) {
            fprintf(stderr, "Cannot send view to player %d\n", i + 1);
            release_slot(net, s, i);
            enet_peer_disconnect_now(&net->host->peers[i - 1], NO_VIEW);
        }
    }
    enet_host_flush(net->host);
}

bool net_input(Net *net, Input input) {
    if (!net->slot || net->script || net->ending || net->samples[net->slot] == UINT32_MAX)
        return false;
    uint8_t data[5 + WORLD_INPUT_BYTES] = {SAMPLE};
    uint32_t sequence = net->samples[net->slot] + 1;
    frame_put(data + 1, sequence, 4);
    if (!frame_write_input(data + 5, WORLD_INPUT_BYTES, input) ||
        !send_packet(net, net->server, INPUT, data, sizeof data))
        return false;
    net->samples[net->slot] = sequence;
    if (input.action > net->sent_action)
        net->sent_action = input.action;
    enet_host_flush(net->host);
    return true;
}

static void receive_client(Net *net, Session *s, int slot, const uint8_t *data, size_t n,
                           int channel) {
    ENetPeer *peer = &net->host->peers[slot - 1];
    Input input;
    if (!net->streams[slot] && net->ending) {
        enet_peer_disconnect_now(peer, STOPPING);
        return;
    }
    if (!net->streams[slot] && channel == CONTROL && n == HELLO_BYTES && data[0] == HELLO) {
        if (frame_get(data + 1, 8) != sim_fingerprint() || data[17] != net->script) {
            enet_peer_disconnect_now(peer, BAD_VERSION);
            return;
        }
        uint64_t stop = frame_get(data + 9, 8);
        if (stop && s->verified > stop) {
            enet_peer_disconnect_now(peer, PAST_TICK);
            return;
        }
        net->limits[slot] = stop;
        StreamView *base = net->streams[slot] = calloc(1, sizeof *base);
        if (base)
            base->station = net->crop != NULL;
        if (!base || !send_window(net, s, slot, false)) {
            release_slot(net, s, slot);
            enet_peer_disconnect_now(peer, NO_VIEW);
            return;
        }
        fprintf(stderr, "Player %d joined (stream)\n", slot + 1);
        return;
    }
    if (channel == CONTROL && n == 1 && data[0] == WINDOW_ACK && net->outstanding[slot]) {
        --net->outstanding[slot];
        return;
    }
    if (net->streams[slot] && !net->script && channel == INPUT && n == 5 + WORLD_INPUT_BYTES &&
        data[0] == SAMPLE && frame_read_input(&input, data + 5, WORLD_INPUT_BYTES)) {
        uint32_t sample = frame_get(data + 1, 4);
        if (sample <= net->samples[slot])
            return;
        if (session_input(s, slot, input)) {
            net->samples[slot] = sample;
            return;
        }
    }
    // A malformed remote input must not stop other players.
    release_slot(net, s, slot);
    enet_peer_disconnect_now(peer, BAD_PACKET);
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
            // Allow a temporarily stalled viewer to drain its ordered backlog.
            enet_peer_timeout(ev.peer, 0, 20000, 0);
            if (net->server) {
                uint8_t data[HELLO_BYTES] = {HELLO};
                frame_put(data + 1, sim_fingerprint(), 8);
                frame_put(data + 9, net->join_limit, 8);
                data[17] = net->script;
                if (!send_packet(net, net->server, CONTROL, data, sizeof data))
                    return false;
            } else if (ev.data != PROTOCOL || net->ending) {
                enet_peer_disconnect_now(ev.peer, net->ending ? STOPPING : BAD_VERSION);
            }
        } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
            if (net->server) {
                if (ev.data == PAST_TICK) {
                    fprintf(stderr, "Host is past requested tick %" PRIu64 "\n", net->join_limit);
                    return false;
                }
                const char *reason = ev.data == BAD_VERSION  ? "Incompatible protocol or room"
                                     : ev.data == NO_VIEW    ? "Host could not send a view"
                                     : ev.data == BAD_PACKET ? "Invalid input"
                                                             : "Host disconnected";
                fprintf(stderr, "%s.\n", reason);
                return false;
            }
            release_slot(net, s, slot);
        } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
            ENetPacket *p = ev.packet;
            bool ok = true;
            if (net->server)
                ok = ev.channelID == CONTROL && receive_window(net, p->data, p->dataLength);
            else
                receive_client(net, s, slot, p->data, p->dataLength, ev.channelID);
            enet_packet_destroy(p);
            if (!ok)
                return false;
        }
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
        if (net->streams[i] &&
            (!send_window(net, s, i, true) ||
             !send_packet(net, &net->host->peers[i - 1], CONTROL, end, sizeof end)))
            return false;
    enet_host_flush(net->host);
    return true;
}
