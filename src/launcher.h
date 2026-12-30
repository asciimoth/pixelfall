#ifndef PIXELFALL_LAUNCHER_H
#define PIXELFALL_LAUNCHER_H

#include "catalogue.h"
#include <SDL3/SDL_render.h>

// Borrow the renderer to show the catalogue until launch or quit. On success, selected borrows
// an entry until catalogue_close, or is NULL on quit. Log and return false on error.
bool launcher_select(SDL_Renderer *renderer, const Catalogue *catalogue,
                     const CatalogueGame **selected);

#endif
