#define _DEFAULT_SOURCE
#include "discovery.h"
#include "lobby.h"
#include "log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

enum {
    BEACON_MS = 2000,
    RESPONSE_MS = 250,
    EXPIRE_MS = 3 * BEACON_MS,
    RECEIVE_LIMIT = 32,
    HEADER = 12,
    PACKET = HEADER + LOBBY_NAME - 1 + DISCOVERY_NAME - 1
};

bool discovery_valid_name(const char *name) {
    size_t n = strlen(name);
    if (!n || n >= DISCOVERY_NAME || strspn(name, " ") == n)
        return false;
    for (size_t i = 0; i < n; ++i)
        if (name[i] < ' ' || name[i] > '~')
            return false;
    return true;
}

void discovery_init(Discovery *d, const char *broadcast, uint16_t port, const char *name) {
    *d = (Discovery){.fd = -1, .advertise = true, .broadcast = broadcast, .port = port};
    if (name)
        strcpy(d->name, name);
    else if (gethostname(d->name, sizeof d->name) || !discovery_valid_name(d->name))
        strcpy(d->name, "Pixelfall");
}

void discovery_close(Discovery *d) {
    if (d->fd >= 0)
        close(d->fd);
    d->fd = -1;
    d->count = d->next_ms = d->earliest_ms = 0;
}

static bool open_socket(Discovery *d) {
    // Linux delivers broadcasts to every matching wildcard bind, including
    // other processes on this machine. Unicast replies would reach only one.
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_port = htons(d->port)};
    int yes = 1;
    d->fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    return d->fd >= 0 && !setsockopt(d->fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) &&
           !setsockopt(d->fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes) &&
           !setsockopt(d->fd, IPPROTO_IP, IP_PKTINFO, &yes, sizeof yes) &&
           !bind(d->fd, (struct sockaddr *)&local, sizeof local);
}

static size_t encode(const Lobby *l, uint8_t *packet) {
    if (l->link == OFFLINE)
        return 0;
    size_t game = strlen(l->name), name = strlen(l->discovery.name);
    memcpy(packet, "PFL1", 4);
    frame_put(packet + 4, LOBBY_PROTOCOL, 4);
    frame_put(packet + 8, l->port, 2);
    packet[10] = game;
    packet[11] = name;
    memcpy(packet + HEADER, l->name, game);
    memcpy(packet + HEADER + game, l->discovery.name, name);
    return HEADER + game + name;
}

static void remember(Lobby *l, const uint8_t *packet, size_t n, struct in_addr source,
                     uint64_t now) {
    if (n < HEADER || memcmp(packet, "PFL1", 4) || frame_get(packet + 4, 4) != LOBBY_PROTOCOL)
        return;
    uint16_t port = frame_get(packet + 8, 2);
    size_t game = packet[10], name = packet[11];
    if (!port || n != HEADER + game + name || game != strlen(l->name) ||
        memcmp(packet + HEADER, l->name, game) || name >= DISCOVERY_NAME)
        return;
    LanServer server = {.port = port, .expires_ms = now + EXPIRE_MS};
    memcpy(server.name, packet + HEADER + game, name);
    if (strlen(server.name) != name || !discovery_valid_name(server.name) ||
        !inet_ntop(AF_INET, &source, server.address, sizeof server.address))
        return;
    Discovery *d = &l->discovery;
    for (size_t i = 0; i < d->count; ++i) {
        LanServer *known = &d->servers[i];
        if (known->port != port || strcmp(known->address, server.address))
            continue;
        if (strcmp(known->name, server.name))
            l->changed = l->redraw = true;
        *known = server;
        return;
    }
    if (d->count < DISCOVERY_LIMIT) {
        d->servers[d->count++] = server;
        l->changed = l->redraw = true;
    }
}

static void expire(Lobby *l, uint64_t now) {
    Discovery *d = &l->discovery;
    size_t kept = 0;
    for (size_t i = 0; i < d->count; ++i)
        if (d->servers[i].expires_ms > now)
            d->servers[kept++] = d->servers[i];
    if (kept != d->count) {
        d->count = kept;
        l->changed = l->redraw = true;
    }
}

static bool broadcast(const Discovery *d, const uint8_t *packet, size_t n) {
    struct sockaddr_in dest = {.sin_family = AF_INET, .sin_port = htons(d->port)};
    inet_pton(AF_INET, d->broadcast, &dest.sin_addr);
    bool sent = sendto(d->fd, packet, n, 0, (struct sockaddr *)&dest, sizeof dest) >= 0;
    // A successful LAN send need not reach any socket on this machine.
    // Mirror probes as well as announcements so local replies are prompt.
    uint32_t loopback = htonl(0x7fffffff); // 127.255.255.255
    if (dest.sin_addr.s_addr == loopback)
        return sent;
    dest.sin_addr.s_addr = loopback;
    return sendto(d->fd, packet, n, 0, (struct sockaddr *)&dest, sizeof dest) >= 0 || sent;
}

static ssize_t receive(int fd, uint8_t *packet, size_t capacity, struct in_addr *source) {
    struct sockaddr_in from;
    struct iovec data = {.iov_base = packet, .iov_len = capacity};
    _Alignas(struct cmsghdr) uint8_t control[CMSG_SPACE(sizeof(struct in_pktinfo))];
    struct msghdr msg = {.msg_name = &from,
                         .msg_namelen = sizeof from,
                         .msg_iov = &data,
                         .msg_iovlen = 1,
                         .msg_control = control,
                         .msg_controllen = sizeof control};
    ssize_t n = recvmsg(fd, &msg, 0);
    if (n <= 0)
        return n;
    *source = from.sin_addr;
    // A locally delivered LAN broadcast and its loopback copy refer to one
    // host. Use the receiving interface's own address to recognize the former.
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            struct in_pktinfo info;
            memcpy(&info, CMSG_DATA(c), sizeof info);
            if (source->s_addr == info.ipi_spec_dst.s_addr)
                source->s_addr = htonl(INADDR_LOOPBACK);
        }
    }
    return n;
}

void discovery_poll(Lobby *l, uint64_t now) {
    Discovery *d = &l->discovery;
    bool host = l->link == HOSTING && d->advertise;
    if (!l->coop || (!host && (l->link != OFFLINE || l->playing))) {
        discovery_close(d);
        return;
    }
    if (d->fd < 0) {
        if (now < d->next_ms)
            return;
        if (!open_socket(d)) {
            log_write(LOG_WARN, "Cannot open LAN discovery on UDP %u: %s", d->port,
                      strerror(errno));
            discovery_close(d);
            d->next_ms = now + BEACON_MS;
            return;
        }
    }
    expire(l, now);
    uint8_t packet[PACKET + 1]; // One extra byte rejects oversized datagrams.
    for (int i = 0; i < RECEIVE_LIMIT; ++i) {
        struct in_addr source;
        ssize_t n = receive(d->fd, packet, sizeof packet, &source);
        if (n < 0)
            break;
        if (host && !n)
            d->next_ms = d->earliest_ms;
        else if (!host && n)
            remember(l, packet, n, source, now);
    }
    if (now >= d->next_ms) {
        size_t n = encode(l, packet);
        if (!broadcast(d, packet, n))
            log_write(LOG_WARN, "Cannot broadcast LAN discovery: %s", strerror(errno));
        d->next_ms = now + (host ? BEACON_MS : EXPIRE_MS);
        d->earliest_ms = now + RESPONSE_MS;
    }
}
