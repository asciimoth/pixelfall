#ifndef PIXELFALL_LOBBY_H
#define PIXELFALL_LOBBY_H

#include "frame.h"
#include "discovery.h"
#include "messages.h"

// Each endpoint owns one lobby across menu and gameplay VMs. Slots use
// simulation numbering. Only the authority holds remote mode declarations.
enum { LOBBY_MODE = 32, LOBBY_MODES = 256, LOBBY_VALUE = 4096, LOBBY_NAME = 256 };
// Shared by the ENet handshake and LAN announcements.
enum { LOBBY_PROTOCOL = 53 };
typedef enum { ABSENT, WAITING, PLAYER, SPECTATOR } LobbyRole;
typedef enum { OFFLINE, HOSTING, CONNECTING, CONNECTED } LobbyLink;
typedef enum { NO_COMMAND, LISTEN, CONNECT, LOBBY_LEAVE } LobbyCommand;
typedef struct {
    uint8_t bytes[LOBBY_VALUE];
    size_t size;
} LobbyValue;

typedef struct Lobby {
    Discovery discovery;
    char name[LOBBY_NAME], mode[LOBBY_MODE];
    char modes[PLAYERS][LOBBY_MODES]; // Comma-separated identifiers, local list at index zero.
    LobbyRole roles[PLAYERS];
    LobbyLink link;
    int slot; // -1 until the first roster.
    bool coop, playing, returning, changed, dirty, redraw;
    uint64_t seed;
    uint32_t round, stream[PLAYERS], generation[PLAYERS], accepted;
    LobbyValue options, shared, saved, request;
    LobbyCommand command;
    char address[64];
    uint16_t port;
    unsigned kicks;
    const char *notice;
} Lobby;

// Local authority by default. Keep private handoff data and local configuration.
void lobby_reset(Lobby *lobby, const char *notice);
// End a run, retaining connected peers in the waiting room.
void lobby_end(Lobby *lobby);
// Mark a host change for publication and local notification.
void lobby_changed(Lobby *lobby);
// Require four decimal IPv4 octets, as in the interactive address field.
bool lobby_valid_address(const char *address);
// Validate a comma-separated list of ASCII identifiers. Empty items are invalid.
bool lobby_valid_modes(const char *modes);
// True for an exact, case-sensitive match in a valid list.
bool lobby_supports(const char *modes, const char *mode);
// Whether this endpoint should be running gameplay.
bool lobby_active(const Lobby *lobby);
// False for absent slots, incompatible modes or an invalid transition.
bool lobby_assign(Lobby *lobby, int slot, LobbyRole role);

// Caller provides LOBBY_PACKET bytes. Return encoded length for one remote
// member. Waiting peers receive no launch options or gameplay data.
enum { LOBBY_PACKET = 64 + PLAYERS + 2 * LOBBY_VALUE };
size_t lobby_write(const Lobby *lobby, int slot, uint32_t accepted, uint8_t *out);
// Validate a host snapshot before replacing the client's public state.
bool lobby_read(Lobby *lobby, int slot, const uint8_t *data, size_t size);
#endif
