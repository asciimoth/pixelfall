#ifndef PIXELFALL_NET_ENET_H
#define PIXELFALL_NET_ENET_H

#include "session.h"
#include <enet/enet.h>

// One transport per process. Close after successful open. A NULL address listens.
// In local mode, try to listen on loopback and join there if the port is busy.
// On success server is non-NULL only for a client.
// Counters count application payload only. ENet owns packet storage after send.
typedef struct {
    ENetHost *host;
    ENetPeer *server;
    bool ready[PLAYERS], ending, loss_test, script;
    int slot;
    uint64_t join_limit; // Latest acceptable starting tick. Zero allows any tick.
    uint64_t bytes, requested, end_tick, repairs, dropped;
} Net;

bool net_open(Net *net, const char *address, uint16_t port, bool loss_test, bool local,
              bool script);
void net_close(Net *net);
// Service bounded work without waiting. False indicates a fatal transport or protocol error.
bool net_pump(Net *net, Session *s);
// True once any client has acknowledged the host's initial scene.
bool net_has_peer(const Net *net);
bool net_input(Net *net, Input input);
bool net_broadcast(Net *net, const Session *s);
// Announce the final tick. Continue serving repairs until clients disconnect.
bool net_finish(Net *net, uint64_t tick);
unsigned net_rtt(const Net *net);

#endif
