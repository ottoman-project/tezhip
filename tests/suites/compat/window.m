/* Tezhip's external test suites (tests/suites/README.md): an offscreen CAMetalLayer of a window's size, for
 * the window tokens tests/suites/compat/win32.c makes of it (Objective-C kept apart from the Windows
 * types, whose BOOL is not Objective-C's). */
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

void *tezhip_suites_layer_create(int width, int height) {
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.device = MTLCreateSystemDefaultDevice();
    layer.contentsScale = 1.0;
    layer.bounds = CGRectMake(0, 0, width > 0 ? width : 640, height > 0 ? height : 480);
    layer.drawableSize = layer.bounds.size;
    return (__bridge_retained void *)layer;
}
void tezhip_suites_layer_release(void *layer) { if (layer) { CFRelease(layer); } }
void tezhip_suites_layer_size(void *layer, int *width, int *height) {
    CAMetalLayer *metal = (__bridge CAMetalLayer *)layer;
    *width = (int)(metal.bounds.size.width * metal.contentsScale);
    *height = (int)(metal.bounds.size.height * metal.contentsScale);
}
