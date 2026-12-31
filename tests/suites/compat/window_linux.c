/* Tezhip's external test suites on Linux (tests/suites/README.md): window.m's functions over a headless
 * TezhipWindow, which presents to nothing. */
#include <stdlib.h>
#include <tezhip/linux.h>

struct layer { TezhipWindow *window; int width, height; };

/* The window tokens are made of the TezhipWindow itself (tezhip_d3d11_window_from_layer), so sizes are kept here. */
static struct layer layers[64];

void *tezhip_suites_layer_create(int width, int height) {
    for (int k = 0; k < 64; k++) {
        if (layers[k].window) continue;
        layers[k].width = width > 0 ? width : 640;
        layers[k].height = height > 0 ? height : 480;
        layers[k].window = tezhip_window_headless((uint32_t)layers[k].width, (uint32_t)layers[k].height);
        return layers[k].window;
    }
    return NULL;
}
void tezhip_suites_layer_release(void *layer) {
    for (int k = 0; layer && k < 64; k++) {
        if (layers[k].window != layer) continue;
        tezhip_window_release(layers[k].window);
        layers[k].window = NULL;
        return;
    }
}
void tezhip_suites_layer_size(void *layer, int *width, int *height) {
    for (int k = 0; k < 64; k++) {
        if (layers[k].window != layer) continue;
        *width = layers[k].width;
        *height = layers[k].height;
        return;
    }
}
