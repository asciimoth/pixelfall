#ifndef PIXELFALL_TEST_LINK_H
#define PIXELFALL_TEST_LINK_H

#include <stdbool.h>
#include <stdint.h>

// Base RTT 0..1000 ms, added one-way jitter 0..500 ms and loss 0..1000
// per thousand datagrams. disrupt adds the scripted faults in link_schedule.
typedef struct {
    unsigned rtt_ms, jitter_ms, loss_per_mille;
    bool disrupt;
} Profile;

// Keep a separate trace per direction. Seed the generator once at startup.
typedef struct {
    uint32_t seed;
    uint64_t packets, lost, burst, outage;
} Link;

typedef struct {
    unsigned copies, delay_us;
} Delivery;

// Schedule one datagram relative to arrival. elapsed_ms starts at the first
// client datagram for both directions. Zero copies means the link dropped it.
Delivery link_schedule(Link *link, Profile profile, uint64_t elapsed_ms);

#endif
