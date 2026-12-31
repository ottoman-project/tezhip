// Windowless CAMetalLayers for tests/vulkan/present.c. Each records the texture of the
// last drawable it vended, so a test can read back what was presented. Bounds are in
// points at scale 1, so sizes are in pixels.
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <stdint.h>
#include <string.h>

@interface TezhipRecordingLayer : CAMetalLayer
@property(strong) id<MTLTexture> presented;
@property NSUInteger vended;
@end
@implementation TezhipRecordingLayer
- (id<CAMetalDrawable>)nextDrawable {
    id<CAMetalDrawable> drawable = [super nextDrawable];
    if (drawable != nil) {
        self.presented = drawable.texture;
        self.vended += 1;
    }
    return drawable;
}
@end

void *layer_metal(double width, double height) {
    TezhipRecordingLayer *layer = [TezhipRecordingLayer layer];
    layer.bounds = CGRectMake(0, 0, width, height);
    return (__bridge_retained void *)layer;
}
void layer_resize(void *layer, double width, double height) {
    ((__bridge CAMetalLayer *)layer).bounds = CGRectMake(0, 0, width, height);
}
// A plain CALayer, which a Metal surface must not take.
void *layer_plain(void) { return (__bridge_retained void *)[CALayer layer]; }
void layer_release(void *layer) { CFRelease(layer); }
// How many drawables the layer has vended.
unsigned long layer_vended(void *layer) { return (unsigned long)((__bridge TezhipRecordingLayer *)layer).vended; }

// Reads the last presented drawable's 4-byte texels into `out` (4 * width * height
// bytes), on the texture's own device. The caller waits for the present first. Returns 0,
// or -1 when no drawable of that size was presented.
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height) {
    id<MTLTexture> texture = ((__bridge TezhipRecordingLayer *)layer).presented;
    if (texture == nil || texture.width != width || texture.height != height) return -1;
    id<MTLDevice> device = texture.device;
    id<MTLCommandQueue> queue = [device newCommandQueue];
    NSUInteger row = (NSUInteger)width * 4;
    id<MTLBuffer> buffer = [device newBufferWithLength:row * height options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> command = [queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
    [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(width, height, 1)
        toBuffer:buffer destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:row * height];
    [blit endEncoding];
    [command commit];
    [command waitUntilCompleted];
    memcpy(out, buffer.contents, row * height);
    return 0;
}
