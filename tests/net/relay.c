// One loopback socket per client preserves a distinct ENet peer at the host.
#define _GNU_SOURCE
#include "link.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    Link trace;
    struct sockaddr_in destination;
    uint64_t highest_sent, reordered, duplicated;
} Direction;

typedef struct Packet {
    struct Packet *next;
    Direction *direction;
    uint64_t due_us, number;
    unsigned copies;
    size_t size;
    uint8_t data[];
} Packet;

static volatile sig_atomic_t stopped;

static void stop(int signum) {
    (void)signum;
    stopped = 1;
}

static uint64_t time_us(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

static bool forward_packet(int fd, Packet *p) {
    Direction *d = p->direction;
    for (unsigned i = 0; i < p->copies; ++i)
        if (sendto(fd, p->data, p->size, 0, (struct sockaddr *)&d->destination,
                   sizeof d->destination) < 0)
            return false;
    d->duplicated += p->copies - 1;
    if (p->number < d->highest_sent)
        ++d->reordered;
    else
        d->highest_sent = p->number;
    return true;
}

static bool relay(int fd, Profile profile, Direction *up, Direction *down) {
    Packet *pending = NULL;
    size_t count = 0;
    uint64_t start = 0;
    struct pollfd socket = {.fd = fd, .events = POLLIN};
    while (!stopped) {
        uint64_t now = time_us();
        if (pending && pending->due_us <= now) {
            if (!forward_packet(fd, pending))
                break;
            Packet *sent = pending;
            pending = pending->next;
            free(sent);
            --count;
            continue;
        }
        uint64_t wait_us = pending ? pending->due_us - now : 100000;
        struct timespec timeout = {wait_us / 1000000, (long)(wait_us % 1000000) * 1000};
        int ready = ppoll(&socket, 1, &timeout, NULL);
        if (ready < 0 && errno != EINTR)
            break;
        if (ready <= 0)
            continue;

        uint8_t data[65536];
        struct sockaddr_in from;
        socklen_t length = sizeof from;
        ssize_t n =
            recvfrom(fd, data, sizeof data, MSG_DONTWAIT, (struct sockaddr *)&from, &length);
        if (n < 0)
            break;
        if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
            continue;
        now = time_us();
        Direction *d = up;
        if (from.sin_port == up->destination.sin_port) {
            if (!down->destination.sin_port)
                continue;
            d = down;
        } else if (!down->destination.sin_port) {
            down->destination = from;
            start = now;
        } else if (from.sin_port != down->destination.sin_port)
            continue;

        Delivery delivery = link_schedule(&d->trace, profile, (now - start) / 1000);
        if (!delivery.copies)
            continue;
        // Keep the short queue ordered by deadline, FIFO on ties. Fail the test
        // on overflow so all observed loss comes from the selected profile.
        if (count >= 256) {
            errno = ENOBUFS;
            break;
        }
        Packet *p = malloc(sizeof *p + (size_t)n);
        if (!p)
            break;
        p->direction = d;
        p->number = d->trace.packets;
        p->copies = delivery.copies;
        p->due_us = now + delivery.delay_us;
        p->size = (size_t)n;
        memcpy(p->data, data, p->size);
        Packet **at = &pending;
        while (*at && (*at)->due_us <= p->due_us)
            at = &(*at)->next;
        p->next = *at;
        *at = p;
        ++count;
    }
    if (!stopped)
        perror("UDP relay");
    while (pending) {
        Packet *p = pending;
        pending = pending->next;
        free(p);
    }
    return stopped;
}

static void report(const char *name, const Direction *d) {
    printf("%s packets=%" PRIu64 " lost=%" PRIu64 " burst=%" PRIu64 " outage=%" PRIu64
           " reordered=%" PRIu64 " duplicated=%" PRIu64 "\n",
           name, d->trace.packets, d->trace.lost, d->trace.burst, d->trace.outage, d->reordered,
           d->duplicated);
}

static bool parse(const char *arg, unsigned max, unsigned *value) {
    if (!*arg || strspn(arg, "0123456789") != strlen(arg))
        return false;
    unsigned long n = strtoul(arg, NULL, 10);
    if (n > max)
        return false;
    *value = (unsigned)n;
    return true;
}

int main(int argc, char **argv) {
    Profile profile = {0};
    unsigned port;
    if ((argc != 5 && argc != 6) || !parse(argv[1], 65535, &port) || !port ||
        !parse(argv[2], 1000, &profile.rtt_ms) || !parse(argv[3], 500, &profile.jitter_ms) ||
        !parse(argv[4], 1000, &profile.loss_per_mille) ||
        (argc == 6 && strcmp(argv[5], "--disrupt"))) {
        fprintf(stderr, "Usage: %s HOST_PORT RTT_MS JITTER_MS LOSS_PER_MILLE [--disrupt]\n",
                argv[0]);
        return EXIT_FAILURE;
    }
    profile.disrupt = argc == 6;
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t length = sizeof local;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&local, length) < 0 ||
        getsockname(fd, (struct sockaddr *)&local, &length) < 0) {
        perror("Open loopback UDP socket");
        if (fd >= 0)
            close(fd);
        return EXIT_FAILURE;
    }
    // Both traces lose a packet even at 0.1% within the short test run.
    Direction up = {.trace.seed = 22, .destination = local}, down = {.trace.seed = 114};
    up.destination.sin_port = htons(port);
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    printf("Listening on UDP %u\n", ntohs(local.sin_port));
    fflush(stdout);
    bool ok = relay(fd, profile, &up, &down);
    report("up", &up);
    report("down", &down);
    close(fd);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
