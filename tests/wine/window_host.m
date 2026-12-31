// window.c's eyes: what the window server shows of this process's own windows, which it may always read.
#import <AppKit/AppKit.h>
#include <dlfcn.h>
#include <stdint.h>

@interface NSObject (WineWindow)
- (void *)hwnd;
@end

typedef struct { uint64_t root; int32_t x, y; uint32_t color, views; } Shown;   // Windows' screen coordinates; sRGB, B8G8R8A8

static int shown(void *raw) {
    @autoreleasepool {
        Shown *args = raw;
        __block CGWindowID number = 0;
        __block NSRect frame;
        __block uint32_t views = 0;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_main_queue(), ^{
            for (NSWindow *w in NSApp.windows)
                if ([w respondsToSelector:@selector(hwnd)] && (uintptr_t)[w hwnd] == args->root) {
                    number = (CGWindowID)w.windowNumber;
                    frame = w.frame;
                    for (NSView *v in w.contentView.subviews) views += [v.className isEqualToString:@"TezhipWineView"];
                }
            dispatch_semaphore_signal(done);
        });
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) return 1;
        args->views = views;
        CGImageRef (*capture)(CGRect, uint32_t, uint32_t, uint32_t) = dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
        CGImageRef image = number && capture ? capture(CGRectNull, kCGWindowListOptionIncludingWindow, number, 1 | 16) : NULL;
        if (!image) return 2;
        const double top = NSScreen.screens.firstObject.frame.size.height - NSMaxY(frame);
        const double x = args->x - frame.origin.x, y = args->y - top, w = CGImageGetWidth(image), h = CGImageGetHeight(image);
        uint8_t pixel[4] = {0};
        CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef context = CGBitmapContextCreate(pixel, 1, 1, 8, 4, srgb,
            (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
        CGContextDrawImage(context, CGRectMake(-x, y + 1 - h, w, h), image);
        args->color = pixel[0] | pixel[1] << 8 | pixel[2] << 16;
        CGContextRelease(context);
        CGColorSpaceRelease(srgb);
        CGImageRelease(image);
        return 0;
    }
}

__attribute__((visibility("default"))) int (*const __wine_unix_call_funcs[])(void *) = {shown};
// A 32-bit program's: Shown is the same there.
__attribute__((visibility("default"))) int (*const __wine_unix_call_wow64_funcs[])(void *) = {shown};
