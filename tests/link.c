#include "net/link.h"

#include <assert.h>

int main(void) {
    Link a = {.seed = 22}, b = a;
    Profile wifi = {.rtt_ms = 5, .jitter_ms = 5};
    Profile lossy = wifi;
    lossy.loss_per_mille = 10;
    unsigned min = 7500, max = 0;
    for (int i = 1; i <= 150; ++i) {
        Delivery clean = link_schedule(&a, wifi, 0);
        Delivery noisy = link_schedule(&b, lossy, 0);
        assert(clean.copies == 1 && clean.delay_us >= 2500 && clean.delay_us < 7500);
        if (clean.delay_us < min)
            min = clean.delay_us;
        if (clean.delay_us > max)
            max = clean.delay_us;
        if (i == 25 || i == 128)
            assert(!noisy.copies);
        else
            assert(noisy.copies == 1 && noisy.delay_us == clean.delay_us);
    }
    assert(max - min > 4000 && b.lost == 2);
    assert(!link_schedule(&a, (Profile){.loss_per_mille = 1000}, 0).copies);

    Link link = {0};
    Profile disrupted = {.rtt_ms = 20, .disrupt = true};
    for (int i = 1; i <= 66; ++i) {
        Delivery d = link_schedule(&link, disrupted, 0);
        if (i >= 60 && i < 66)
            assert(!d.copies);
        else {
            assert(d.copies == (i == 45 ? 2u : 1u));
            assert(d.delay_us == (i == 30 ? 60000u : 10000u));
        }
    }
    assert(link_schedule(&link, disrupted, 2899).copies == 1);
    assert(!link_schedule(&link, disrupted, 2900).copies);
    assert(!link_schedule(&link, disrupted, 3149).copies);
    assert(link_schedule(&link, disrupted, 3150).copies == 1);
    assert(link.outage == 2 && link.burst == 6);
    return 0;
}
