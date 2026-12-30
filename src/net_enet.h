#ifndef PIXELFALL_NET_ENET_H
#define PIXELFALL_NET_ENET_H

#include "game.h"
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
    TEXTURE_BATCH_BYTES = 24 * 1024, // Uncompressed, except a single larger image.
    TEXTURE_BATCH = 64,              // Maximum images in a single data message.
    TEXTURE_PULL = TEXTURE_BATCH     // Maximum IDs requested in one client pump.
};
typedef struct {
    TextureSet requested; // Reliable pulls, including the implicit stencil request at join.
    struct {
        TextureId id; // First image ID, or zero for a retirement batch.
        size_t bytes;
    } pending[TEXTURE_WINDOW];
    unsigned count;
    size_t bytes;
    unsigned revision; // Catalog changes wake requests made before registration.
    bool idle;
} TextureWindow;

typedef struct {
    uint8_t *raw, *compressed;
    size_t raw_capacity;
} WindowBuffer;

// One transport per process. Close after successful open. A NULL address listens.
// In local mode, try to listen on loopback and join there if the port is busy.
// On success server is non-NULL only for a client.
// Counters count application payload only. ENet owns packet storage after send.
typedef struct {
    ENetHost *host;
    ENetPeer *server;
    bool ending, loss_test;
    NetScript script;
    struct Lobby *lobby; // Borrowed across runs, NULL for direct games.
    uint32_t generation[PLAYERS];
    bool stale_role; // Host discards messages from a prior role.
    Game *game;      // Borrowed until net_close.
    int slot;
    int widths[PLAYERS]; // Local window in slot zero, remote requests in host slots.
    uint64_t view_seed;  // Client only, from the first confirmed window.
    uint64_t join_limit; // Latest acceptable starting tick. Zero allows any tick.
    uint64_t bytes, dropped, received;
    StreamView *view;               // Client only, last confirmed view.
    StreamSender *streams[PLAYERS]; // Host only, one baseline per connected slot.
    // Host catalog or empty-on-join client cache. Reliable asset traffic
    // has independent per-peer demand and a bounded window per viewer.
    // Call texture_retire on the host between pumps to evict a runtime
    // image locally and queue its removal from viewers that received it.
    TextureCatalog *textures;
    // Host slots track speculative pushes and images queued for delivery.
    // The current tile cache and reliable pulls supply the other demand.
    // On clients game->wanted tracks demand. sent[0] covers the stencil
    // preload, received images and reliable requests.
    TextureSet wanted[PLAYERS], sent[PLAYERS];
    TextureSet priority; // Images used by the frozen presentation bindings.
    TextureWindow delivery[PLAYERS];
    uint32_t *wire_bytes; // Host only, keyed by stable ID.
    Snapshot *crop;
    WindowBuffer scratch;            // Also used for assets and inbound packets.
    WindowBuffer extra[PLAYERS - 2]; // Lazy scratch for concurrent encoders.
    unsigned outstanding[PLAYERS];
    unsigned request_views; // Client views remaining before the host has processed local requests.
    uint64_t limits[PLAYERS];
    uint32_t samples[PLAYERS], sent_action;
} Net;

// Open the transport and resolve the role. On success call net_close even if startup fails.
bool net_open(Net *net, const char *address, uint16_t port, bool local);
// Open a lobby socket. game is borrowed until net_reset or net_close.
bool net_open_lobby(Net *net, Game *game, const char *address, uint16_t port);
// Release one run's resources while retaining the lobby socket.
void net_reset(Net *net);
// Publish pending changes and apply host role restrictions before the next tick.
bool net_sync(Net *net, Session *session);
// Call once after net_open and before pumping the transport.
// Borrow the loaded game until net_close. Clients start with an empty catalog.
// False on role mismatch or startup failure.
bool net_start(Net *net, Game *game, bool loss_test, NetScript script);
void net_close(Net *net);
// Client only. Request a reliable disconnect and service ENet for up to
// timeout_ms to receive its acknowledgment. Call net_close to release transport.
void net_leave(Net *net, unsigned timeout_ms);
// Pass NULL for s on clients. Service bounded work without waiting.
// False indicates a fatal transport or protocol error.
bool net_pump(Net *net, Session *s);
// Send a client sample. A pending GRAB may include the current held
// target in world cells. Return false on invalid input or send failure.
bool net_input(Net *net, Input input, const Origin *drag);
// Cached images are sent automatically while referenced. Explicit requests
// and pushes persist across view changes and coalesce by ID, including
// before registration. The host can target a connected slot or all current
// viewers (slot 0). False for an invalid role, slot, zero, dynamic or known retired ID.
bool net_request_texture(Net *net, TextureId id);
bool net_push_texture(Net *net, int slot, TextureId id);
// Retire a peer and clear its controls if queuing its view fails.
void net_broadcast(Net *net, Session *s);
// Queue final views before announcing the end. Retire viewers that overflow
// their message backlog. False on transport or view encoding failure.
bool net_finish(Net *net, Session *s);
unsigned net_rtt(const Net *net);

#endif
