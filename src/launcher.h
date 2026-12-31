#ifndef PIXELFALL_LAUNCHER_H
#define PIXELFALL_LAUNCHER_H

#include "catalogue.h"
#include <SDL3/SDL_render.h>

// Borrow the renderer to show the catalogue until launch or quit. Initialize *selected to NULL
// or an entry from catalogue to highlight. On success, *selected borrows the chosen entry until
// catalogue_close, or is NULL on quit. Log and return false on error.
bool launcher_select(SDL_Renderer *renderer, const Catalogue *catalogue,
                     const CatalogueGame **selected);

#endif
