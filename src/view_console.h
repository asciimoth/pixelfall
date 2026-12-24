#ifndef PIXELFALL_VIEW_CONSOLE_H
#define PIXELFALL_VIEW_CONSOLE_H

#include "console.h"
#include "view_text.h"

// Renderer-local presentation state. Zero initialize and release before SDL shutdown.
typedef struct {
    ViewText text;
    PangoLayout *title, *help, *hint, *prompt, *input, *prefix[CONSOLE_KINDS],
        *lines[CONSOLE_LINES];
    uint64_t blink, serial;
    int scroll, page; // Logical pixels above the newest output, and viewport height.
    SDL_Rect field;
    int input_y, first_row, column;
    float wheel;
    bool dragging, vertical;
    char composition[CONSOLE_BYTES + 1];
} ViewConsole;

// Release layouts and textures on hide. Keeps scroll and editor position.
void view_console_close(ViewConsole *panel);
// Handle an already captured event in logical coordinates.
void view_console_event(ViewConsole *panel, GameLocal local, const SDL_Event *event);
// Draw last, independent of any game clip. Return the caret in logical coordinates
// for IME placement. False on SDL failure.
bool view_console_draw(ViewConsole *panel, Console *console, SDL_Renderer *renderer, int width,
                       int height, const char *mode, SDL_Rect *caret);

#endif
