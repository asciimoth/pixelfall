#ifndef PIXELFALL_GAME_FILES_H
#define PIXELFALL_GAME_FILES_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef intptr_t GameDirectory;

// Pin a directory for setup callbacks and subsequent asset loads. Returns -1
// on failure. Close each successful open with game_directory_close.
GameDirectory game_directory_open(const char *path);
void game_directory_close(GameDirectory dir);
// Change the process working directory on the main thread. False sets errno.
bool game_directory_enter(GameDirectory dir);

// Read a regular file beneath the game root without following links.
// Close with fclose. Failure returns NULL and sets errno.
FILE *game_open_file(GameDirectory root, const char *path);

// Return a filename for libraries that reopen the checked file lazily.
// Free with g_free and keep the stream open until the last use. NULL on error.
char *game_file_name(FILE *file);

#endif
