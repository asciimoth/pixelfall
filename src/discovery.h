#ifndef PIXELFALL_DISCOVERY_H
#define PIXELFALL_DISCOVERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { DISCOVERY_LIMIT = 32, DISCOVERY_NAME = 65 };

typedef struct {
    char address[16], name[DISCOVERY_NAME];
    uint16_t port;
    uint64_t expires_ms;
} LanServer;

typedef struct {
    char name[DISCOVERY_NAME];
    bool advertise;
    LanServer servers[DISCOVERY_LIMIT];
    size_t count;

    // The application owns one socket across menu and gameplay VMs.
    const char *broadcast;
    uint16_t port;
    intptr_t fd;
    uint64_t next_ms, earliest_ms;
} Discovery;

struct Lobby;

// Accept 1-64 printable ASCII bytes with at least one non-space character.
bool discovery_valid_name(const char *name);
// Initialize once with a validated IPv4 address (borrowed for the session),
// nonzero UDP port and optional validated name. Defaults to the hostname.
void discovery_init(Discovery *d, const char *broadcast, uint16_t port, const char *name);
// Service the current role without blocking. Pass monotonic milliseconds.
// Failures are logged and retried without interrupting manual connections.
void discovery_poll(struct Lobby *lobby, uint64_t now_ms);
// Release the socket and clear results, retaining local configuration.
void discovery_close(Discovery *d);

#endif
