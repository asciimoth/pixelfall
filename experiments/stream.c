#include "stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <zstd.h>

enum { TICKS = 360, RATES = 3, CLIENTS = 2 };

typedef struct {
    StreamView base;
    size_t join, live, peak;
} Link;

static bool update(Link *link, const Session *host, int slot, int interval, uint8_t *raw,
                   uint8_t *packet, size_t capacity) {
    uint64_t tick = host->verified;
    uint32_t accepted = host->controls[slot].accepted;
    const StreamState *prior = &link->base.state;
    if (tick && tick < TICKS && tick - prior->frame.tick < (unsigned)interval &&
        prior->accepted == accepted)
        return true;
    size_t used = stream_write(&link->base, session_view(host, UINT64_MAX), slot, accepted, tick,
                               raw, STREAM_BYTES);
    if (!used)
        return false;
    size_t n = ZSTD_compress(packet, capacity, raw, used, STREAM_COMPRESSION);
    if (ZSTD_isError(n))
        return false;
    ++n; // Include the message type, as for the command batches below.
    if (!tick)
        link->join = n;
    else {
        link->live += n;
        if (n > link->peak)
            link->peak = n;
    }
    return true;
}

int main(void) {
    size_t capacity = ZSTD_compressBound(STREAM_BYTES);
    Session *host = calloc(1, sizeof *host);
    Link *links = calloc(RATES * CLIENTS, sizeof *links);
    uint8_t *raw = malloc(STREAM_BYTES), *packet = malloc(capacity);
    int result = EXIT_FAILURE;
    if (!host || !links || !raw || !packet)
        goto done;
    session_init(host, ROOM_SEED);
    if (!session_beam(host))
        goto done;

    // Same simulation for every encoder. One peer cuts the burning beam,
    // the other hovers over the eastern dunes.
    host->world.players[2] =
        (Player){.x = 2820 * SUBCELL, .y = 320 * SUBCELL, .spawned = true, .flying = true};
    sim_commit(&host->world, false);
    session_start(host);
    size_t commands = 0;
    for (int tick = 0; tick <= TICKS; ++tick) {
        if (tick) {
            if (!session_beam_demo(host) ||
                !session_input(host, 2, (Input){.radius = 1, .controls = HIDE_CURSOR}) ||
                !session_seal(host))
                goto done;
            uint8_t batch[BATCH_BYTES];
            const Record *records[3];
            int count = tick < 3 ? tick : 3;
            for (int i = 0; i < count; ++i)
                records[i] = session_find(host, tick - count + i + 1);
            size_t n = session_pack(batch, records, count);
            if (!n)
                goto done;
            commands += 1 + n;
        }
        for (int i = 0; i < RATES * CLIENTS; ++i)
            if (!update(&links[i], host, 1 + i % CLIENTS, 1 << (i / CLIENTS), raw, packet,
                        capacity))
                goto done;
    }
    double rate = 8.0 * HZ / TICKS / 1000;
    printf("Client cache %zu bytes, decode buffer %d bytes\n", sizeof(StreamView), STREAM_BYTES);
    printf("Commands per peer %.1f kbit/s\n", commands * rate);
    for (int i = 0; i < RATES * CLIENTS; ++i) {
        Link *l = &links[i];
        printf("%2d Hz %s: join %zu bytes, live %.1f kbit/s, peak %zu bytes\n", HZ >> (i / CLIENTS),
               i % CLIENTS ? "dunes" : "beam ", l->join, l->live * rate, l->peak);
    }
    result = EXIT_SUCCESS;
done:
    if (host)
        rigid_close(&host->world);
    free(packet);
    free(raw);
    free(links);
    free(host);
    return result;
}
