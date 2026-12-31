// Compiles a vertex and a fragment stage's MSL into a render pipeline and prints Metal's
// reflection of the buffers each stage binds, one line each, sorted:
//   <stage> push                           push constants at buffer 0
//   <stage> set N direct                   set N bound directly as a buffer
//   <stage> set N offset O texture|sampler|pointer
//                                          a member of set N's argument buffer, at byte O
//   <stage> buffer I                       any other buffer
// Padding members and the size table (buffer 25) are left out. Vertex inputs read one
// buffer at index 16, which no stage binds otherwise.
//
// usage: msl_layout VERTEX.msl FRAGMENT.msl
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>

static const NSUInteger vertex_buffer = 16, sizes_buffer = 25, argument_base = 26, argument_sets = 4;

static id<MTLFunction> load(id<MTLDevice> gpu, const char *path) {
    NSError *error = nil;
    NSString *source = [NSString stringWithContentsOfFile:@(path) encoding:NSUTF8StringEncoding error:&error];
    if (!source) { NSLog(@"%s: %@", path, error); return nil; }
    id<MTLLibrary> library = [gpu newLibraryWithSource:source options:nil error:&error];
    if (!library) { NSLog(@"%s: %@", path, error); return nil; }
    return [library newFunctionWithName:@"main0"];
}

static MTLVertexFormat format(MTLDataType type) {
    switch (type) {
        case MTLDataTypeFloat: return MTLVertexFormatFloat;
        case MTLDataTypeFloat2: return MTLVertexFormatFloat2;
        case MTLDataTypeFloat3: return MTLVertexFormatFloat3;
        case MTLDataTypeFloat4: return MTLVertexFormatFloat4;
        case MTLDataTypeInt: return MTLVertexFormatInt;
        case MTLDataTypeInt2: return MTLVertexFormatInt2;
        case MTLDataTypeInt3: return MTLVertexFormatInt3;
        case MTLDataTypeInt4: return MTLVertexFormatInt4;
        case MTLDataTypeUInt: return MTLVertexFormatUInt;
        case MTLDataTypeUInt2: return MTLVertexFormatUInt2;
        case MTLDataTypeUInt3: return MTLVertexFormatUInt3;
        case MTLDataTypeUInt4: return MTLVertexFormatUInt4;
        default: return MTLVertexFormatInvalid;
    }
}

static const char *member_kind(MTLDataType type) {
    switch (type) {
        case MTLDataTypeTexture: return "texture";
        case MTLDataTypeSampler: return "sampler";
        case MTLDataTypePointer: return "pointer";
        default: return NULL;
    }
}

static BOOL describe(NSMutableArray<NSString *> *lines, const char *stage, NSArray<id<MTLBinding>> *bindings) {
    for (id<MTLBinding> binding in bindings) {
        if (binding.type != MTLBindingTypeBuffer) continue;
        id<MTLBufferBinding> buffer = (id<MTLBufferBinding>)binding;
        NSUInteger index = buffer.index;
        if (index == sizes_buffer || index == vertex_buffer) continue;
        if (index == 0) { [lines addObject:[NSString stringWithFormat:@"%s push", stage]]; continue; }
        if (index < argument_base || index >= argument_base + argument_sets) {
            [lines addObject:[NSString stringWithFormat:@"%s buffer %lu", stage, (unsigned long)index]];
            continue;
        }
        NSUInteger set = index - argument_base;
        if (buffer.bufferDataType != MTLDataTypeStruct) {
            [lines addObject:[NSString stringWithFormat:@"%s set %lu direct", stage, (unsigned long)set]];
            continue;
        }
        for (MTLStructMember *member in buffer.bufferStructType.members) {
            if ([member.name hasPrefix:@"rumi_pad"]) continue;
            const char *kind = member_kind(member.dataType);
            if (!kind) { fprintf(stderr, "%s set %lu: unexpected member %s\n", stage, (unsigned long)set, member.name.UTF8String); return NO; }
            [lines addObject:[NSString stringWithFormat:@"%s set %lu offset %lu %s", stage, (unsigned long)set,
                (unsigned long)member.offset, kind]];
        }
    }
    return YES;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc != 3) { fprintf(stderr, "usage: msl_layout VERTEX.msl FRAGMENT.msl\n"); return 2; }
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        if (!gpu) { fprintf(stderr, "Metal device unavailable\n"); return 1; }
        id<MTLFunction> vertex = load(gpu, argv[1]), fragment = load(gpu, argv[2]);
        if (!vertex || !fragment) return 1;

        MTLRenderPipelineDescriptor *descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = vertex;
        descriptor.fragmentFunction = fragment;
        descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
        MTLVertexDescriptor *inputs = [MTLVertexDescriptor vertexDescriptor];
        NSUInteger stride = 0;
        for (MTLVertexAttribute *attribute in vertex.vertexAttributes) {
            if (!attribute.active) continue;
            MTLVertexFormat kind = format(attribute.attributeType);
            if (kind == MTLVertexFormatInvalid) { fprintf(stderr, "unexpected vertex input %s\n", attribute.name.UTF8String); return 1; }
            inputs.attributes[attribute.attributeIndex].format = kind;
            inputs.attributes[attribute.attributeIndex].bufferIndex = vertex_buffer;
            inputs.attributes[attribute.attributeIndex].offset = 16 * attribute.attributeIndex;
            if (16 * (attribute.attributeIndex + 1) > stride) stride = 16 * (attribute.attributeIndex + 1);
        }
        if (stride) {
            inputs.layouts[vertex_buffer].stride = stride;
            descriptor.vertexDescriptor = inputs;
        }

        NSError *error = nil;
        MTLAutoreleasedRenderPipelineReflection reflection = nil;
        id<MTLRenderPipelineState> state = [gpu newRenderPipelineStateWithDescriptor:descriptor
            options:MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo reflection:&reflection error:&error];
        if (!state) { NSLog(@"pipeline: %@", error); return 1; }
        NSMutableArray<NSString *> *lines = [NSMutableArray array];
        if (!describe(lines, "vertex", reflection.vertexBindings) || !describe(lines, "fragment", reflection.fragmentBindings)) return 1;
        [lines sortUsingSelector:@selector(compare:)];
        for (NSString *line in lines) printf("%s\n", line.UTF8String);
    }
    return 0;
}
