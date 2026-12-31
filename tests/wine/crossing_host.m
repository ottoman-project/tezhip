// The macOS half of crossing.windows.yugo, an x86_64 library Wine loads into the Windows process.
// Each entry takes a pointer to its arguments and returns an NTSTATUS: 0, or a negative code.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#include <pthread.h>

typedef int (*Entry)(void *);
typedef struct { uint32_t *source, *output; uint32_t words, on_foreign_thread; } GpuArgs;
typedef struct { void *window; float red, green, blue; uint32_t width, height, drawn, on_screen; } WindowArgs;

static id<MTLDevice> device;
static id<MTLCommandQueue> queue;
static id<MTLBuffer> source, output;

static int nop(void *args) { ++*(uint64_t *)args; return 0; }

static int gpu_begin(void *raw) {
    @autoreleasepool {
        GpuArgs *args = raw;
        if (!device) device = MTLCreateSystemDefaultDevice();
        if (!device) return -10;
        queue = [device newCommandQueue];
        args->words = 1 << 18;
        source = [device newBufferWithLength:args->words * 4 options:MTLResourceStorageModeShared];
        output = [device newBufferWithLength:args->words * 4 options:MTLResourceStorageModeShared];
        args->source = source.contents;
        args->output = output.contents;
        return 0;
    }
}

static int gpu_run(void *raw) {
    @autoreleasepool {
        GpuArgs *args = raw;
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
        [blit copyFromBuffer:source sourceOffset:0 toBuffer:output destinationOffset:0 size:source.length];
        [blit endEncoding];
        pthread_t caller = pthread_self();
        __block uint32_t foreign = 0;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [commands addCompletedHandler:^(id<MTLCommandBuffer> b) {
            foreign = !pthread_equal(caller, pthread_self());
            dispatch_semaphore_signal(done);
        }];
        [commands commit];
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) return -11;
        args->on_foreign_thread = foreign;
        return commands.status == MTLCommandBufferStatusCompleted ? 0 : -12;
    }
}

// Runs `work` on AppKit's thread, which Wine keeps free of Windows code; -1 after five seconds.
static int on_main(dispatch_block_t work) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_main_queue(), ^{ work(); dispatch_semaphore_signal(done); });
    return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) ? -1 : 0;
}

@interface NSObject (WineInternals)
- (void *)hwnd;
- (NSView *)newMetalViewWithDevice:(id<MTLDevice>)device;
@end

static uint32_t bgra(const uint8_t *p) { return (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }

static int window(void *raw) {
    @autoreleasepool {
        WindowArgs *args = raw;
        __block CAMetalLayer *layer = nil;
        __block int failure = -30;
        __block CGWindowID number = 0;
        if (on_main(^{
                for (NSWindow *w in NSApp.windows) {
                    if (![w respondsToSelector:@selector(hwnd)] || [w hwnd] != args->window) continue;
                    failure = -31;
                    NSView *content = w.contentView;
                    if (![content respondsToSelector:@selector(newMetalViewWithDevice:)]) return;
                    failure = -32;
                    NSView *view = [content newMetalViewWithDevice:device];
                    if (![view.layer isKindOfClass:CAMetalLayer.class]) return;
                    layer = (CAMetalLayer *)view.layer;
                    layer.framebufferOnly = NO;
                    layer.colorspace = w.colorSpace.CGColorSpace;
                    CGSize size = view.bounds.size;
                    layer.drawableSize = CGSizeMake(size.width * layer.contentsScale, size.height * layer.contentsScale);
                    number = (CGWindowID)w.windowNumber;
                    failure = 0;
                }
            })) return -33;
        if (failure) return failure;
        id<MTLBuffer> pixel = [device newBufferWithLength:256 options:MTLResourceStorageModeShared];
        for (int frame = 0; frame < 30; frame++) @autoreleasepool {
            id<CAMetalDrawable> drawable = [layer nextDrawable];
            if (!drawable) return -34;
            args->width = (uint32_t)drawable.texture.width;
            args->height = (uint32_t)drawable.texture.height;
            MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = drawable.texture;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            pass.colorAttachments[0].clearColor = MTLClearColorMake(args->red, args->green, args->blue, 1);
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            [[commands renderCommandEncoderWithDescriptor:pass] endEncoding];
            id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
            [blit copyFromTexture:drawable.texture sourceSlice:0 sourceLevel:0
                     sourceOrigin:MTLOriginMake(args->width / 2, args->height / 2, 0) sourceSize:MTLSizeMake(1, 1, 1)
                         toBuffer:pixel destinationOffset:0 destinationBytesPerRow:256 destinationBytesPerImage:256];
            [blit endEncoding];
            [commands presentDrawable:drawable];
            [commands commit];
            [commands waitUntilCompleted];
            args->drawn = bgra(pixel.contents);
        }
        usleep(200000);
        // What the window server shows at the window's middle; a process may always read its own windows.
        CGImageRef (*capture)(CGRect, uint32_t, uint32_t, uint32_t) = dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
        CGImageRef image = capture ? capture(CGRectNull, kCGWindowListOptionIncludingWindow, number, 1 | 8) : NULL;
        args->on_screen = 0xffffffff;
        if (image) {
            uint8_t shown[4] = {0};
            size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
            CGContextRef context = CGBitmapContextCreate(shown, 1, 1, 8, 4, CGImageGetColorSpace(image),
                (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
            if (context) {
                CGContextDrawImage(context, CGRectMake(-(CGFloat)w / 2, -(CGFloat)h / 2, w, h), image);
                args->on_screen = bgra(shown);
                CGContextRelease(context);
            }
            CGImageRelease(image);
        }
        return 0;
    }
}

__attribute__((visibility("default"))) const Entry __wine_unix_call_funcs[] = {nop, gpu_begin, gpu_run, window};
