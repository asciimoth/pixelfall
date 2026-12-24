#ifndef PIXELFALL_CONSOLE_H
#define PIXELFALL_CONSOLE_H

#include "game_local.h"

enum { CONSOLE_BYTES = 4096, CONSOLE_LINES = 256, CONSOLE_HISTORY = 64, CONSOLE_QUEUE = 16 };
typedef enum {
    CONSOLE_INPUT,
    CONSOLE_RESULT,
    CONSOLE_PRINT,
    CONSOLE_ERROR,
    CONSOLE_HINT,
    CONSOLE_KINDS
} ConsoleKind;

typedef struct {
    ConsoleKind kind;
    char text[CONSOLE_BYTES + 1];
} ConsoleLine;

typedef struct {
    char text[CONSOLE_BYTES + 1];
    int cursor, anchor; // UTF-8 byte offsets, equal for an empty selection.
} ConsoleEdit;

typedef struct {
    int history; // Source of this command, retained until execution.
    int ref;     // Lua registry reference to a chunk or syntax error.
} ConsoleCommand;

// Owned by a windowed Game from first use through Lua finalization.
// Logs and history overwrite their oldest entry. Serial numbers start at one.
typedef struct Console {
    int pending;
    ConsoleLine lines[CONSOLE_LINES];
    uint64_t serial;
    int count;
    ConsoleEdit edit, draft;
    char history[CONSOLE_HISTORY][CONSOLE_BYTES + 1];
    int next, saved, recalled;
    ConsoleCommand commands[CONSOLE_QUEUE];
    GameLocal local;
} Console;

// Install print in the main VM during protected startup.
void console_register(Game *game);
// Borrow the console, allocating it on first use. NULL for headless games or allocation failure.
Console *console_get(Game *game);
// Append a NUL-terminated message. Replace invalid UTF-8 and mark truncation.
void console_write(Console *console, ConsoleKind kind, const char *text);
// Replace the selection with UTF-8 text. Reject oversize or invalid edits intact.
void console_insert(Console *console, const char *text);
// Move one code point or word in direction -1 or 1. Optionally extend the selection.
void console_move(ConsoleEdit *edit, int direction, bool word, bool select);
// Browse older (+1) or newer (-1) commands, restoring the original draft at zero.
void console_recall(Console *console, int direction);
// Complete a global or dotted name at the cursor without running Lua getters.
void console_complete(Game *game);
// Compile the draft. Continue incomplete chunks unless forced. The queue and
// manifest in local must stay live through console_run in the same main loop.
void console_submit(GameLocal local, bool force);
// True if one or more compiled commands await a gameplay context.
static inline bool console_pending(const Game *game) {
    return game->console && game->console->pending;
}
// Execute pending commands in order. Lua errors go to scrollback and do not
// interrupt the enclosing tick or view. Run on the main thread only.
void console_run(Game *game);

#endif
