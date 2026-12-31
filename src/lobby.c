#include "lobby.h"
#include "binary.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <string.h>

void lobby_changed(Lobby *l) {
    l->dirty = l->changed = l->redraw = true;
}

void lobby_end(Lobby *l) {
    l->playing = l->returning = false;
    l->mode[0] = 0;
    l->options.size = l->shared.size = l->request.size = 0;
    for (int i = 0; i < PLAYERS; ++i)
        if (l->roles[i]) {
            l->roles[i] = WAITING;
            ++l->generation[i];
        }
    lobby_changed(l);
}

void lobby_reset(Lobby *l, const char *notice) {
    l->link = OFFLINE;
    l->slot = 0;
    l->roles[0] = WAITING;
    for (int i = 1; i < PLAYERS; ++i) {
        l->roles[i] = ABSENT;
        l->modes[i][0] = 0;
    }
    l->kicks = 0;
    l->notice = notice;
    l->command = NO_COMMAND;
    lobby_end(l);
}

bool lobby_valid_address(const char *address) {
    struct in_addr ip;
    return address && inet_pton(AF_INET, address, &ip) == 1;
}

static bool valid_mode(const char *mode, size_t n) {
    return n && n < LOBBY_MODE &&
           strspn(mode, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") == n;
}

bool lobby_valid_modes(const char *modes) {
    if (strlen(modes) >= LOBBY_MODES)
        return false;
    for (;;) {
        size_t n = strcspn(modes, ",");
        if (!valid_mode(modes, n))
            return false;
        if (!modes[n])
            return true;
        modes += n + 1;
    }
}

bool lobby_supports(const char *modes, const char *mode) {
    size_t n = strlen(mode);
    if (!valid_mode(mode, n))
        return false;
    while (*modes) {
        size_t count = strcspn(modes, ",");
        if (count == n && !memcmp(mode, modes, n))
            return true;
        modes += count;
        if (*modes)
            ++modes;
    }
    return false;
}

bool lobby_active(const Lobby *l) {
    return l->slot >= 0 && l->roles[l->slot] >= PLAYER && !l->returning;
}

bool lobby_assign(Lobby *l, int slot, LobbyRole role) {
    if (l->slot || !l->playing || (unsigned)slot >= PLAYERS || !l->roles[slot] || role < WAITING ||
        role > SPECTATOR || (!slot && role == WAITING) ||
        (role != WAITING && !lobby_supports(l->modes[slot], l->mode)))
        return false;
    if (l->roles[slot] != role) {
        l->roles[slot] = role;
        ++l->generation[slot];
        lobby_changed(l);
    }
    return true;
}

enum { HEADER = 31 + PLAYERS };

size_t lobby_write(const Lobby *l, int slot, uint32_t accepted, uint8_t *out) {
    bool active = l->roles[slot] >= PLAYER;
    size_t mode = strlen(l->mode);
    size_t options = active ? l->options.size : 0;
    size_t shared = active || !l->playing ? l->shared.size : 0;
    frame_put(out, l->seed, 8);
    frame_put(out + 8, l->round, 4);
    frame_put(out + 12, l->generation[slot], 4);
    frame_put(out + 16, accepted, 4);
    frame_put(out + 20, options, 2);
    frame_put(out + 22, shared, 2);
    out[24] = mode;
    out[25] = slot;
    out[26] = l->playing;
    frame_put(out + 27, l->stream[slot], 4);
    for (int i = 0; i < PLAYERS; ++i)
        out[31 + i] = l->roles[i];
    memcpy(out + HEADER, l->mode, mode);
    memcpy(out + HEADER + mode, l->options.bytes, options);
    memcpy(out + HEADER + mode + options, l->shared.bytes, shared);
    return HEADER + mode + options + shared;
}

bool lobby_read(Lobby *l, int slot, const uint8_t *data, size_t size) {
    if (slot <= 0 || slot >= PLAYERS || size < HEADER || data[25] != slot || data[26] > 1)
        return false;
    size_t options = frame_get(data + 20, 2), shared = frame_get(data + 22, 2);
    size_t mode = data[24];
    if (mode >= LOBBY_MODE || options > LOBBY_VALUE || shared > LOBBY_VALUE ||
        size != HEADER + mode + options + shared || (!!mode != data[26]))
        return false;
    const uint8_t *roles = data + 31;
    if (!roles[slot] || !roles[0] || (mode && roles[0] < PLAYER))
        return false;
    if (roles[slot] == WAITING && (options || (mode && shared)))
        return false;
    for (int i = 0; i < PLAYERS; ++i)
        if (roles[i] > (mode ? SPECTATOR : WAITING))
            return false;
    char name[LOBBY_MODE] = {0};
    memcpy(name, data + HEADER, mode);
    if (mode && !valid_mode(name, mode))
        return false;
    if (roles[slot] >= PLAYER && !lobby_supports(l->modes[0], name))
        return false;
    const uint8_t *values = data + HEADER + mode;
    if ((options && !binary_valid((MessageSpan){values, options})) ||
        (shared && !binary_valid((MessageSpan){values + options, shared})))
        return false;
    if (l->generation[slot] != frame_get(data + 12, 4))
        l->request.size = 0;
    l->link = CONNECTED;
    l->slot = slot;
    l->notice = NULL;
    l->seed = frame_get(data, 8);
    l->round = frame_get(data + 8, 4);
    l->generation[slot] = frame_get(data + 12, 4);
    l->stream[slot] = frame_get(data + 27, 4);
    l->accepted = frame_get(data + 16, 4);
    l->playing = !!mode;
    strcpy(l->mode, name);
    for (int i = 0; i < PLAYERS; ++i)
        l->roles[i] = roles[i];
    l->options.size = options;
    l->shared.size = shared;
    memcpy(l->options.bytes, values, options);
    memcpy(l->shared.bytes, values + options, shared);
    l->changed = l->redraw = true;
    return true;
}
