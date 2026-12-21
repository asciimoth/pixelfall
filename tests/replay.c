#include "demo.h"
#include "session.h"
#include "frontier.h"

#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>

static void flip_byte(FILE *file, long offset) {
    int result = fseek(file, offset, SEEK_SET);
    assert(!result);
    int byte = fgetc(file);
    result = fseek(file, offset, SEEK_SET);
    assert(byte != EOF && !result);
    result = fputc(byte ^ 1, file);
    assert(result != EOF);
    rewind(file);
}

static void record_boundaries(Session *s) {
    FILE *file = tmpfile();
    assert(file && demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(session_header(s, file, true));
    long first = ftell(file);
    assert(first > 0 && session_record(s, file));
    long end = ftell(file);
    assert(end > first && !session_header(s, file, true));
    long position = ftell(file);
    assert(position == end);

    rewind(file);
    assert(session_header(s, file, false));
    bool done;
    assert(session_load(s, file, &done) && !done);
    uint64_t digest = s->world.digest;

    // A complete frame cannot be replayed at the wrong tick, and physical EOF
    // is only a clean end after the explicit terminator.
    int result = fseek(file, first, SEEK_SET);
    assert(!result);
    assert(!session_load(s, file, &done) && !done);
    result = fseek(file, end, SEEK_SET);
    assert(!result);
    assert(!session_load(s, file, &done) && !done);
    result = fseek(file, end, SEEK_SET);
    assert(!result && session_finish(file));
    result = fseek(file, end, SEEK_SET);
    assert(!result);
    assert(session_load(s, file, &done) && done);

    // A terminator followed by data is invalid even after a verified frame.
    result = fputc(1, file); // The preceding read reached EOF.
    assert(result == 1);
    result = fseek(file, end, SEEK_SET);
    assert(!result);
    assert(!session_load(s, file, &done) && !done);
    assert(s->world.tick == 1 && s->world.digest == digest);
    assert(s->verified == 1 && session_view(s, UINT64_MAX)->frame.tick == 1);
    session_close(s);
    fclose(file);
}

// A delayed request produces empty replies before any tile changes. Moving
// one of those replies to the next frame must still fail verification.
static void completion_tick(Session *s) {
    FILE *file = tmpfile();
    assert(file && demo_room(s, ROOM_SEED, true, SLOW_CHUNKS, true));
    assert(frontier_open(s) && session_header(s, file, true));
    for (int i = 0; i < 3; ++i) {
        assert(session_input(s, 0, (Input){.radius = 1}));
        assert(session_record(s, file));
    }
    assert(s->world.map_tick == 3);
    long progress = ftell(file) - TILES * 8 - 8;
    assert(session_finish(file));
    // Progress outside [last completion, next tick] must fail before stepping.
    // Retry the same record after each failure, without rebuilding the world.
    rewind(file);
    assert(session_header(s, file, false));
    bool done;
    for (int i = 0; i < 2; ++i)
        assert(session_load(s, file, &done) && !done);
    long third = ftell(file);
    uint64_t digest = s->world.digest;
    const int completions[] = {1, 4, 3};
    for (size_t i = 0; i < sizeof completions / sizeof *completions; ++i) {
        int result = fseek(file, progress, SEEK_SET);
        assert(!result);
        result = fputc(completions[i], file);
        assert(result == completions[i]);
        result = fseek(file, third, SEEK_SET);
        assert(!result);
        bool valid = completions[i] == 3;
        assert(session_load(s, file, &done) == valid && !done);
        if (!valid)
            assert(s->verified == 2 && s->world.tick == 2 && s->world.digest == digest);
    }
    assert(s->verified == 3);

    flip_byte(file, progress); // 3 becomes 2, still in the valid range.
    assert(session_header(s, file, false));
    assert(session_load(s, file, &done) && !done);
    assert(session_load(s, file, &done) && !done);
    assert(!session_load(s, file, &done) && !done);
    assert(s->verified == 2);
    session_close(s);
    fclose(file);
}

// Client confirmations alone cannot detect a stamp applied twice by the host.
// The four-peer Wi-Fi demo issues two numbered cuts per player.
static bool check_demo(Session *s, FILE *file) {
    uint32_t actions[PLAYERS] = {0};
    // Inspect sealed world inputs, including actions outside the host's view.
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    s->world.textures = demo_textures();
    if (!session_header(s, file, false))
        return false;
    for (;;) {
        bool done;
        if (!session_load(s, file, &done))
            return false;
        if (done)
            break;
        const Frame *frame = &session_view(s, UINT64_MAX)->frame;
        for (int i = 0; i < PLAYERS; ++i) {
            Input in = frame->slots[i];
            if (!in.action)
                continue;
            ++actions[i];
            if (in.tool != CUT || in.action != actions[i]) {
                fprintf(stderr, "Unexpected action %u for player %d at tick %" PRIu64 "\n",
                        in.action, i + 1, frame->tick);
                return false;
            }
        }
    }
    for (int i = 0; i < PLAYERS; ++i) {
        if (actions[i] != 2) {
            fprintf(stderr, "Expected two cuts for player %d, got %u\n", i + 1, actions[i]);
            return false;
        }
    }
    return true;
}

int main(int argc, char **argv) {
    int ticks = getenv("PIXELFALL_LONG_TEST") ? 10000 : 200;
    Session *s = malloc(sizeof *s);
    if (argc == 2) {
        FILE *demo = fopen(argv[1], "rb");
        bool ok = s && demo && check_demo(s, demo);
        if (s && demo)
            session_close(s);
        if (demo)
            fclose(demo);
        free(s);
        return ok ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    FILE *file = tmpfile();
    assert(file && s);
    record_boundaries(s);
    completion_tick(s);
    assert(demo_room(s, 72, false, ON_DEMAND, true));
    assert(session_header(s, file, true));
    for (int i = 0; i < ticks; ++i) {
        // Include a pending oil reaction and flight in both playback schedules.
        if (i == 0) {
            assert(session_input(s, 0,
                                 (Input){.radius = 1,
                                         .tool = TOGGLE_FLIGHT,
                                         .action = 1,
                                         .controls = MOVE_UP | WALK_RIGHT}));
            assert(session_input(s, 2, (Input){420, SURFACE_Y + 220, POUR_OIL, 5, 1, 0}));
            assert(session_input(s, 3, (Input){420, SURFACE_Y + 220, IGNITE, 1, 1, 0}));
        }
        if (i == 40)
            assert(session_input(s, 0, (Input){.radius = 1, .tool = TOGGLE_FLIGHT, .action = 2}));
        if (i % 100 == 5)
            assert(
                session_input(s, 1, (Input){i % ROOM_W, SURFACE_Y + 127, CUT, 5, i / 100 + 1, 0}));
        assert(session_record(s, file));
    }
    assert(session_finish(file));
    uint64_t digest = s->world.digest;
    for (int draw_period = 1; draw_period <= 4; draw_period += 3) {
        rewind(file);
        assert(session_header(s, file, false));
        bool done = false;
        for (int i = 1; i <= ticks; ++i) {
            assert(session_load(s, file, &done) && !done);
            if (i == 1)
                assert(s->world.tiles[sim_tile(420, SURFACE_Y + 220)].fuses > 0);
            assert(s->world.players[0].flying == (i <= 40));
            if (!(i % draw_period))
                assert(session_view(s, i)->frame.tick == (uint64_t)(i > DELAY ? i - DELAY : 0));
        }
        assert(session_load(s, file, &done) && done && s->world.digest == digest);
    }
    // A corrupt tile hash must not publish the frame, even if its digest matches.
    rewind(file);
    assert(session_header(s, file, false));
    bool done = false;
    assert(session_load(s, file, &done) && !done);
    long end = ftell(file);
    flip_byte(file, end - 1);
    assert(session_header(s, file, false));
    assert(!session_load(s, file, &done) && !done);
    assert(session_view(s, UINT64_MAX)->frame.tick == 0);

    // Corrupt just the frame digest. A failed step cannot be published or saved.
    flip_byte(file, end - 1);
    flip_byte(file, end - TILES * 8 - 1);
    assert(session_header(s, file, false));
    assert(!session_load(s, file, &done) && !done);
    assert(!session_view(s, UINT64_MAX)->frame.tick && !session_seal(s));
    assert(!session_record(s, file));

    // Alter the rules fingerprint, then try a truncated record.
    flip_byte(file, 4);
    assert(!session_header(s, file, false));
    fclose(file);
    file = tmpfile();
    assert(file);
    int result = fputc(9, file);
    assert(result != EOF);
    rewind(file);
    session_close(s);
    assert(demo_room(s, 72, false, ON_DEMAND, true));
    assert(!session_load(s, file, &done));
    // Reject an oversized frame before reading its payload into the record.
    rewind(file);
    const uint8_t oversized[] = {FRAME_BYTES + 1, 0};
    size_t written = fwrite(oversized, 1, sizeof oversized, file);
    assert(written == sizeof oversized);
    rewind(file);
    bool loaded = session_load(s, file, &done);
    long consumed = ftell(file);
    assert(!loaded && consumed == 1);
    fclose(file);
    session_close(s);
    free(s);
    return 0;
}
