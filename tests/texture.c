#include "texture.h"

#include <assert.h>
#include <stdlib.h>

int main(void) {
    // A ridge slopes at most two cells per column, plus up to three cells
    // of surface noise. The last and first columns are neighbors too.
    for (int layer = 0; layer < SKY_LAYERS; ++layer) {
        int previous = texture_ridge(SKY_W - 1, layer);
        for (int x = 0; x < SKY_W; ++x) {
            int height = texture_ridge(x, layer);
            assert(abs(height - previous) <= 5);
            previous = height;
        }
    }
    return 0;
}
