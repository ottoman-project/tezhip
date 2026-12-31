// Tezhip's layers in Wine's windows (src/dxgi/native.windows.yugo calls these).
// Wine's Mac driver shows a top-level window as an NSWindow whose `hwnd` property is its HWND. A swap
// chain's layer belongs to a view over the window's client area, above what GDI draws there. Mouse
// events pass through it to Wine's own view. AppKit is touched on its own thread alone, which never
// runs Windows code; callers do not wait for it.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <atomic>
#include <os/lock.h>

@interface NSObject (TezhipWineInternals)
- (void *)hwnd;
- (void)windowDidDrawContent;
@end

namespace {
struct Box { int32_t left = 0, top = 0, right = 0, bottom = 0; };   // Windows' RECT
struct Place {
    void *root = nullptr;
    Box client, whole;   // the layer's place, and all of the root window's
    bool operator==(const Place &o) const { return root == o.root && !memcmp(&client, &o.client, sizeof(client)) && !memcmp(&whole, &o.whole, sizeof(whole)); }
};
}

@class TezhipWineView;
@interface TezhipWineLayer : CAMetalLayer {
@public
    TezhipWineView *view;   // until tezhip_window_wine_close
    CALayer *logo;          // nil without TEZHIP_LOGO
    os_unfair_lock lock;
    Place wanted;
    std::atomic<bool> attached;
}
@end
@implementation TezhipWineLayer
@end

@interface TezhipWineView : NSView <NSViewLayerContentScaleDelegate> {
@public
    TezhipWineLayer *metal;
}
@end
@implementation TezhipWineView
- (CALayer *)makeBackingLayer { return metal; }
- (BOOL)isOpaque { return YES; }
- (NSView *)hitTest:(NSPoint)point { return nil; }
- (BOOL)layer:(CALayer *)layer shouldInheritContentsScale:(CGFloat)scale fromWindow:(NSWindow *)window { return NO; }
- (void)viewDidMoveToWindow { metal->attached.store(self.window != nil); }
@end

// The picture TEZHIP_LOGO names (tools/wine_play.py --logo), nil without one. It marks windows Tezhip draws.
static NSImage *logo_image() {
    static NSImage *image = [] {
        const char *path = getenv("TEZHIP_LOGO");
        NSImage *read = path && *path ? [[NSImage alloc] initWithContentsOfFile:@(path)] : nil;
        if (path && *path && !read.valid)
            fprintf(stderr, "tezhip: no picture in %s (TEZHIP_LOGO)\n", path);
        return read.valid ? read : nil;
    }();
    return image;
}

// The logo at the window's top right, a tenth of its height within 48 to 96 points; the window server lays it over
// the drawables, so what the program draws and reads stays its own. A light edge keeps dark letters readable on dark
// scenes. Windows too small for it have none.
static void place_logo(TezhipWineLayer *layer) {
    NSImage *image = logo_image();
    if (!image)
        return;
    const CGSize size = layer.bounds.size;
    const CGFloat height = MIN(96, MAX(48, size.height / 10)), width = height * image.size.width / image.size.height, margin = 12;
    if (!layer->logo) {
        CALayer *logo = [CALayer layer];
        logo.contents = [image layerContentsForContentsScale:2];
        logo.contentsScale = 2;
        logo.contentsGravity = kCAGravityResizeAspect;
        logo.minificationFilter = kCAFilterTrilinear;
        logo.shadowColor = CGColorGetConstantColor(kCGColorWhite);
        logo.shadowOffset = CGSizeZero;
        logo.shadowRadius = 1.5;
        logo.shadowOpacity = 1;
        [layer addSublayer:logo];
        layer->logo = logo;
    }
    layer->logo.hidden = size.width < 3 * width || size.height < 3 * height;
    const CGFloat y = layer.contentsAreFlipped ? margin : size.height - margin - height;
    layer->logo.frame = CGRectMake(size.width - margin - width, y, width, height);
}

// The place in Windows' screen coordinates (pixels, down from the main display's top left) as
// AppKit's; Wine's windows keep points and pixels alike unless its retina mode is on, when its
// content layer's scale is 2.
static void settle(TezhipWineLayer *layer) {
    TezhipWineView *view = layer->view;
    if (!view)
        return;
    os_unfair_lock_lock(&layer->lock);
    const Place place = layer->wanted;
    os_unfair_lock_unlock(&layer->lock);
    for (NSWindow *window in NSApp.windows) {
        if (![window respondsToSelector:@selector(hwnd)] || [window hwnd] != place.root)
            continue;
        NSView *content = window.contentView;
        const CGFloat scale = content.layer && content.layer.contentsScale > 1 ? content.layer.contentsScale : 1;
        const CGFloat top = NSScreen.screens.firstObject.frame.size.height;
        const Box c = place.client, w = place.whole;
        NSRect screen = NSMakeRect(c.left / scale, top - c.bottom / scale, (c.right - c.left) / scale, (c.bottom - c.top) / scale);
        // In a display mode Wine only emulates, a fullscreen window's NSWindow is larger than Windows has it: the layer
        // is scaled as the window is.
        const NSRect frame = window.frame;
        const CGFloat width = (w.right - w.left) / scale, height = (w.bottom - w.top) / scale;
        if (!(window.styleMask & NSWindowStyleMaskTitled) && width > 0 && height > 0 && (fabs(frame.size.width - width) > 1 || fabs(frame.size.height - height) > 1)) {
            const CGFloat across = frame.size.width / width, down = frame.size.height / height;
            screen = NSMakeRect(frame.origin.x + (c.left - w.left) / scale * across, NSMaxY(frame) - (c.bottom - w.top) / scale * down,
                screen.size.width * across, screen.size.height * down);
        }
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        view.frame = [content convertRect:[window convertRectFromScreen:screen] fromView:nil];
        layer.contentsScale = scale;
        if (view.superview != content) {
            [content addSubview:view];
            if ([window respondsToSelector:@selector(windowDidDrawContent)])
                [window windowDidDrawContent];
        }
        place_logo(layer);
        [CATransaction commit];
        return;
    }
}

// A layer for a window, retained; it joins the window at its first place, once Wine shows one.
extern "C" void *tezhip_window_wine_open(void *) {
    @autoreleasepool {
        TezhipWineLayer *layer = [TezhipWineLayer layer];
        layer->lock = OS_UNFAIR_LOCK_INIT;
        layer.contentsScale = 1;
        layer.bounds = CGRectMake(0, 0, 1, 1);
        dispatch_async(dispatch_get_main_queue(), ^{
            TezhipWineView *view = [[TezhipWineView alloc] initWithFrame:NSMakeRect(0, 0, 1, 1)];
            view->metal = layer;
            view.wantsLayer = YES;
            view.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
            view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            layer->view = view;
            settle(layer);
        });
        [CATransaction flush];
        return (void *)CFBridgingRetain(layer);
    }
}

extern "C" void tezhip_window_wine_place(void *raw, void *root, const Box *client, const Box *whole) {
    TezhipWineLayer *layer = (__bridge TezhipWineLayer *)raw;
    Place place;
    place.root = root, place.client = *client, place.whole = *whole;
    os_unfair_lock_lock(&layer->lock);
    const bool same = layer->wanted == place;
    layer->wanted = place;
    os_unfair_lock_unlock(&layer->lock);
    // A program's thread has no run loop to commit what the presenter set on the layer (its size,
    // device and color space); uncommitted, the layer never shows.
    [CATransaction flush];
    if (!same || !layer->attached.load())
        @autoreleasepool {
            dispatch_async(dispatch_get_main_queue(), ^{ settle(layer); });
        }
}

extern "C" void tezhip_window_wine_close(void *raw) {
    @autoreleasepool {
        TezhipWineLayer *layer = CFBridgingRelease(raw);
        dispatch_async(dispatch_get_main_queue(), ^{
            [layer->view removeFromSuperview];
            layer->view = nil;
        });
    }
}
