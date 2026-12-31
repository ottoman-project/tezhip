// Layers for tests/gl/window.c, beside tests/vulkan/layer.m's recording CAMetalLayers: a plain CALayer
// of a size and scale (as a layer-backed view's), the CAMetalLayer an EGL window surface adds to one,
// an object standing in for a layer-backed view (it answers -layer), and an object that is no layer.
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>

void *layer_plain_sized(double width, double height, double scale) {
    CALayer *layer = [CALayer layer];
    layer.bounds = CGRectMake(0, 0, width, height);
    layer.contentsScale = scale;
    return (__bridge_retained void *)layer;
}

void layer_plain_resize(void *layer, double width, double height) {
    ((__bridge CALayer *)layer).bounds = CGRectMake(0, 0, width, height);
}

int layer_sublayer_count(void *layer) { return (int)((__bridge CALayer *)layer).sublayers.count; }

// The first sublayer's frame size, scale and drawable size, when it is a CAMetalLayer: 0, else -1.
int layer_sublayer_state(void *layer, double *width, double *height, double *scale, double *drawable_width, double *drawable_height) {
    NSArray<CALayer *> *sublayers = ((__bridge CALayer *)layer).sublayers;
    if (sublayers.count == 0 || ![sublayers[0] isKindOfClass:[CAMetalLayer class]]) return -1;
    CAMetalLayer *metal = (CAMetalLayer *)sublayers[0];
    *width = metal.frame.size.width;
    *height = metal.frame.size.height;
    *scale = metal.contentsScale;
    *drawable_width = metal.drawableSize.width;
    *drawable_height = metal.drawableSize.height;
    return 0;
}

@interface TezhipStandInView : NSObject
@property(strong) CALayer *layer;
@end
@implementation TezhipStandInView
@end

void *view_with_layer(void *layer) {
    TezhipStandInView *view = [TezhipStandInView new];
    view.layer = (__bridge CALayer *)layer;
    return (__bridge_retained void *)view;
}

void *not_a_layer(void) { return (__bridge_retained void *)[NSObject new]; }

void object_release(void *object) { CFRelease(object); }
