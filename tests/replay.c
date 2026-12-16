#include "session.h"

#include <assert.h>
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

int main(void) {
    int ticks = getenv("PIXELFALL_LONG_TEST") ? 10000 : 200;
    Session *s = malloc(sizeof *s);
    FILE *file = tmpfile();
    assert(file && s);
    session_init(s, 72);
    assert(session_header(s, file, true));
    for (int i = 0; i < ticks; ++i) {
        if (i % 100 == 5)
            assert(session_input(s, 1, (Input){i % ROOM_W, 127, CUT, 5, i / 100 + 1}));
        assert(session_seal(s) && session_save(s, file));
    }
    assert(session_finish(file));
    uint64_t digest = s->world.digest;
    for (int draw_period = 1; draw_period <= 4; draw_period += 3) {
        rewind(file);
        assert(session_header(s, file, false));
        bool done = false;
        for (int i = 1; i <= ticks; ++i) {
            assert(session_load(s, file, &done) && !done);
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
    flip_byte(file, ftell(file) - 1);
    assert(session_header(s, file, false));
    assert(!session_load(s, file, &done) && !done);
    assert(session_view(s, UINT64_MAX)->frame.tick == 0);

    // Alter the rules fingerprint, then try a truncated record.
    flip_byte(file, 4);
    assert(!session_header(s, file, false));
    fclose(file);
    file = tmpfile();
    assert(file);
    int result = fputc(9, file);
    assert(result != EOF);
    rewind(file);
    session_init(s, 72);
    assert(!session_load(s, file, &done));
    fclose(file);
    free(s);
    return 0;
}
