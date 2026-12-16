#include "link.h"

Delivery link_schedule(Link *link, Profile profile, uint64_t elapsed_ms) {
    // Advance even on drops so changing loss leaves the jitter trace intact.
    link->seed = link->seed * 1664525u + 1013904223u;
    uint64_t n = ++link->packets;
    if (profile.disrupt && elapsed_ms >= 2900 && elapsed_ms < 3150) {
        ++link->outage;
        return (Delivery){0};
    }
    if (profile.disrupt && n >= 60 && n < 66) {
        ++link->burst;
        return (Delivery){0};
    }
    if ((link->seed >> 16) % 1000 < profile.loss_per_mille) {
        ++link->lost;
        return (Delivery){0};
    }

    unsigned jitter = (uint64_t)(link->seed & 0xffff) * (profile.jitter_ms * 1000u) / 65536u;
    Delivery delivery = {1, profile.rtt_ms * 500u + jitter};
    if (profile.disrupt && n == 30)
        delivery.delay_us += 50000; // Let subsequent datagrams overtake this one.
    if (profile.disrupt && n == 45)
        delivery.copies = 2;
    return delivery;
}
