#include "encode.h"
#include "../tests/demo.h"
#include "../tests/stream_check.h"

#include <stdio.h>
#include <stdlib.h>
#include <zstd.h>

static const int intervals[] = {0, 1, 2, 4}; // Zero selects the live cadence with prompt ACKs.
enum { TICKS = 360, RATES = sizeof intervals / sizeof *intervals, CLIENTS = 2 };

typedef struct {
    StreamSender base;
    StreamView client;
    size_t join, live, peak, direct;
    unsigned views, repeats;
} Link;

static bool update(Link *link, const Session *host, int slot, int interval, uint8_t *raw,
                   uint8_t *packet, size_t capacity) {
    uint64_t tick = host->verified;
    uint32_t accepted = host->controls[slot].accepted;
    const StreamState *prior = &link->base.view.state;
    if (!interval)
        interval = link->base.motion ? 1 : 2;
    if (tick && tick < TICKS && tick - prior->frame.tick < (unsigned)interval &&
        prior->accepted == accepted)
        return true;
    const Snapshot *view = session_view(host, UINT64_MAX);
    size_t used = stream_write(&link->base, view, slot, accepted, tick, raw, STREAM_BYTES);
    if (!used)
        return false;
    if (tick) {
        size_t direct = ZSTD_compress(packet, capacity, raw, used, STREAM_COMPRESSION);
        if (ZSTD_isError(direct))
            return false;
        link->direct += direct + 1;
        link->repeats += used == STREAM_HEADER;
    }
    size_t n = encode_packet(raw, used, packet, capacity);
    if (!n || encode_read(raw, STREAM_BYTES, packet, n) != used ||
        !stream_read(&link->client, slot, (StreamLimits){0, tick, accepted}, raw, used))
        return false;
    check_view(&link->client, view, slot);
    ++n; // Include the message type.
    if (!tick)
        link->join = n;
    else {
        ++link->views;
        link->live += n;
        if (n > link->peak)
            link->peak = n;
    }
    return true;
}

int main(void) {
    size_t capacity = 1 + ZSTD_compressBound(STREAM_BYTES);
    Session *host = calloc(1, sizeof *host);
    Link *links = calloc(RATES * CLIENTS, sizeof *links);
    uint8_t *raw = malloc(STREAM_BYTES), *packet = malloc(capacity);
    int result = EXIT_FAILURE;
    if (!host || !links || !raw || !packet)
        goto done;
    if (!demo_room(host, ROOM_SEED, false, ON_DEMAND, true) || !session_beam(host))
        goto done;

    // Same simulation for every encoder. One peer cuts the burning beam,
    // the other hovers over the eastern dunes.
    host->world.players[2] =
        (Player){.x = 2820 * SUBCELL, .y = 320 * SUBCELL, .spawned = true, .flying = true};
    sim_commit(&host->world, false);
    session_start(host);
    for (int tick = 0; tick <= TICKS; ++tick) {
        if (tick) {
            if (!session_beam_demo(host) ||
                !session_input(host, 2, (Input){.radius = 1, .controls = HIDE_CURSOR}) ||
                !session_seal(host))
                goto done;
        }
        for (int i = 0; i < RATES * CLIENTS; ++i)
            if (!update(&links[i], host, 1 + i % CLIENTS, intervals[i / CLIENTS], raw, packet,
                        capacity))
                goto done;
    }
    double rate = 8.0 * HZ / TICKS / 1000;
    printf("Client cache %zu bytes, display history %zu bytes, decode buffer %d bytes\n",
           sizeof(StreamView), sizeof(StreamHistory), STREAM_BYTES);
    for (int i = 0; i < RATES * CLIENTS; ++i) {
        Link *l = &links[i];
        int interval = intervals[i / CLIENTS];
        if (interval)
            printf("%2d Hz ", HZ / interval);
        else
            printf(" Auto ");
        printf("%s: join %zu bytes, %u views, live %.1f kbit/s, peak %zu bytes, "
               "%u repeats, direct Zstd %.1f kbit/s\n",
               i % CLIENTS ? "dunes" : "beam ", l->join, l->views, l->live * rate, l->peak,
               l->repeats, l->direct * rate);
    }
    result = EXIT_SUCCESS;
done:
    if (host)
        session_close(host);
    free(packet);
    free(raw);
    free(links);
    free(host);
    return result;
}
