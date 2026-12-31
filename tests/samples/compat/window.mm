// Tezhip's D3D11 sample gate: the CAMetalLayers under the samples' windows (runtime.cpp), apart from
// the Windows types (whose BOOL is not Objective-C's). A layer records the texture of the last
// drawable it vended, so the run can read back what was presented, as tests/vulkan/layer.m does.
// Bounds are in points at scale 1, so sizes are in pixels, offscreen and on screen.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip_samples_input.h"

// TEZHIP_SAMPLES_UNPACED=1: an offscreen window's drawables are three textures of its own, taken in turn, which never wait
// for the display (a CAMetalLayer's do, offscreen and with display sync off alike), so the GPU stays busy and its clock
// steady while it is measured (tests/perf/frame.py). The GPU orders its work on each texture as on any other.
@interface TezhipUnpacedDrawable : NSObject <CAMetalDrawable>
@property(strong) id<MTLTexture> texture;
@property(weak) CAMetalLayer *layer;
@end
@implementation TezhipUnpacedDrawable
- (void)present {}
- (void)presentAtTime:(CFTimeInterval)time {}
- (void)presentAfterMinimumDuration:(CFTimeInterval)duration {}
- (void)addPresentedHandler:(MTLDrawablePresentedHandler)handler {}
- (CFTimeInterval)presentedTime { return 0; }
- (NSUInteger)drawableID { return 0; }
@end

@interface TezhipSamplesLayer : CAMetalLayer
@property(strong) id<MTLTexture> presented;
@property(strong) NSMutableArray<TezhipUnpacedDrawable *> *unpaced;
@property NSUInteger taken;
@end
@implementation TezhipSamplesLayer
- (id<CAMetalDrawable>)nextUnpaced {
    const NSUInteger at = self.taken++ % 3;
    const CGSize size = self.drawableSize;
    id<MTLTexture> last = at < self.unpaced.count ? self.unpaced[at].texture : nil;
    if (!last || last.width != size.width || last.height != size.height || last.pixelFormat != self.pixelFormat) {
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:self.pixelFormat width:size.width
                                                                                       height:size.height mipmapped:NO];
        desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        desc.storageMode = MTLStorageModePrivate;
        TezhipUnpacedDrawable *made = [TezhipUnpacedDrawable new];
        made.texture = [self.device newTextureWithDescriptor:desc];
        made.layer = self;
        if (!self.unpaced) self.unpaced = [NSMutableArray new];
        self.unpaced[at] = made;
    }
    return self.unpaced[at];
}
- (id<CAMetalDrawable>)nextDrawable {
    static const bool unpaced = getenv("TEZHIP_SAMPLES_UNPACED") != nullptr;
    id<CAMetalDrawable> drawable = unpaced ? [self nextUnpaced] : [super nextDrawable];
    if (drawable != nil) self.presented = drawable.texture;
    return drawable;
}
@end

@interface TezhipSamplesView : NSView
@property(strong) TezhipSamplesLayer *metal;
@end
@implementation TezhipSamplesView
- (CALayer *)makeBackingLayer { return self.metal; }
@end

@interface TezhipSamplesDelegate : NSObject <NSWindowDelegate>
@property BOOL closed;
@end
@implementation TezhipSamplesDelegate
- (BOOL)windowShouldClose:(NSWindow *)sender {
    self.closed = YES;
    return YES;
}
@end

extern "C" {
void *tezhip_samples_layer_make(int width, int height, int on_screen, const char *title, void **window_out) {
    TezhipSamplesLayer *layer = [TezhipSamplesLayer layer];
    layer.contentsScale = 1.0;
    layer.bounds = CGRectMake(0, 0, width, height);
    layer.drawableSize = CGSizeMake(width, height);
    *window_out = nullptr;
    if (on_screen) {
        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        [application finishLaunching];
        NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(200, 200, width, height)
                                                       styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        TezhipSamplesView *view = [[TezhipSamplesView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
        view.metal = layer;
        view.wantsLayer = YES;
        window.contentView = view;
        window.title = [NSString stringWithUTF8String:title ? title : ""];
        window.releasedWhenClosed = NO;
        window.acceptsMouseMovedEvents = YES;
        TezhipSamplesDelegate *delegate = [TezhipSamplesDelegate new];
        window.delegate = delegate;
        objc_setAssociatedObject(window, "tezhip_samples_delegate", delegate, OBJC_ASSOCIATION_RETAIN);
        [window makeKeyAndOrderFront:nil];
        [application activateIgnoringOtherApps:YES];
        *window_out = (__bridge_retained void *)window;
    }
    return (__bridge_retained void *)layer;
}

// Input for the runtime (tezhip_samples_input.h): a ring of the window's mouse, wheel and key events.
static struct TezhipSamplesInput inputs[256];
static unsigned input_head, input_tail;
static int cursor_inside;

static void input_add(struct TezhipSamplesInput input) {
    if (input_tail - input_head == 256) return;  // full: dropped
    inputs[input_tail++ % 256] = input;
}

// A macOS key code's Windows virtual key, for the keys programs navigate and edit with (0: none).
static int virtual_key(unsigned short code) {
    switch (code) {
    case 123: return 0x25;  // left
    case 124: return 0x27;  // right
    case 125: return 0x28;  // down
    case 126: return 0x26;  // up
    case 51: return 0x08;   // backspace
    case 117: return 0x2E;  // delete
    case 48: return 0x09;   // tab
    case 36: case 76: return 0x0D;  // return, enter
    case 53: return 0x1B;   // escape
    case 49: return 0x20;   // space
    case 115: return 0x24;  // home
    case 119: return 0x23;  // end
    case 116: return 0x21;  // page up
    case 121: return 0x22;  // page down
    default: return 0;
    }
}

// An event in the window, as input: mouse positions inside the content (a leave when they go out),
// buttons, the wheel, and keys with their characters.
static int input_take(NSWindow *window, NSEvent *event) {
    if (event.window != window) return 0;
    NSEventType type = event.type;
    struct TezhipSamplesInput input = {};
    NSPoint at = event.locationInWindow;
    NSRect content = window.contentView.bounds;
    input.x = (int)at.x;
    input.y = (int)(content.size.height - at.y);
    switch (type) {
    case NSEventTypeMouseMoved: case NSEventTypeLeftMouseDragged: case NSEventTypeRightMouseDragged: case NSEventTypeOtherMouseDragged: {
        int inside = NSPointInRect(at, content);
        if (inside || type != NSEventTypeMouseMoved) {
            input.kind = tezhip_samples_input_move;
            input_add(input);
        } else if (cursor_inside) {
            input.kind = tezhip_samples_input_leave;
            input_add(input);
        }
        cursor_inside = inside;
        return 0;
    }
    case NSEventTypeLeftMouseDown: case NSEventTypeRightMouseDown: case NSEventTypeOtherMouseDown:
    case NSEventTypeLeftMouseUp: case NSEventTypeRightMouseUp: case NSEventTypeOtherMouseUp:
        if (!NSPointInRect(at, content) && (type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown || type == NSEventTypeOtherMouseDown))
            return 0;  // the title bar's
        input.kind = tezhip_samples_input_button;
        input.button = type == NSEventTypeLeftMouseDown || type == NSEventTypeLeftMouseUp ? 0
                     : type == NSEventTypeRightMouseDown || type == NSEventTypeRightMouseUp ? 1 : 2;
        input.down = type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown || type == NSEventTypeOtherMouseDown;
        input_add(input);
        return 0;
    case NSEventTypeScrollWheel:
        input.kind = tezhip_samples_input_wheel;
        input.delta = (int)(event.scrollingDeltaY * (event.hasPreciseScrollingDeltas ? 12 : 120));
        if (input.delta) input_add(input);
        return 0;
    case NSEventTypeKeyDown: case NSEventTypeKeyUp: {
        input.kind = tezhip_samples_input_key;
        input.down = type == NSEventTypeKeyDown;
        input.key = virtual_key(event.keyCode);
        if (input.key) input_add(input);
        NSString *text = event.characters;
        if (input.down && !(event.modifierFlags & NSEventModifierFlagCommand)) {
            for (NSUInteger k = 0; k < text.length; k++) {
                unichar c = [text characterAtIndex:k];
                if (c < 0x20 || c == 0x7f || (c >= 0xF700 && c <= 0xF8FF)) continue;  // controls, function keys
                struct TezhipSamplesInput character = {};
                character.kind = tezhip_samples_input_character;
                character.character = c;
                input_add(character);
            }
        }
        return 1;  // taken: the window has no responder for keys (it would beep)
    }
    default:
        return 0;
    }
}

// Handles pending events; whether the window has been closed.
int tezhip_samples_pump(void *window_pointer) {
    NSWindow *window = (__bridge NSWindow *)window_pointer;
    @autoreleasepool {
        NSEvent *event;
        while ((event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:YES]))
            if (!input_take(window, event)) [NSApp sendEvent:event];
    }
    return ((TezhipSamplesDelegate *)window.delegate).closed ? 1 : 0;
}

int tezhip_samples_next_input(void *, struct TezhipSamplesInput *input) {
    if (input_head == input_tail) return 0;
    *input = inputs[input_head++ % 256];
    return 1;
}

int tezhip_samples_window_cursor(void *window_pointer, int *x, int *y) {
    NSWindow *window = (__bridge NSWindow *)window_pointer;
    NSPoint at = window.mouseLocationOutsideOfEventStream;
    *x = (int)at.x;
    *y = (int)(window.contentView.bounds.size.height - at.y);
    return 1;
}

int tezhip_samples_window_key(void *window_pointer) { return ((__bridge NSWindow *)window_pointer).isKeyWindow ? 1 : 0; }

unsigned tezhip_samples_modifiers(void) {
    NSEventModifierFlags flags = NSEvent.modifierFlags;
    return ((flags & NSEventModifierFlagShift) ? 1 : 0) | ((flags & NSEventModifierFlagControl) ? 2 : 0) | ((flags & NSEventModifierFlagOption) ? 4 : 0) |
           ((flags & NSEventModifierFlagCommand) ? 8 : 0);
}

unsigned tezhip_samples_mouse_buttons(void) {
    NSUInteger pressed = NSEvent.pressedMouseButtons;
    return ((pressed & 1) ? 1 : 0) | ((pressed & 2) ? 2 : 0) | ((pressed & 4) ? 4 : 0);
}

void tezhip_samples_title(void *window_pointer, const char *title) {
    ((__bridge NSWindow *)window_pointer).title = [NSString stringWithUTF8String:title ? title : ""];
}

// Reads the last presented drawable's BGRA texels into `out` (4 * width * height bytes). Returns 0,
// or -1 when no drawable of that size was presented.
int tezhip_samples_layer_read(void *layer, uint8_t *out, uint32_t width, uint32_t height) {
    id<MTLTexture> texture = ((__bridge TezhipSamplesLayer *)layer).presented;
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
}
