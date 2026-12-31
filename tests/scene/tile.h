#ifndef TEZHIP_TILE_H
#define TEZHIP_TILE_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

enum { width = 32, height = 32 };
static const float vertices[][2] = {{-1,-1},{1,-1},{1,1},{-1,1}};
static const uint16_t indices[] = {0,1,2,0,2,3};
static const uint8_t tiles[2][4][4] = {
    {{200,60,30,255},{230,180,35,255},{45,130,65,255},{40,55,80,255}},
    {{70,110,210,255},{105,40,155,255},{170,195,45,255},{225,105,25,255}}
};
// Discard, Update and Copy draw the tint scene but write one material buffer
// before every draw, by WRITE_DISCARD map, UpdateSubresource, or CopyResource
// from a prebuilt material (D3D11 only).
// Materials alternates pipelines: even draws use the tile shader, odd draws the
// tint shader with their own material (Direct3D 10 to 12). Threaded records the grid
// into TEZHIP_SCENE_THREADS command lists on as many threads, repeating it
// draws/256 times and setting vertex and index buffers before every draw, as
// engines drawing many meshes do (D3D12 only). Dynamic draws the tint scene from one
// set whose dynamic uniform buffer moves to each draw's material, and Pushed draws it
// with each draw's tint in push constants (Vulkan only). Mixed draws the materials scene
// from one set per texture whose material is a dynamic uniform buffer beside the texture,
// moved to each draw's material (Vulkan only). Bindless draws Pushed's scene from one
// update-after-bind set of 4,096 textures bound once a frame, each draw pushing its texture's
// index after its tint (Vulkan with descriptor indexing only). ThreadedTint draws Threaded's scene
// with the tint shader, each draw writing one material buffer first by a WRITE_DISCARD map on its
// deferred context (D3D11 only).
// Presented draws the grid and presents a swap chain after each frame (D3D12 and D3D9).
// Direct3D 9's own scenes draw the grid's image other ways (tests/d3d9/scene.c): States9 with eight more
// Set* calls a draw (six redundant, two toggling ZWRITEENABLE and ALPHABLENDENABLE), FixedFunction through
// the lit, textured fixed-function pipeline with a world transform set every draw, UserPointer by
// DrawPrimitiveUP triangle fans, Sprites from a dynamic vertex buffer locked DISCARD then NOOVERWRITE for
// each draw's quad, and StateBlocks applying a state block (holding the texture) every draw.
// OpenGL 3.3's own (tests/gl/scene3.c): UniformRanges and MappedRanges draw the tint scene from a range of a uniform
// buffer a draw, prebuilt or written through glMapBufferRange first; VertexArrays the grid from a vertex array object a
// cell; Instanced the tint scene, each draw a cell's four pixels as instances.
enum SceneMode { Batched, Grid, ScissorOnly, Tinted, Discard, Update, Copied, Materials, Threaded, Dynamic, Pushed, Mixed, Bindless,
                 ThreadedTint, Presented, States9, FixedFunction, UserPointer, Sprites, StateBlocks,
                 UniformRanges, MappedRanges, VertexArrays, Instanced };
static int scene_threaded(enum SceneMode mode) { return mode==Threaded || mode==ThreadedTint; }
typedef struct { unsigned x,y,w,h,texture; unsigned long repeats; } SceneBatch;
static enum SceneMode scene_mode(void) {
    const char *mode=getenv("TEZHIP_SCENE");
    if (!mode || !strcmp(mode,"batched")) return Batched;
    if (!strcmp(mode,"tint")) return Tinted;
    if (!strcmp(mode,"grid")) return Grid;
    if (!strcmp(mode,"scissor")) return ScissorOnly;
    if (!strcmp(mode,"discard")) return Discard;
    if (!strcmp(mode,"update")) return Update;
    if (!strcmp(mode,"copy")) return Copied;
    if (!strcmp(mode,"materials")) return Materials;
    if (!strcmp(mode,"threads")) return Threaded;
    if (!strcmp(mode,"threads-tint")) return ThreadedTint;
    if (!strcmp(mode,"dynamic")) return Dynamic;
    if (!strcmp(mode,"push")) return Pushed;
    if (!strcmp(mode,"mixed")) return Mixed;
    if (!strcmp(mode,"bindless")) return Bindless;
    if (!strcmp(mode,"present")) return Presented;
    if (!strcmp(mode,"states9")) return States9;
    if (!strcmp(mode,"ff")) return FixedFunction;
    if (!strcmp(mode,"up")) return UserPointer;
    if (!strcmp(mode,"sprites")) return Sprites;
    if (!strcmp(mode,"stateblock")) return StateBlocks;
    if (!strcmp(mode,"ranges")) return UniformRanges;
    if (!strcmp(mode,"mapped")) return MappedRanges;
    if (!strcmp(mode,"vaos")) return VertexArrays;
    if (!strcmp(mode,"instanced")) return Instanced;
    fprintf(stderr,"unknown scene %s\n",mode); exit(2);
}
static unsigned batch_count(enum SceneMode mode,unsigned long draws) {
    // Threaded may repeat the grid, so a multiple of 256 draws is allowed there.
    if (mode!=Batched && draws!=256 && !(scene_threaded(mode) && draws%256==0)) {
        fprintf(stderr,"grid needs exactly 256 draws\n"); exit(2);
    }
    return mode==Batched ? (draws==1 ? 1 : 2) : 256;
}
static SceneBatch scene_batch(enum SceneMode mode,unsigned long draws,unsigned index) {
    if (mode==Batched) {
        unsigned w=draws==1 ? width : width/2;
        return (SceneBatch){index*w,0,w,height,index,draws==1 ? 1 : index ? draws-draws/2 : draws/2};
    }
    // Rotate odd rows one cell so consecutive bindings alternate even at row boundaries.
    unsigned row=index/16, col=(index+(row&1))%16;
    return (SceneBatch){col*(width/16),row*(height/16),width/16,height/16,mode==ScissorOnly ? 0 : index%2,1};
}
static int scene_tinted(enum SceneMode mode) {
    return mode==Tinted || mode==Discard || mode==Update || mode==Copied || mode==Dynamic || mode==Pushed || mode==Bindless ||
        mode==ThreadedTint || mode==UniformRanges || mode==MappedRanges || mode==Instanced;
}
typedef struct { float reserved[4], rgba[4]; } Material;
static inline void scene_tint(unsigned draw, Material *material) {
    memset(material->reserved,0,sizeof(material->reserved));
    float *rgba=material->rgba;
    for (unsigned channel=0;channel<3;++channel) rgba[channel]=(draw%4!=channel);
    rgba[3]=(float)draw/255.0f;
}
static int check_pixels(const uint8_t *pixels,size_t pitch,unsigned long draws,enum SceneMode mode) {
    for (unsigned y=0; y<height; ++y) for (unsigned x=0; x<width; ++x) {
        const unsigned right = x >= width/2;
        unsigned texture=(mode==Grid || mode==Presented || mode==Materials || mode==Mixed || mode==Threaded || scene_tinted(mode) ||
                          mode>=States9) ? ((x/(width/16)+y/(height/16))&1) :
                         mode==ScissorOnly || draws==1 ? 0 : right;
        uint8_t expected[4];
        memcpy(expected,tiles[texture][2*(y >= height/2) + right],sizeof(expected));
        unsigned row=y/(height/16), column=x/(width/16);
        unsigned draw=row*16+(column+16-(row&1))%16;
        if (scene_tinted(mode) || ((mode==Materials || mode==Mixed) && draw%2)) {
            if (draw%4<3) expected[draw%4]=0;
            expected[3]=(uint8_t)draw;
        }
        const uint8_t *actual = pixels + y*pitch + x*4;
        if (memcmp(expected, actual, 4)) {
            fprintf(stderr,"pixel (%u,%u): got %u %u %u %u, expected %u %u %u %u\n",
                    x,y,actual[0],actual[1],actual[2],actual[3],expected[0],expected[1],expected[2],expected[3]);
            return 1;
        }
    }
    return 0;
}
#endif
