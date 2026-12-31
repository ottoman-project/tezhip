// A test-only capture of presented frames, for any Vulkan driver presenting through a
// CAMetalLayer. Inserted with DYLD_INSERT_LIBRARIES into an application Tezhip builds
// (vkcube), it wraps -[CAMetalLayer nextDrawable]: the layer's drawables become readable
// (framebufferOnly NO), and each drawable whose number (counted from 1 in the process)
// TEZHIP_CAPTURE_FRAMES lists is read back once it has been presented, into
// TEZHIP_CAPTURE_DIR/frame-<n>.ppm. Off without TEZHIP_CAPTURE_DIR.
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

enum { capture_max = 16 };
static unsigned long listed[capture_max];
static int listed_count;
static const char *directory;
static atomic_ulong vended;
static IMP original;

// Writes a B8G8R8A8 texture as a binary RGB PPM, read on the texture's own device.
static void write_frame(id<MTLTexture> texture, unsigned long frame) {
    if (texture.pixelFormat != MTLPixelFormatBGRA8Unorm && texture.pixelFormat != MTLPixelFormatBGRA8Unorm_sRGB) {
        fprintf(stderr, "capture: frame %lu has pixel format %lu\n", frame, (unsigned long)texture.pixelFormat);
        return;
    }
    NSUInteger width = texture.width, height = texture.height, row = width * 4;
    id<MTLDevice> device = texture.device;
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLBuffer> buffer = [device newBufferWithLength:row * height options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> command = [queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
    [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(width, height, 1)
        toBuffer:buffer destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:row * height];
    [blit endEncoding];
    [command commit];
    [command waitUntilCompleted];
    char path[1024];
    snprintf(path, sizeof path, "%s/frame-%lu.ppm", directory, frame);
    FILE *file = fopen(path, "wb");
    if (!file) return;
    fprintf(file, "P6\n%lu %lu\n255\n", (unsigned long)width, (unsigned long)height);
    const uint8_t *texels = buffer.contents;
    for (NSUInteger t = 0; t < width * height; ++t) {
        const uint8_t rgb[3] = {texels[4 * t + 2], texels[4 * t + 1], texels[4 * t]};
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);
}

static id<CAMetalDrawable> capture_next_drawable(CAMetalLayer *self, SEL command) {
    if (self.framebufferOnly) self.framebufferOnly = NO;
    id<CAMetalDrawable> drawable = ((id<CAMetalDrawable> (*)(CAMetalLayer *, SEL))original)(self, command);
    if (drawable == nil) return nil;
    unsigned long frame = atomic_fetch_add(&vended, 1) + 1;
    for (int k = 0; k < listed_count; ++k) {
        if (listed[k] != frame) continue;
        id<MTLTexture> texture = drawable.texture;
        [drawable addPresentedHandler:^(id<MTLDrawable> shown) {
            (void)shown;
            write_frame(texture, frame);
        }];
    }
    return drawable;
}

__attribute__((constructor)) static void install(void) {
    directory = getenv("TEZHIP_CAPTURE_DIR");
    const char *frames = getenv("TEZHIP_CAPTURE_FRAMES");
    if (!directory || !frames) return;
    while (*frames && listed_count < capture_max) {
        char *end = NULL;
        unsigned long frame = strtoul(frames, &end, 10);
        if (end == frames) break;
        listed[listed_count++] = frame;
        frames = *end == ',' ? end + 1 : end;
    }
    Method method = class_getInstanceMethod([CAMetalLayer class], @selector(nextDrawable));
    original = method_setImplementation(method, (IMP)capture_next_drawable);
}
