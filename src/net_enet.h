#ifndef PIXELFALL_NET_ENET_H
#define PIXELFALL_NET_ENET_H

#include "stream.h"
#include <enet/enet.h>

// Scripts own their inputs on the host. Both endpoints agree on the script
// before sending a view. Zero selects an interactive room (including --beam).
typedef enum { INTERACTIVE, BEAM_SCRIPT, SHARED_SCRIPT, SPLIT_SCRIPT, TRAVEL_SCRIPT } NetScript;

// Images, retirement batches and their acknowledgments arrive in order.
// Count application bytes including tags until acknowledged.
enum {
    TEXTURE_WINDOW = 4,
    TEXTURE_WINDOW_BYTES = 72 * 1024,
    TEXTURE_BATCH = 64, // Maximum images in a single data message.
    TEXTURE_PULL = 16   // Maximum IDs requested in one client pump.
};
typedef struct {
    TextureSet requested;
    struct {
        TextureId id; // First image ID, or zero for a retirement batch.
        size_t bytes;
    } pending[TEXTURE_WINDOW];
    unsigned count;
    size_t bytes;
    unsigned revision; // Catalog changes wake requests made before registration.
    bool idle;
} TextureWindow;

// One transport per process. Close after successful open. A NULL address listens.
// In local mode, try to listen on loopback and join there if the port is busy.
// On success server is non-NULL only for a client.
// Counters count application payload only. ENet owns packet storage after send.
typedef struct {
    ENetHost *host;
    ENetPeer *server;
    bool ending, loss_test;
    NetScript script;
    int slot;
    uint64_t join_limit; // Latest acceptable starting tick. Zero allows any tick.
    uint64_t bytes, dropped, received;
    // Slot zero holds the client's cache. A host keeps one independent
    // baseline per connected slot and reuses one scratch view for region crops.
    StreamView *streams[PLAYERS];
    // Host catalog or empty-on-join client cache. Reliable asset traffic
    // has independent per-peer demand and a bounded window per viewer.
    // Call texture_retire on the host between pumps to evict a runtime
    // image locally and queue its removal from viewers that received it.
    TextureCatalog *textures;
    // Host slots track outstanding demand and images queued for delivery.
    // Client slot zero tracks explicit demand and IDs already covered by
    // an initial preload, received push or reliable request.
    TextureSet wanted[PLAYERS], sent[PLAYERS];
    TextureWindow delivery[PLAYERS];
    uint32_t *wire_bytes; // Host only, keyed by stable ID.
    Snapshot *crop;
    uint8_t *raw, *compressed;
    unsigned outstanding[PLAYERS];
    uint64_t limits[PLAYERS];
    uint32_t samples[PLAYERS], sent_action;
} Net;

bool net_open(Net *net, const char *address, uint16_t port, bool loss_test, bool local,
              NetScript script);
void net_close(Net *net);
// Pass NULL for s on clients. Service bounded work without waiting.
// False indicates a fatal transport or protocol error.
bool net_pump(Net *net, Session *s);
bool net_input(Net *net, Input input);
// Schedule reliable delivery by ID. Requests and pushes coalesce, including
// before registration. The host can target a connected slot or all current
// viewers (slot 0). False for an invalid role, slot, zero or known retired ID.
bool net_request_texture(Net *net, TextureId id);
bool net_push_texture(Net *net, int slot, TextureId id);
// Retire a peer and clear its controls if queuing its view fails.
void net_broadcast(Net *net, Session *s);
// Queue final views before announcing the end. False on send failure.
bool net_finish(Net *net, const Session *s);
unsigned net_rtt(const Net *net);

#endif
