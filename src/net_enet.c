#include "net_enet.h"
#include "game_menu.h"
#include "binary.h"
#include "encode.h"
#include "log.h"
#include "frontier.h"
#include "game_play.h"
#include "game_local.h"
#include "regions.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <zstd.h>

enum Channel { CONTROL, INPUT_CHANNEL, ASSETS, CHANNELS };
enum Message {
    HELLO,
    SAMPLE,
    END,
    WINDOW,
    WINDOW_ACK,
    TEXTURE_REQUEST,
    TEXTURE_DATA,
    TEXTURE_ACK,
    TEXTURE_RETIRE,
    WINDOW_GAME,
    COMPRESSED_ACK,
    REQUEST_RANGE,
    RETIRE_RANGE,
    TEXTURE_RAW,
    REGISTER,
    ROSTER,
    REQUEST,
    GAME_PACKET
};
enum { BAD_VERSION = 1, BAD_PACKET, STOPPING, NO_VIEW, PAST_TICK, WRONG_GAME, KICKED };
enum {
    PROTOCOL = 52,
    GAME_PREFIX = 9,
    SAMPLE_BYTES = 5 + WORLD_INPUT_BYTES,
    GRAB_BYTES = SAMPLE_BYTES + 8,
    ACK_HEADER = 3 + STREAM_CAMERA_BYTES,
    VIEW_WINDOW = 3,
    HELLO_HEADER = 20 + STREAM_CAMERA_BYTES,
    WINDOW_PREFIX = 10,
    GAME_HEADER = 7,
    ACK_COMPRESSION_MIN = 256,
    WINDOW_FIXED_BYTES = GAME_HEADER + MESSAGE_BACKLOG_BYTES + STREAM_BYTES
};
enum { PING_INTERVAL_MS = 1000, PEER_TIMEOUT_MIN_MS = 20000 };
_Static_assert(STREAM_BYTES >= (size_t)TEXTURE_BYTES, "reuse the stream scratch buffers");
_Static_assert(TEXTURE_BATCH_BYTES <= (size_t)TEXTURE_BYTES, "batch fits the image decoder");
_Static_assert(1 + 2 * TEXTURE_LIMIT <= TEXTURE_WINDOW_BYTES, "one retirement batch must fit");
_Static_assert(1 + TEXTURE_BYTES <= TEXTURE_WINDOW_BYTES, "one maximum-size image must always fit");

// Match ENet's network-order CRC across the header and all payload fragments.
// Skip empty buffers because zlib treats a NULL buffer as a fresh checksum.
static enet_uint32 ENET_CALLBACK packet_crc(const ENetBuffer *buffers, size_t count) {
    uLong crc = 0;
    for (size_t i = 0; i < count; ++i)
        if (buffers[i].dataLength)
            crc = crc32_z(crc, buffers[i].data, buffers[i].dataLength);
    return ENET_HOST_TO_NET_32((enet_uint32)crc);
}

static bool send_packet(Net *net, ENetPeer *peer, int channel, const uint8_t *data, size_t size) {
    bool reliable = channel != INPUT_CHANNEL;
    // A new admission can overtake old input and asset packets on other channels.
    // Keep stream identity independent of in-place player/spectator changes.
    Lobby *l = net->lobby;
    bool wrap = l && data[0] != REGISTER && data[0] != ROSTER && data[0] != REQUEST;
    if (wrap && size > SIZE_MAX - GAME_PREFIX)
        return false;
    ENetPacket *packet = enet_packet_create(wrap ? NULL : data, size + (wrap ? GAME_PREFIX : 0),
                                            reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
    if (!packet)
        return false;
    if (wrap) {
        int slot = net->server ? l->slot : peer->incomingPeerID + 1;
        packet->data[0] = GAME_PACKET;
        frame_put(packet->data + 1, l->stream[slot], 4);
        frame_put(packet->data + 5, l->generation[slot], 4);
        memcpy(packet->data + GAME_PREFIX, data, size);
        size += GAME_PREFIX;
    }
    if (enet_peer_send(peer, channel, packet) < 0) {
        enet_packet_destroy(packet);
        return false;
    }
    net->bytes += size;
    return true;
}

// Each reliable fragment consumes a sequence number. Keep an encoded
// view inside ENet's receive window even when it starts mid-window.
static size_t packet_capacity(size_t mtu) {
    size_t payload = mtu - sizeof(ENetProtocolHeader) - sizeof(ENetProtocolSendFragment) -
                     sizeof(enet_uint32); // CRC
    return payload * (ENET_PEER_FREE_RELIABLE_WINDOWS - 1) * ENET_PEER_RELIABLE_WINDOW_SIZE;
}

static bool open_transport(Net *net, const char *address, uint16_t port, bool local, Game *menu) {
    *net = (Net){0};
    if (menu) {
        net->lobby = menu->lobby;
        net->game = menu;
    }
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
#ifdef _WIN32
            if (WSAGetLastError() != WSAEADDRINUSE)
#else
            if (errno != EADDRINUSE)
#endif
                goto fail;
            enet_host_destroy(net->host);
            join = true;
        }
    } else if (!join) {
        net->host = enet_host_create(&endpoint, PLAYERS - 1, CHANNELS, 0, 0);
    }
    if (join)
        net->host = enet_host_create(NULL, 1, CHANNELS, 0, 0);
    if (!net->host)
        goto fail;
    net->host->checksum = packet_crc;
    net->host->maximumPacketSize = packet_capacity(net->host->mtu);
    net->host->maximumWaitingData = 4 * net->host->maximumPacketSize + TEXTURE_WINDOW_BYTES;
    if (join) {
        net->server =
            enet_host_connect(net->host, &endpoint, CHANNELS, menu ? LOBBY_PROTOCOL : PROTOCOL);
        if (!net->server)
            goto fail;
    }
    return true;
fail:
    net_close(net);
    return false;
}

bool net_open(Net *net, const char *address, uint16_t port, bool local) {
    return open_transport(net, address, port, local, NULL);
}

bool net_open_lobby(Net *net, Game *game, const char *address, uint16_t port) {
    return game->lobby && game->lobby->coop && open_transport(net, address, port, false, game);
}

static bool hello(Net *net);

static bool push_texture(void *transport, int slot, TextureId id) {
    return net_push_texture(transport, slot, id);
}

bool net_start(Net *net, Game *game, bool loss_test, NetScript script) {
    if (!game || !*game->name || !game->textures ||
        game->role != (net->server ? GAME_CLIENT : GAME_HOST))
        return false;
    net->game = game;
    net->loss_test = loss_test;
    net->script = script;
    net->widths[0] = VIEW_W;
    bool join = net->server != NULL;
    net->textures = game->textures;
    net->scratch.raw = malloc(WINDOW_FIXED_BYTES);
    net->scratch.raw_capacity = WINDOW_FIXED_BYTES;
    if (join)
        net->view = calloc(1, sizeof(StreamView));
    else {
        net->wire_bytes = calloc(UINT16_MAX + 1, sizeof *net->wire_bytes);
        if (!net->wire_bytes)
            return false;
        net->scratch.compressed = malloc(net->host->maximumPacketSize);
        if (script >= SHARED_SCRIPT) {
            net->crop = malloc(sizeof *net->crop);
            if (!net->crop)
                return false;
        }
    }
    if (!net->scratch.raw || (join ? !net->view : !net->scratch.compressed))
        return false;
    if (join) {
        if (net->lobby && !hello(net))
            return false;
        net->view->station = script >= SHARED_SCRIPT;
        if (game->interactive) {
            net->view->history = calloc(1, sizeof *net->view->history);
            if (!net->view->history)
                return false;
        }
    } else {
        game->transport = net;
        game->push_texture = push_texture;
    }
    return true;
}

static void close_stream(StreamSender *stream) {
    if (stream) {
        replica_close(&stream->replica);
        free(stream);
    }
}

void net_reset(Net *net) {
    if (net->game && net->game->transport == net) {
        net->game->push_texture = NULL;
        net->game->transport = NULL;
    }
    for (int i = 0; i < PLAYERS; ++i)
        close_stream(net->streams[i]);
    if (net->view)
        free(net->view->history);
    free(net->view);
    for (int i = 0; i < PLAYERS - 2; ++i) {
        free(net->extra[i].raw);
        free(net->extra[i].compressed);
    }
    free(net->scratch.compressed);
    free(net->wire_bytes);
    free(net->scratch.raw);
    free(net->crop);
    *net = (Net){.host = net->host, .server = net->server, .lobby = net->lobby};
}

void net_close(Net *net) {
    net_reset(net);
    if (net->host) {
        for (size_t i = 0; i < net->host->peerCount; ++i)
            enet_peer_disconnect_now(&net->host->peers[i], 0);
        enet_host_destroy(net->host);
    }
    enet_deinitialize();
    *net = (Net){0};
}

void net_leave(Net *net, unsigned timeout_ms) {
    enet_peer_disconnect(net->server, 0);
    enet_host_flush(net->host);
    enet_uint32 start = enet_time_get();
    while (net->server->state == ENET_PEER_STATE_DISCONNECTING) {
        enet_uint32 elapsed = enet_time_get() - start;
        if (elapsed >= timeout_ms)
            break;
        // Service in short intervals so retransmissions run even on an idle socket.
        unsigned remaining = timeout_ms - elapsed;
        ENetEvent event;
        if (enet_host_service(net->host, &event, remaining < 10 ? remaining : 10) < 0)
            break;
        if (event.type == ENET_EVENT_TYPE_RECEIVE)
            enet_packet_destroy(event.packet);
    }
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

bool net_request_texture(Net *net, TextureId id) {
    if (!net->server || !net->slot || net->ending || !id || texture_dynamic(id) ||
        texture_marked(texture_retired(net->textures), id))
        return false;
    texture_mark(&net->game->wanted, id);
    return true;
}

bool net_push_texture(Net *net, int slot, TextureId id) {
    if (!net->host || net->server || net->ending || !id || texture_dynamic(id) ||
        (unsigned)slot >= PLAYERS || (slot && !net->streams[slot]) ||
        texture_marked(texture_retired(net->textures), id))
        return false;
    for (int i = 1; i < PLAYERS; ++i) {
        if (!net->streams[i] || (slot && i != slot) || texture_marked(&net->sent[i], id))
            continue;
        texture_mark(&net->wanted[i], id);
        net->delivery[i].idle = false;
    }
    return true;
}

static bool acknowledge(Net *net, TextureId id) {
    uint8_t data[3] = {TEXTURE_ACK};
    frame_put(data + 1, id, 2);
    return send_packet(net, net->server, ASSETS, data, sizeof data);
}

// Both lists are built in strictly increasing order. A contiguous batch
// needs just its inclusive endpoints, even across a 64-ID set boundary.
static size_t compact_ids(uint8_t *packet, size_t size, enum Message range) {
    if (size > 5 && frame_get(packet + size - 2, 2) - frame_get(packet + 1, 2) == (size - 3) / 2) {
        packet[0] = range;
        memcpy(packet + 3, packet + size - 2, 2);
        return 5;
    }
    return size;
}

// Expand into scratch before the usual ID and catalog validation.
static size_t expand_ids(uint8_t *ids, size_t limit, const uint8_t *packet, size_t size) {
    if (size != 5)
        return 0;
    unsigned first = frame_get(packet + 1, 2), last = frame_get(packet + 3, 2);
    if (!first || last < first + 2 || last - first >= limit)
        return 0;
    for (unsigned id = first; id <= last; ++id)
        frame_put(ids + 2 * (id - first), id, 2);
    return 2 * (last - first + 1);
}

// A push can arrive before the first view or cross a pull in flight.
static bool receive_texture(Net *net, const uint8_t *data, size_t n) {
    if (n && (data[0] == TEXTURE_RETIRE || data[0] == RETIRE_RANGE)) {
        const uint8_t *ids = data + 1;
        size_t bytes = n - 1;
        if (data[0] == RETIRE_RANGE) {
            bytes = expand_ids(net->scratch.raw, TEXTURE_LIMIT, data, n);
            ids = net->scratch.raw;
        }
        if (!texture_decode_retirements(net->textures, ids, bytes))
            return false;
        net->received += n;
        return acknowledge(net, 0);
    }
    if (n <= 1)
        return false;
    const uint8_t *images = data + 1;
    size_t size = n - 1;
    if (data[0] == TEXTURE_DATA) {
        // ZSTD_decompress also accepts concatenated frames.
        if (size > ZSTD_compressBound(TEXTURE_BYTES) ||
            ZSTD_findFrameCompressedSize(images, size) != size)
            return false;
        size = ZSTD_decompress(net->scratch.raw, TEXTURE_BYTES, images, size);
        if (ZSTD_isError(size))
            return false;
        images = net->scratch.raw;
    } else if (data[0] != TEXTURE_RAW)
        return false;
    TextureId ids[TEXTURE_BATCH];
    size_t count = texture_decode(net->textures, images, size, ids, TEXTURE_BATCH);
    if (!count)
        return false;
    net->received += n;
    for (size_t i = 0; i < count; ++i)
        texture_mark(&net->sent[0], ids[i]);
    return acknowledge(net, ids[0]);
}

static bool request_missing(Net *net) {
    TextureSet *wanted = &net->game->wanted;
    TextureSet *sent = &net->sent[0];
    uint8_t data[1 + 2 * TEXTURE_PULL] = {TEXTURE_REQUEST};
    size_t n = 1;
    for (unsigned i = texture_next_word(wanted, 0); i < TEXTURE_WORDS && n < sizeof data;
         i = texture_next_word(wanted, i + 1)) {
        WorkSet todo = wanted->words[i] & ~sent->words[i];
        while (todo && n < sizeof data) {
            TextureId id = i * 64 + work_pop(&todo);
            frame_put(data + n, id, 2);
            n += 2;
            texture_mark(sent, id);
        }
        texture_remove_bits(wanted, i, sent->words[i]);
    }
    n = compact_ids(data, n, REQUEST_RANGE);
    return n == 1 || send_packet(net, net->server, ASSETS, data, n);
}

static bool receive_requests(Net *net, int slot, const uint8_t *data, size_t size) {
    if (!size || size > 2 * TEXTURE_PULL || size % 2)
        return false;
    TextureId previous = 0;
    for (size_t i = 0; i < size; i += 2) {
        TextureId id = frame_get(data + i, 2);
        if (id <= previous || texture_dynamic(id))
            return false;
        previous = id;
    }
    for (size_t i = 0; i < size; i += 2) {
        TextureId id = frame_get(data + i, 2);
        if (texture_marked(&net->sent[slot], id) ||
            texture_marked(texture_retired(net->textures), id))
            continue;
        texture_mark(&net->delivery[slot].requested, id);
        net->delivery[slot].idle = false;
    }
    return true;
}

typedef struct {
    TextureId ids[TEXTURE_BATCH];
    unsigned count;
    size_t size;
} Batch;

// Keep each batch within one priority class. A single large image gets
// a compression trial. The raw fallback caps a batch at its record bytes
// plus one tag. Only a single image can exceed the remaining budget.
static bool gather(const Net *net, int slot, size_t available, const TextureSet *priority,
                   const TextureSet *filter, Batch *batch, bool *waiting) {
    const TextureSet *live = texture_live(net->textures);
    for (unsigned i = texture_next_word(priority, 0); i < TEXTURE_WORDS;
         i = texture_next_word(priority, i + 1)) {
        WorkSet todo = priority->words[i] & live->words[i] & ~net->sent[slot].words[i];
        if (filter)
            todo &= filter->words[i];
        while (todo) {
            TextureId id = i * 64 + work_pop(&todo);
            if (net->wire_bytes[id] > available) {
                *waiting = true;
                continue;
            }
            size_t size = batch->size + texture_encoded_size(texture_get(net->textures, id));
            if (batch->count && (size > TEXTURE_BATCH_BYTES || 1 + size > available))
                return true;
            batch->ids[batch->count++] = id;
            batch->size = size;
            if (batch->count == TEXTURE_BATCH || size >= TEXTURE_BATCH_BYTES)
                return true;
        }
    }
    return batch->count != 0;
}

static bool next_batch(const Net *net, int slot, size_t available, Batch *batch) {
    bool waiting = false;
    const TextureSet *pulls = &net->delivery[slot].requested;
    // Read the queued baseline directly. A new image can leave with the
    // view that needs it. Eviction drops only implicit, unsent demand.
    const StreamSender *current = net->streams[slot];
    // The avatar, placement previews and sky are visible outside the tile cache.
    if (gather(net, slot, available, &net->priority, pulls, batch, &waiting) ||
        gather(net, slot, available, &current->live.textures, NULL, batch, &waiting) ||
        gather(net, slot, available, pulls, NULL, batch, &waiting) ||
        gather(net, slot, available, &current->prefetch.textures, NULL, batch, &waiting))
        return true;
    // Small pulls can share a window with a deferred image. Speculation waits.
    return !waiting && gather(net, slot, available, &net->wanted[slot], NULL, batch, &waiting);
}

static bool send_asset(Net *net, int slot, TextureId id, const uint8_t *data, size_t n) {
    if (!send_packet(net, &net->host->peers[slot - 1], ASSETS, data, n))
        return false;
    TextureWindow *window = &net->delivery[slot];
    window->pending[window->count].id = id;
    window->pending[window->count].bytes = n;
    window->bytes += n;
    ++window->count;
    return true;
}

// Retire only images this peer received or has in flight. Queue the batch
// before any replacement that might need the same name or catalog slot.
static bool sync_catalog(Net *net, int slot) {
    TextureWindow *window = &net->delivery[slot];
    const TextureSet *retired = texture_retired(net->textures);
    TextureSet *sent = &net->sent[slot];
    TextureSet *wanted = &net->wanted[slot];
    net->scratch.raw[0] = TEXTURE_RETIRE;
    size_t n = 1;
    // Retirements accumulate over the whole session. Only visit words
    // that still contain demand or deliveries for this viewer.
    for (unsigned g = 0; g < TEXTURE_GROUPS; ++g) {
        WorkSet words = sent->occupied[g] | wanted->occupied[g] | window->requested.occupied[g];
        words &= retired->occupied[g];
        while (words) {
            unsigned i = g * 64 + work_pop(&words);
            WorkSet removed = retired->words[i];
            texture_remove_bits(wanted, i, removed);
            texture_remove_bits(&window->requested, i, removed);
            WorkSet known = sent->words[i] & removed;
            while (known) {
                frame_put(net->scratch.raw + n, i * 64 + work_pop(&known), 2);
                n += 2;
            }
        }
    }
    if (n > 1) {
        n = compact_ids(net->scratch.raw, n, RETIRE_RANGE);
        if (n > TEXTURE_WINDOW_BYTES - window->bytes)
            return true; // Retry this revision after the next ACK.
        if (!send_asset(net, slot, 0, net->scratch.raw, n))
            return false;
        for (unsigned i = texture_next_word(sent, 0); i < TEXTURE_WORDS;
             i = texture_next_word(sent, i + 1))
            texture_remove_bits(sent, i, retired->words[i]);
    }
    window->revision = texture_revision(net->textures);
    window->idle = false;
    return true;
}

// After servicing events, all viewers can share the stream compression
// scratch until this pump returns. The catalog is immutable during the pump,
// so equal ordered ID lists have byte-identical encodings.
enum { MAX_BATCHES = (PLAYERS - 1) * TEXTURE_WINDOW };
_Static_assert(MAX_BATCHES * (1 + ZSTD_COMPRESSBOUND(TEXTURE_BYTES)) <= STREAM_BYTES,
               "space for every compression attempt in this pump");
typedef struct {
    Batch batch;
    const uint8_t *data;
    size_t bytes;
} PackedBatch;
typedef struct {
    PackedBatch items[MAX_BATCHES];
    unsigned count;
    size_t used;
} BatchCache;

static const PackedBatch *pack_batch(Net *net, BatchCache *cache, const Batch *batch) {
    for (unsigned i = 0; i < cache->count; ++i) {
        const PackedBatch *item = &cache->items[i];
        if (item->batch.count == batch->count &&
            !memcmp(item->batch.ids, batch->ids, batch->count * sizeof *batch->ids))
            return item;
    }
    // Copy pixels only on a cache miss, once for all matching viewers.
    size_t used = 0;
    for (unsigned i = 0; i < batch->count; ++i) {
        const Texture *image = texture_get(net->textures, batch->ids[i]);
        size_t bytes = texture_encode(image, net->scratch.raw + used, batch->size - used);
        if (!bytes)
            return NULL;
        used += bytes;
    }
    uint8_t *data = net->scratch.compressed + cache->used;
    data[0] = TEXTURE_DATA;
    size_t n = used;
    if (used > 24)
        n = ZSTD_compress(data + 1, ZSTD_compressBound(TEXTURE_BYTES), net->scratch.raw, used, 1);
    if (ZSTD_isError(n))
        return NULL;
    if (n >= used) {
        data[0] = TEXTURE_RAW;
        memcpy(data + 1, net->scratch.raw, used);
        n = used;
    }
    PackedBatch *item = &cache->items[cache->count++];
    *item = (PackedBatch){*batch, data, n + 1};
    cache->used += item->bytes;
    if (batch->count == 1)
        net->wire_bytes[batch->ids[0]] = item->bytes;
    return item;
}

static bool deliver_textures(Net *net, int slot, BatchCache *cache) {
    TextureWindow *window = &net->delivery[slot];
    if (window->count == TEXTURE_WINDOW)
        return true;
    unsigned revision = texture_revision(net->textures);
    if (window->revision != revision) {
        if (!sync_catalog(net, slot))
            return false;
        if (window->revision != revision)
            return true;
    }
    if (window->idle)
        return true;
    // Count attempts as well as sends. Several newly registered images may
    // exceed the remaining budget on their first compression.
    for (int attempt = 0; attempt < TEXTURE_WINDOW && window->count < TEXTURE_WINDOW; ++attempt) {
        size_t available = TEXTURE_WINDOW_BYTES - window->bytes;
        Batch batch = {0};
        if (!next_batch(net, slot, available, &batch)) {
            window->idle = true;
            break;
        }
        const PackedBatch *item = pack_batch(net, cache, &batch);
        if (!item)
            return false;
        if (item->bytes > available)
            continue;
        if (!send_asset(net, slot, batch.ids[0], item->data, item->bytes))
            return false;
        for (unsigned i = 0; i < batch.count; ++i) {
            texture_unmark(&net->wanted[slot], batch.ids[i]);
            texture_unmark(&window->requested, batch.ids[i]);
            texture_mark(&net->sent[slot], batch.ids[i]);
        }
    }
    return true;
}

static bool reserve_window(WindowBuffer *buffer, size_t size) {
    if (size <= buffer->raw_capacity)
        return true;
    size_t capacity = size;
    if (buffer->raw_capacity <= SIZE_MAX / 2 && size < 2 * buffer->raw_capacity)
        capacity = 2 * buffer->raw_capacity;
    uint8_t *raw = realloc(buffer->raw, capacity);
    if (!raw)
        return false;
    buffer->raw = raw;
    buffer->raw_capacity = capacity;
    return true;
}

// A mass replacement can cost more than a full snapshot once deletions
// are included. Send the snapshot if it is smaller.
static size_t write_game(uint8_t *data, StreamSender *base, const ScriptState *state,
                         bool initial) {
    const MessageQueue *events = &base->messages;
    const Replica empty = {0};
    const Replica *current = state ? &state->replica : &empty;
    uint8_t *records = data + GAME_HEADER + events->size;
    size_t size = replica_write(current, initial ? NULL : &base->replica, records, current->size);
    bool full = initial || size == SIZE_MAX;
    if (size == SIZE_MAX)
        size = replica_write(current, NULL, records, current->size);
    // A value can change back between views. Even an empty delta confirms
    // equality, so share the current pages and avoid comparing the bytes again.
    if (size == SIZE_MAX || !replica_copy(&base->replica, current))
        return SIZE_MAX;
    if (!full && !size && !events->size)
        return 0;
    frame_put(data, events->size, 2);
    frame_put(data + 2, size, 4);
    data[6] = full;
    memcpy(data + GAME_HEADER, events->data, events->size);
    return GAME_HEADER + events->size + size;
}

static size_t read_game(GameUpdate *update, Replica *staged, const Replica *base,
                        const uint8_t *data, size_t size, bool initial) {
    if (size < GAME_HEADER || data[6] > 1 || (initial && !data[6]))
        return 0;
    size_t events = frame_get(data, 2), bytes = frame_get(data + 2, 4);
    if (events > size - GAME_HEADER || bytes > size - GAME_HEADER - events)
        return 0;
    update->events = (MessageSpan){data + GAME_HEADER, events};
    if (messages_count(update->events) < 0)
        return 0;
    size_t n = GAME_HEADER + events;
    if (data[6] || bytes) {
        if (!replica_read(staged, data[6] ? NULL : base, (MessageSpan){data + n, bytes}))
            return 0;
        update->replica = staged;
    }
    return n + bytes;
}

// WINDOW and END share one reliable ordered channel. The preceding queued
// view is therefore the exact decoder baseline. Bound application backlog
// independently per peer, coalescing unsent ticks into the next delta.
static bool prepare_window(Net *net, const Session *s, int slot, bool final, WindowBuffer *buffer,
                           EncodeView *out) {
    *out = (EncodeView){0};
    // A replacement connection must start from a view after the old avatar left.
    if (s->controls[slot].departing)
        return true;
    StreamSender *base = net->streams[slot];
    uint64_t tick = s->verified;
    uint32_t accepted = net->script ? 0 : s->controls[slot].accepted;
    bool initial = !base->view.state.cached.right;
    if (!initial) {
        uint64_t last = base->view.state.frame.tick;
        if (tick == last || (net->limits[slot] && last >= net->limits[slot]))
            return true;
        if (!final && tick != net->limits[slot]) {
            if (net->outstanding[slot] >= VIEW_WINDOW) {
                // Three views in flight can fill the link in a burst. Spread
                // the next second of updates out while there is still a backlog.
                if (!net->script)
                    base->paced = HZ / 2;
                return true;
            }
            bool paced = base->paced && net->outstanding[slot];
            if ((!base->motion || paced) && tick - last < 2 &&
                accepted == base->view.state.accepted)
                return true;
        }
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
    view = frontier_camera(s, view, base->camera);
    base->forecast = !net->script && !final && (base->paced || net->outstanding[slot]);
    if (base->paced)
        --base->paced;
    memcpy(base->widths, net->widths, sizeof base->widths);
    // Pack the game prefix and view delta together in one payload.
    size_t topics = s->script_state ? s->script_state->replica.size : 0;
    size_t fixed = GAME_HEADER + base->messages.size + STREAM_BYTES;
    if (topics > SIZE_MAX - fixed || !reserve_window(buffer, fixed + topics))
        return false;
    size_t game = write_game(buffer->raw, base, s->script_state, initial);
    if (game == SIZE_MAX)
        return false;
    if (!buffer->compressed) {
        buffer->compressed = malloc(net->host->maximumPacketSize);
        if (!buffer->compressed)
            return false;
    }
    buffer->compressed[0] = game ? WINDOW_GAME : WINDOW;
    buffer->compressed[1] = s->members;
    size_t header = 2;
    if (initial) {
        frame_put(buffer->compressed + 2, s->world.seeds.view, 8);
        StreamManifest *manifest = &base->view.manifest;
        stream_manifest(manifest, net->textures);
        header =
            WINDOW_PREFIX + stream_manifest_write(manifest, buffer->compressed + WINDOW_PREFIX);
        for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role)
            texture_mark(&net->priority, manifest->bindings[role]);
        for (int id = PLACEMENT_FIRST; id <= PLACEMENT_LAST; ++id)
            texture_mark(&net->priority, manifest->placements[id].mask);
    }
    ENetPeer *peer = &net->host->peers[slot - 1];
    size_t capacity = packet_capacity(peer->mtu);
    if (capacity > net->host->maximumPacketSize)
        capacity = net->host->maximumPacketSize;
    if (net->lobby)
        capacity -= GAME_PREFIX;
    *out = (EncodeView){.sender = base,
                        .view = view,
                        .slot = slot,
                        .accepted = accepted,
                        .sample = net->samples[slot],
                        .raw = buffer->raw,
                        .packet = buffer->compressed,
                        .prefix = game,
                        .header = header,
                        .capacity = capacity};
    return true;
}

static bool queue_window(Net *net, const EncodeView *v) {
    int slot = v->slot;
    StreamSender *base = v->sender;
    ENetPeer *peer = &net->host->peers[slot - 1];
    if (!v->bytes || !send_packet(net, peer, CONTROL, v->packet, v->bytes))
        return false;
    base->messages.size = base->messages.count = 0;
    if (base->live.changed || base->prefetch.changed)
        net->delivery[slot].idle = false;
    ++net->outstanding[slot];
    if (v->header > 2)
        log_write(LOG_INFO, "Player %d joined (stream)", slot + 1);
    return true;
}

static bool send_window(Net *net, const Session *s, int slot, bool final) {
    EncodeView view;
    if (!prepare_window(net, s, slot, final, &net->scratch, &view))
        return false;
    if (!view.sender)
        return true;
    encode_views(NULL, &view, 1);
    return queue_window(net, &view);
}

static bool send_ack(Net *net, const Messages *reply) {
    // The view and its borrowed Lua spans have been consumed. Reuse their buffer.
    frame_put(net->scratch.raw + 1, net->widths[0], 2);
    stream_camera_write(net->scratch.raw + 3, net->game->camera);
    if (reply->size >= ACK_COMPRESSION_MIN) {
        size_t n = ZSTD_compress(net->scratch.raw + ACK_HEADER, ZSTD_compressBound(reply->size),
                                 reply->data, reply->size, 1);
        if (!ZSTD_isError(n) && n < reply->size) {
            net->scratch.raw[0] = COMPRESSED_ACK;
            return send_packet(net, net->server, CONTROL, net->scratch.raw, ACK_HEADER + n);
        }
    }
    net->scratch.raw[0] = WINDOW_ACK;
    memcpy(net->scratch.raw + ACK_HEADER, reply->data, reply->size);
    return send_packet(net, net->server, CONTROL, net->scratch.raw, ACK_HEADER + reply->size);
}

static bool receive_window(Net *net, const uint8_t *data, size_t n) {
    int slot = net->server->outgoingPeerID + 1;
    if (slot >= PLAYERS || net->ending || !n)
        return false;
    StreamView *view = net->view;
    if (data[0] == END && n == 9 && net->slot) {
        net->ending = true;
        uint64_t end_tick = frame_get(data + 1, 8);
        return end_tick == view->state.frame.tick ||
               (net->join_limit && view->state.frame.tick == net->join_limit &&
                end_tick > net->join_limit);
    }
    size_t header = net->slot ? 2 : WINDOW_PREFIX;
    bool game = data[0] == WINDOW_GAME;
    if ((!game && (!net->slot || data[0] != WINDOW)) || n <= header ||
        !session_valid_members(data[1]) || !(data[1] & (1u << slot)))
        return false;
    StreamManifest manifest;
    if (!net->slot) {
        size_t used = stream_manifest_read(&manifest, data + header, n - header);
        if (!used || used >= n - header)
            return false;
        header += used;
    }
    size_t space = encode_space(data + header, n - header);
    uint64_t maximum = game ? (uint64_t)REPLICA_BYTES + WINDOW_FIXED_BYTES : STREAM_BYTES;
    if (!space || space > maximum || !reserve_window(&net->scratch, space))
        return false;
    size_t size = encode_read(net->scratch.raw, space, data + header, n - header);
    if (!size)
        return false;
    GameUpdate update = {0};
    Replica staged = {0};
    size_t used = game ? read_game(&update, &staged, game_play_replica(net->game), net->scratch.raw,
                                   size, !net->slot)
                       : 0;
    if (game && !used)
        return false;
    StreamLimits limits = {net->join_limit, net->samples[slot], net->sent_action};
    unsigned spawned = view->state.spawned;
    if (!stream_read(view, slot, limits, net->scratch.raw + used, size - used)) {
        replica_close(&staged);
        log_write(LOG_ERROR, "Invalid streamed view after tick %" PRIu64, view->state.frame.tick);
        return false;
    }
    // Lua receives game data and callbacks when the transport confirms the
    // view. Never draw older pixels after delivering those frame-specific effects.
    if (view->history)
        view->history->latest_only =
            game || game_play_observes_view(net->game, data[1]) || spawned != view->state.spawned;
    if (!net->slot) {
        net->view_seed = frame_get(data + 2, 8);
        view->manifest = manifest;
        for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role)
            texture_bind(net->textures, role, manifest.bindings[role]);
        // The interactive stencil is the only guaranteed off-map preload.
        if (!net->script)
            texture_mark(&net->sent[0], manifest.bindings[TEXTURE_SPRAY]);
        const char *role =
            net->lobby && net->lobby->roles[slot] == SPECTATOR ? "spectator" : "player";
        log_write(LOG_INFO, "Joined as %s %d at tick %" PRIu64 " (stream)", role, slot + 1,
                  view->state.frame.tick);
    }
    net->slot = slot;
    // The host can have at most VIEW_WINDOW - 1 later views already in flight.
    // Sending the next one requires this ACK and a subsequent sealed tick.
    if (game_play_pending(net->game))
        net->request_views = VIEW_WINDOW;
    else if (net->request_views)
        --net->request_views;
    if (!game_play_view(net->game, view, slot, data[1], &update))
        return false;
    if (net->game->window && !view->station &&
        !game_local_characters(net->game, net->script ? -1 : slot, view->state.spawned))
        return false;
    net->received += n;
    return send_ack(net, &update.reply);
}

static void release_slot(Net *net, Session *s, int slot) {
    net->wanted[slot] = net->sent[slot] = (TextureSet){0};
    net->delivery[slot] = (TextureWindow){0};
    net->limits[slot] = net->samples[slot] = net->outstanding[slot] = 0;
    net->widths[slot] = 0;
    close_stream(net->streams[slot]);
    net->streams[slot] = NULL;
    if (net->script) {
        s->members &= ~(1u << slot); // Leave benchmark controls and avatars intact.
        if (s->script_state) {
            MessageQueue *queue = &s->script_state->incoming[slot];
            queue->size = queue->count = 0;
        }
    } else
        session_depart(s, slot);
}

// Accumulate once per verified tick, including skipped and final views.
// A full backlog retires just this viewer, even during shutdown.
static bool collect_messages(Net *net, Session *s, int slot) {
    StreamSender *base = net->streams[slot];
    if (!s->script_state || s->regions || base->message_tick == s->verified ||
        (net->limits[slot] && s->verified > net->limits[slot]))
        return true;
    const Messages *batch = &s->script_state->outgoing[slot];
    if (!messages_collect(&base->messages, batch)) {
        log_write(LOG_WARN, "Message backlog full for player %d", slot + 1);
        release_slot(net, s, slot);
        enet_peer_disconnect_now(&net->host->peers[slot - 1], NO_VIEW);
        return false;
    }
    base->message_tick = s->verified;
    return true;
}

static void drop_view(Net *net, Session *s, int slot) {
    log_write(LOG_WARN, "Cannot send view to player %d", slot + 1);
    release_slot(net, s, slot);
    enet_peer_disconnect_now(&net->host->peers[slot - 1], NO_VIEW);
}

void net_broadcast(Net *net, Session *s) {
    uint64_t tick = s->verified;
    EncodeView views[PLAYERS - 1];
    size_t count = 0;
    // Replica pages have shared reference counts. Stage all game prefixes
    // here, then encode only immutable snapshots and private peer baselines.
    // The scripted regions fixture reuses one crop and must send it at once.
    bool parallel = s->workers && !net->crop;
    for (int i = 1; i < PLAYERS; ++i) {
        if (!net->streams[i] || !collect_messages(net, s, i))
            continue;
        if (net->limits[i] && tick > net->limits[i])
            continue;
        if (net->loss_test && tick != net->limits[i] &&
            (tick % 60 == 9 || (tick % 60 >= 24 && tick % 60 < 30))) {
            ++net->dropped;
            continue;
        }
        if (parallel) {
            WindowBuffer *buffer = count ? &net->extra[count - 1] : &net->scratch;
            if (prepare_window(net, s, i, false, buffer, &views[count])) {
                if (views[count].sender)
                    ++count;
                continue;
            }
        } else if (send_window(net, s, i, false))
            continue;
        drop_view(net, s, i);
    }
    encode_views(s->workers, views, count);
    for (size_t i = 0; i < count; ++i)
        if (!queue_window(net, &views[i]))
            drop_view(net, s, views[i].slot);
    enet_host_flush(net->host);
}

bool net_input(Net *net, Input input, const Origin *drag) {
    if (!net->slot || net->script || net->ending || net->samples[net->slot] == UINT32_MAX)
        return false;
    uint8_t data[GRAB_BYTES] = {SAMPLE};
    if (drag) {
        if (input.op != GRAB)
            return false;
        frame_put(data + SAMPLE_BYTES, drag->x, 4);
        frame_put(data + SAMPLE_BYTES + 4, drag->y, 4);
    }
    uint32_t sequence = net->samples[net->slot] + 1;
    frame_put(data + 1, sequence, 4);
    if (!frame_write_input(data + 5, WORLD_INPUT_BYTES, input) ||
        !send_packet(net, net->server, INPUT_CHANNEL, data, drag ? GRAB_BYTES : SAMPLE_BYTES))
        return false;
    net->samples[net->slot] = sequence;
    if (input.action > net->sent_action)
        net->sent_action = input.action;
    enet_host_flush(net->host);
    return true;
}

static bool accept_messages(Net *net, Session *s, int slot, MessageSpan batch, bool compressed) {
    if (compressed) {
        if (!batch.size || batch.size >= MESSAGE_BYTES ||
            ZSTD_findFrameCompressedSize(batch.data, batch.size) != batch.size)
            return false;
        size_t size = ZSTD_decompress(net->scratch.raw, MESSAGE_BYTES, batch.data, batch.size);
        if (ZSTD_isError(size) || size < ACK_COMPRESSION_MIN || size <= batch.size)
            return false;
        batch = (MessageSpan){net->scratch.raw, size};
    }
    if (!batch.size || net->stale_role || (net->lobby && net->lobby->roles[slot] != PLAYER))
        return true;
    if (s->regions || s->controls[slot].departing || !(s->members & (1u << slot)))
        return false;
    if (s->script_state)
        return messages_append(&s->script_state->incoming[slot], batch);
    // An absent host handler still requires a well-formed acknowledgment.
    return messages_batch_count(batch) >= 0;
}

static void receive_client(Net *net, Session *s, int slot, const uint8_t *data, size_t n,
                           int channel) {
    ENetPeer *peer = &net->host->peers[slot - 1];
    Input input;
    if (!net->streams[slot] && net->ending) {
        enet_peer_disconnect_now(peer, STOPPING);
        return;
    }
    if (!net->streams[slot] && channel == CONTROL && n > HELLO_HEADER && data[0] == HELLO) {
        if (frame_get(data + 1, 8) !=
                (sim_fingerprint() ^ material_catalog(net->textures)->network_hash) ||
            data[17] != net->script) {
            enet_peer_disconnect_now(peer, BAD_VERSION);
            return;
        }
        size_t name_size = strlen(net->game->name);
        if (n - HELLO_HEADER != name_size ||
            memcmp(data + HELLO_HEADER, net->game->name, name_size)) {
            enet_peer_disconnect(peer, WRONG_GAME);
            return;
        }
        uint64_t stop = frame_get(data + 9, 8);
        if (stop && (s->verified > stop || (s->verified == stop && s->controls[slot].departing))) {
            enet_peer_disconnect_now(peer, PAST_TICK);
            return;
        }
        int width = frame_get(data + 18, 2);
        CameraRequest camera;
        if (!session_valid_width(width) || !stream_camera_read(data + 20, &camera)) {
            enet_peer_disconnect_now(peer, BAD_PACKET);
            return;
        }
        net->widths[slot] = width;
        net->limits[slot] = stop;
        StreamSender *base = net->streams[slot] = calloc(1, sizeof *base);
        if (base) {
            base->camera = camera;
            base->message_tick = s->verified;
            base->view.station = net->crop != NULL;
        }
        s->members |= 1u << slot;
        if (!base || !send_window(net, s, slot, false)) {
            release_slot(net, s, slot);
            enet_peer_disconnect_now(peer, NO_VIEW);
            return;
        }
        // The interactive viewer counts the stencil as already requested.
        // Give it the same priority as a preview pull even on a crowded join.
        if (!net->script)
            texture_mark(&net->delivery[slot].requested,
                         texture_binding(net->textures, TEXTURE_SPRAY));
        return;
    }
    if (net->streams[slot] && channel == ASSETS && n && data[0] == TEXTURE_REQUEST &&
        receive_requests(net, slot, data + 1, n - 1))
        return;
    if (net->streams[slot] && channel == ASSETS && n && data[0] == REQUEST_RANGE) {
        size_t bytes = expand_ids(net->scratch.raw, TEXTURE_PULL, data, n);
        if (receive_requests(net, slot, net->scratch.raw, bytes))
            return;
    }
    if (net->streams[slot] && channel == ASSETS && n == 3) {
        TextureId id = frame_get(data + 1, 2);
        TextureWindow *window = &net->delivery[slot];
        if (data[0] == TEXTURE_ACK && window->count && window->pending[0].id == id) {
            window->idle = false;
            window->bytes -= window->pending[0].bytes;
            --window->count;
            memmove(window->pending, window->pending + 1, window->count * sizeof *window->pending);
            return;
        }
    }
    if (channel == CONTROL && n >= ACK_HEADER &&
        (data[0] == WINDOW_ACK || data[0] == COMPRESSED_ACK) && net->outstanding[slot] &&
        session_valid_width(frame_get(data + 1, 2)) && net->streams[slot] &&
        stream_camera_read(data + 3, &net->streams[slot]->camera) &&
        accept_messages(net, s, slot, (MessageSpan){data + ACK_HEADER, n - ACK_HEADER},
                        data[0] == COMPRESSED_ACK)) {
        net->widths[slot] = frame_get(data + 1, 2);
        --net->outstanding[slot];
        return;
    }
    if (net->streams[slot] && !net->script && channel == INPUT_CHANNEL &&
        (n == SAMPLE_BYTES || n == GRAB_BYTES) && data[0] == SAMPLE &&
        frame_read_input(&input, data + 5, WORLD_INPUT_BYTES) &&
        (n == SAMPLE_BYTES || input.op == GRAB)) {
        uint32_t sample = frame_get(data + 1, 4);
        if (sample <= net->samples[slot])
            return;
        // Check the peer's published placements before consulting the host catalog.
        const StreamManifest *manifest = &net->streams[slot]->view.manifest;
        bool valid;
        if (n == GRAB_BYTES) {
            Origin target = {frame_coord(data + SAMPLE_BYTES),
                             frame_coord(data + SAMPLE_BYTES + 4)};
            valid = session_grab(s, slot, input, target);
        } else
            valid = (!frame_places_prop(input.op) || stream_placement(manifest, input)) &&
                    session_input(s, slot, input);
        if (valid) {
            net->samples[slot] = sample;
            return;
        }
    }
    // A malformed remote input must not stop other players.
    if (net->streams[slot])
        release_slot(net, s, slot);
    enet_peer_disconnect_now(peer, BAD_PACKET);
}

static bool hello(Net *net) {
    uint8_t data[HELLO_HEADER + GAME_NAME_MAX] = {HELLO};
    frame_put(data + 1, (sim_fingerprint() ^ material_catalog(net->textures)->network_hash), 8);
    frame_put(data + 9, net->join_limit, 8);
    data[17] = net->script;
    frame_put(data + 18, net->widths[0], 2);
    stream_camera_write(data + 20, net->game->camera);
    size_t name_size = strlen(net->game->name);
    memcpy(data + HELLO_HEADER, net->game->name, name_size);

    return send_packet(net, net->server, CONTROL, data, HELLO_HEADER + name_size);
}

static bool register_peer(Net *net) {
    Lobby *l = net->lobby;
    uint8_t packet[2 + LOBBY_NAME + LOBBY_MODES] = {REGISTER};
    size_t name = strlen(l->name), modes = strlen(l->modes[0]);
    packet[1] = name;
    memcpy(packet + 2, l->name, name);
    memcpy(packet + 2 + name, l->modes[0], modes);
    return send_packet(net, net->server, CONTROL, packet, 2 + name + modes);
}

static void forget(Lobby *l, int slot) {
    l->kicks &= ~(1u << slot);
    if (l->roles[slot]) {
        log_write(LOG_INFO, "Lobby slot %d left", slot);
        l->roles[slot] = ABSENT;
        l->modes[slot][0] = 0;
        lobby_changed(l);
    }
}

static void reject(Net *net, Session *s, int slot) {
    if (net->streams[slot])
        release_slot(net, s, slot);
    bool kicked = net->lobby->kicks & (1u << slot);
    forget(net->lobby, slot);
    enet_peer_disconnect_now(&net->host->peers[slot - 1], kicked ? KICKED : BAD_PACKET);
}

static bool receive_lobby(Net *net, Session *s, int slot, int channel, const uint8_t *p, size_t n) {
    Lobby *l = net->lobby;
    // Only acknowledgments for the closing stream matter after the last tick.
    if (net->ending && (!n || p[0] != GAME_PACKET))
        return true;
    if (net->server) {
        slot = net->server->outgoingPeerID + 1;
        if (channel == CONTROL && n && p[0] == ROSTER)
            return lobby_read(l, slot, p + 1, n - 1);
    } else if (channel == CONTROL && n > 2 && p[0] == REGISTER && !l->roles[slot]) {
        size_t name = p[1];
        if (n > 2 + name && (name != strlen(l->name) || memcmp(p + 2, l->name, name))) {
            enet_peer_disconnect_now(&net->host->peers[slot - 1], WRONG_GAME);
            return true;
        }
        if (n > 2 + name && n - 2 - name < LOBBY_MODES && !memchr(p + 2 + name, 0, n - 2 - name)) {
            memcpy(l->modes[slot], p + 2 + name, n - 2 - name);
            l->modes[slot][n - 2 - name] = 0;
            if (lobby_valid_modes(l->modes[slot])) {
                l->roles[slot] = WAITING;
                log_write(LOG_INFO, "Lobby slot %d waiting", slot);
                lobby_changed(l);
                return true;
            }
        }
    } else if (channel == CONTROL && n > 5 && n <= 5 + LOBBY_VALUE && p[0] == REQUEST &&
               l->roles[slot]) {
        if (frame_get(p + 1, 4) != l->generation[slot] || (l->kicks & (1u << slot)))
            return true;
        MessageSpan value = {p + 5, n - 5};
        if (binary_valid(value))
            return game_menu_request(net->game, slot, value);
    }
    if (n > GAME_PREFIX && p[0] == GAME_PACKET && slot < PLAYERS) {
        if (l->roles[slot] < PLAYER || net->game->in_menu || frame_get(p + 1, 4) != l->stream[slot])
            return true;
        net->stale_role = frame_get(p + 5, 4) != l->generation[slot];
        p += GAME_PREFIX;
        n -= GAME_PREFIX;
        if (net->server)
            return channel == ASSETS ? receive_texture(net, p, n)
                                     : channel == CONTROL && receive_window(net, p, n);
        if (channel == INPUT_CHANNEL && (net->stale_role || l->roles[slot] != PLAYER))
            return true;
        receive_client(net, s, slot, p, n, channel);
        return true;
    }
    if (net->server)
        return false;
    reject(net, s, slot);
    return true;
}

bool net_sync(Net *net, Session *s) {
    if (net->ending)
        return true;
    Lobby *l = net->lobby;
    if (net->server) {
        if (!l->request.size)
            return true;
        uint8_t packet[5 + LOBBY_VALUE] = {REQUEST};
        frame_put(packet + 1, l->generation[l->slot], 4);
        memcpy(packet + 5, l->request.bytes, l->request.size);
        bool ok = send_packet(net, net->server, CONTROL, packet, 5 + l->request.size);
        l->request.size = 0;
        return ok;
    }
    for (int i = 1; i < PLAYERS; ++i) {
        if (!l->roles[i])
            continue;
        ENetPeer *peer = &net->host->peers[i - 1];
        if ((l->kicks & (1u << i)) || peer->state != ENET_PEER_STATE_CONNECTED) {
            reject(net, s, i);
            continue;
        }
        if (net->streams[i] && l->roles[i] == WAITING)
            release_slot(net, s, i);
        // Change the stream identity only when the peer actually returns to
        // the lobby. Intermediate assignments in one Lua callback coalesce.
        if (l->roles[i] == WAITING)
            l->stream[i] = l->generation[i];
        if (s && net->generation[i] != l->generation[i]) {
            net->generation[i] = l->generation[i];
            Control *c = &s->controls[i];
            *c = (Control){.accepted = c->accepted, .departing = c->departing};
            if (s->script_state)
                s->script_state->incoming[i].count = s->script_state->incoming[i].size = 0;
        }
    }
    if (!l->dirty)
        return true;
    l->dirty = false;
    for (int i = 1; i < PLAYERS; ++i) {
        if (!l->roles[i])
            continue;
        uint8_t packet[1 + LOBBY_PACKET] = {ROSTER};
        size_t n = lobby_write(l, i, s ? s->controls[i].accepted : 0, packet + 1);
        if (!send_packet(net, &net->host->peers[i - 1], CONTROL, packet, n + 1))
            reject(net, s, i);
    }
    enet_host_flush(net->host);
    return true;
}

bool net_pump(Net *net, Session *s) {
    if (net->lobby && !net_sync(net, s))
        return false;
    ENetEvent ev;
    for (int i = 0; i < 128; ++i) {
        int result = enet_host_service(net->host, &ev, 0);
        if (result < 0)
            return false;
        if (!result)
            break;
        int slot = ev.peer->incomingPeerID + 1;
        if (ev.type == ENET_EVENT_TYPE_CONNECT) {
            // Reliable traffic detects a vanished peer. ENet pings idle peers
            // so the same timeout applies even while the simulation is waiting.
            enet_peer_ping_interval(ev.peer, PING_INTERVAL_MS);
            // Allow a temporarily stalled viewer to drain its ordered backlog.
            enet_peer_timeout(ev.peer, 0, PEER_TIMEOUT_MIN_MS, 0);
            if (net->server) {
                if (!(net->lobby ? register_peer(net) : hello(net)))
                    return false;
            } else if (ev.data != (net->lobby ? LOBBY_PROTOCOL : PROTOCOL) || net->ending) {
                enet_peer_disconnect_now(ev.peer, net->ending ? STOPPING : BAD_VERSION);
            }
        } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
            if (net->server) {
                if (ev.data == PAST_TICK) {
                    log_write(LOG_ERROR, "Host is past requested tick %" PRIu64, net->join_limit);
                    return false;
                }
                const char *reason = ev.data == KICKED        ? "Removed by host"
                                     : ev.data == BAD_VERSION ? "Incompatible protocol or room"
                                     : ev.data == WRONG_GAME  ? "Game name does not match host"
                                     : ev.data == NO_VIEW     ? "Host could not send a view"
                                     : ev.data == BAD_PACKET  ? "Invalid input"
                                                              : "Host disconnected";
                if (net->lobby)
                    net->lobby->notice = reason;
                log_write(net->lobby && net->game->interactive ? LOG_INFO : LOG_ERROR, "%s.",
                          reason);
                return false;
            }
            if (net->lobby)
                forget(net->lobby, slot);
            if (net->streams[slot]) {
                if (net->streams[slot]->view.state.cached.right)
                    log_write(LOG_INFO, "Player %d disconnected (stream)", slot + 1);
                release_slot(net, s, slot);
            }
            if (net->lobby)
                break; // Notify Lua before this slot can be reused.
        } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
            ENetPacket *p = ev.packet;
            bool ok = true;
            bool roster = p->dataLength && p->data[0] == ROSTER;
            if (net->lobby)
                ok = receive_lobby(net, s, slot, ev.channelID, p->data, p->dataLength);
            else if (net->server)
                ok = ev.channelID == ASSETS
                         ? receive_texture(net, p->data, p->dataLength)
                         : ev.channelID == CONTROL && receive_window(net, p->data, p->dataLength);
            else
                receive_client(net, s, slot, p->data, p->dataLength, ev.channelID);
            enet_packet_destroy(p);
            if (!ok)
                return false;
            // A menu request can launch the game inside this pump. Leave
            // admission pending until the gameplay VM has published its state.
            if (net->lobby && net->game->in_menu && lobby_active(net->lobby))
                return true;
            if (net->lobby && net->server && roster)
                break; // Let the application act on admission before consuming a view.
        }
    }
    if (net->lobby && !net_sync(net, s))
        return false;
    if (!net->ending && net->server && net->slot && (!net->lobby || lobby_active(net->lobby)) &&
        !request_missing(net))
        return false;
    if (!net->ending && !net->server) {
        BatchCache cache = {0};
        for (int slot = 1; slot < PLAYERS; ++slot)
            if (net->streams[slot] && net->streams[slot]->view.state.cached.right &&
                !deliver_textures(net, slot, &cache)) {
                log_write(LOG_WARN, "Cannot send texture to player %d", slot + 1);
                release_slot(net, s, slot);
                enet_peer_disconnect_now(&net->host->peers[slot - 1], NO_VIEW);
            }
    }
    enet_host_flush(net->host);
    return true;
}

bool net_finish(Net *net, Session *s) {
    uint64_t tick = s->verified;
    net->ending = true;
    uint8_t end[9] = {END};
    frame_put(end + 1, tick, 8);
    for (int i = 1; i < PLAYERS; ++i) {
        ENetPeer *peer = &net->host->peers[i - 1];
        if (!net->streams[i]) {
            // Waiting peers have no final view to acknowledge.
            if (net->lobby)
                enet_peer_disconnect_now(peer, STOPPING);
            continue;
        }
        if (s->controls[i].departing) {
            release_slot(net, s, i);
            enet_peer_disconnect_now(peer, STOPPING);
            continue;
        }
        if (!collect_messages(net, s, i))
            continue;
        if (!send_window(net, s, i, true) || !send_packet(net, peer, CONTROL, end, sizeof end))
            return false;
    }
    enet_host_flush(net->host);
    return true;
}
