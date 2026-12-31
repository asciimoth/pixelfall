#include "discovery.h"
#include "lobby.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <unistd.h>
#endif
#include <assert.h>
#include <string.h>

// Reserve a unique UDP port, then exercise real broadcasts entirely on loopback.
static intptr_t reserve(uint16_t *port) {
    intptr_t fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in address = {.sin_family = AF_INET};
    socklen_t len = sizeof address;
    assert(fd >= 0);
#ifdef _WIN32
    int yes = 1;
    int result = setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&yes, sizeof yes);
    assert(!result);
#endif
    assert(!bind(fd, (struct sockaddr *)&address, len));
    assert(!getsockname(fd, (struct sockaddr *)&address, &len));
    *port = ntohs(address.sin_port);
    return fd;
}

static void release(intptr_t fd) {
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

static void exchange(const char *destination) {
    uint16_t port;
    intptr_t fd = reserve(&port);
    Lobby host = {.coop = true, .name = "Open Sky", .link = HOSTING, .port = 65535};
    Lobby peer = {.coop = true, .name = "Open Sky"};
    Lobby second = {.coop = true, .name = "Open Sky"};
    discovery_init(&host.discovery, destination, port, "Test room");
    discovery_init(&peer.discovery, destination, port, NULL);
    discovery_init(&second.discovery, destination, port, NULL);
    assert(discovery_valid_name(peer.discovery.name));
    discovery_poll(&host, 0);
    assert(host.discovery.fd < 0);
    release(fd);
    discovery_poll(&host, 2000);
    assert(host.discovery.fd >= 0);

    // Both peers missed the initial announcement. Their empty probes should
    // elicit one reply before the periodic timer comes due.
    discovery_poll(&peer, 2010);
    discovery_poll(&second, 2020);
    discovery_poll(&host, 2030);
    discovery_poll(&peer, 2040);
    assert(!peer.discovery.count);
    discovery_poll(&host, 2250);
    discovery_poll(&peer, 2250);
    discovery_poll(&second, 2250);
    Discovery *d = &peer.discovery;
    assert(d->count == 1 && second.discovery.count == 1);
    assert(peer.changed && peer.redraw && !peer.dirty);
    assert(!strcmp(d->servers[0].name, "Test room") && d->servers[0].port == 65535);
    assert(!strcmp(d->servers[0].address, "127.0.0.1"));
    peer.changed = peer.redraw = false;

    // No new request. An in-game host still refreshes the same entry.
    host.playing = true;
    discovery_poll(&host, 4250);
    discovery_poll(&peer, 4250);
    assert(d->count == 1 && !peer.changed && !peer.redraw);
    host.discovery.advertise = false;
    discovery_poll(&host, 4300);
    assert(host.discovery.fd < 0);
    discovery_poll(&peer, 10249);
    assert(d->count == 1);
    discovery_poll(&host, 10249);
    discovery_poll(&peer, 10250);
    assert(!d->count && peer.changed && peer.redraw);
    host.discovery.advertise = true;
    discovery_poll(&host, 10251);
    discovery_poll(&peer, 10251);
    assert(d->count == 1);
    peer.link = CONNECTING;
    discovery_poll(&peer, 10252);
    assert(!d->count && d->fd < 0);
    peer.link = OFFLINE;
    peer.playing = true;
    discovery_poll(&peer, 10253);
    assert(d->fd < 0);
    peer.playing = peer.coop = false;
    discovery_poll(&peer, 10254);
    assert(d->fd < 0);
    discovery_close(&host.discovery);
    discovery_close(&second.discovery);
    discovery_close(d);
}

static void filtering(void) {
    uint16_t port;
    intptr_t fd = reserve(&port);
    release(fd);
    Lobby peer = {.coop = true, .name = "Sky"};
    Discovery *d = &peer.discovery;
    discovery_init(d, "127.255.255.255", port, NULL);
    discovery_poll(&peer, 0);
    struct sockaddr_in dest = {
        .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    uint8_t packet[] = "PFL1....XX..SkyRoom";
    frame_put(packet + 4, LOBBY_PROTOCOL, 4);
    packet[10] = 3;
    packet[11] = 4;
    size_t size = sizeof packet - 1;
    for (size_t i = 1; i <= sizeof packet; ++i) {
        if (i != size)
            assert(sendto(d->fd, (const char *)packet, i, 0, (struct sockaddr *)&dest,
                          sizeof dest) == (int)i);
    }
    // Invalid magic, protocol, field lengths, game name and display name.
    const size_t offsets[] = {0, 4, 10, 11, 12, 15, 16};
    for (size_t i = 0; i < sizeof offsets / sizeof *offsets; ++i) {
        uint8_t *byte = packet + offsets[i], save = *byte;
        *byte = i == 5 ? 0 : '\n';
        assert(sendto(d->fd, (const char *)packet, size, 0, (struct sockaddr *)&dest,
                      sizeof dest) == (int)size);
        *byte = save;
    }
    discovery_poll(&peer, 1);
    assert(!d->count);
    for (int i = 0; i <= DISCOVERY_LIMIT + 1; ++i) {
        frame_put(packet + 8, i, 2);
        assert(sendto(d->fd, (const char *)packet, size, 0, (struct sockaddr *)&dest,
                      sizeof dest) == (int)size);
        discovery_poll(&peer, 2);
    }
    assert(d->count == DISCOVERY_LIMIT && d->servers[0].port == 1);
    assert(d->servers[DISCOVERY_LIMIT - 1].port == DISCOVERY_LIMIT);
    discovery_close(d);
}

int main(void) {
#ifdef _WIN32
    WSADATA data;
    int result = WSAStartup(MAKEWORD(2, 2), &data);
    assert(!result);
#endif
    assert(!discovery_valid_name("") && !discovery_valid_name("   "));
    assert(!discovery_valid_name("a\nb") && discovery_valid_name("One Two"));
    char name[DISCOVERY_NAME + 1];
    memset(name, 'x', sizeof name);
    name[DISCOVERY_NAME] = 0;
    assert(!discovery_valid_name(name));
    name[DISCOVERY_NAME - 1] = 0;
    assert(discovery_valid_name(name));
    exchange("127.255.255.255");
    // A successful unicast reaches only one socket. The independent loopback
    // broadcast must still deliver requests and beacons to every local peer.
    exchange("127.0.0.1");
    filtering();
#ifdef _WIN32
    WSACleanup();
#endif
}
