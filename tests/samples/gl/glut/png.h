// What mesa-demos' readtex.c takes of libpng's simplified API, over macOS's ImageIO.
#ifndef TEZHIP_SAMPLES_PNG_H
#define TEZHIP_SAMPLES_PNG_H
#include <string.h>
#ifdef _WIN32
// (Windows programs, tests/wine/gl_samples.py: by the stb_image.h LearnOpenGL carries.)
#include <stdlib.h>
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#include "stb_image.h"
enum { PNG_IMAGE_VERSION = 1, PNG_FORMAT_FLAG_ALPHA = 1, PNG_FORMAT_RGB = 2, PNG_FORMAT_RGBA = 3 };
typedef struct { unsigned char *opaque; unsigned version, width, height, format, flags; } png_image;

static int png_image_begin_read_from_file(png_image *image, const char *path) {
    int w = 0, h = 0, parts = 0;
    image->opaque = stbi_load(path, &w, &h, &parts, 4);
    image->width = (unsigned)w; image->height = (unsigned)h;
    image->flags = parts == 2 || parts == 4 ? PNG_FORMAT_FLAG_ALPHA : 0;
    return image->opaque != NULL;
}
static void png_image_free(png_image *image) { free(image->opaque); image->opaque = NULL; }
static int png_image_finish_read(png_image *image, const void *background, void *buffer, int stride, void *map) {
    const size_t w = image->width, h = image->height, n = image->format == PNG_FORMAT_RGBA ? 4 : 3, row = stride < 0 ? (size_t)-stride : (size_t)stride;
    for (size_t y = 0; y < h; y++)
        for (size_t x = 0; x < w; x++) memcpy((unsigned char *)buffer + (stride < 0 ? h - 1 - y : y) * row + x * n, image->opaque + (y * w + x) * 4, n);
    png_image_free(image);
    return 1;
}
#else
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
enum { PNG_IMAGE_VERSION = 1, PNG_FORMAT_FLAG_ALPHA = 1, PNG_FORMAT_RGB = 2, PNG_FORMAT_RGBA = 3 };
typedef struct { CGImageRef opaque; unsigned version, width, height, format, flags; } png_image;

static int png_image_begin_read_from_file(png_image *image, const char *path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, NULL);
    CFRelease(url);
    if (!source) return 0;
    image->opaque = CGImageSourceCreateImageAtIndex(source, 0, NULL);
    CFRelease(source);
    if (!image->opaque) return 0;
    image->width = (unsigned)CGImageGetWidth(image->opaque);
    image->height = (unsigned)CGImageGetHeight(image->opaque);
    const CGImageAlphaInfo alpha = CGImageGetAlphaInfo(image->opaque);
    image->flags = alpha == kCGImageAlphaNone || alpha == kCGImageAlphaNoneSkipLast || alpha == kCGImageAlphaNoneSkipFirst ? 0 : PNG_FORMAT_FLAG_ALPHA;
    return 1;
}
static void png_image_free(png_image *image) { if (image->opaque) CGImageRelease(image->opaque); image->opaque = NULL; }
// The rows of 8-bit colors, the last first where `stride` is negative.
static int png_image_finish_read(png_image *image, const void *background, void *buffer, int stride, void *map) {
    const size_t w = image->width, h = image->height, n = image->format == PNG_FORMAT_RGBA ? 4 : 3, row = stride < 0 ? (size_t)-stride : (size_t)stride;
    unsigned char *all = calloc(h, w * 4);
    CGColorSpaceRef space = CGImageGetColorSpace(image->opaque);
    const int rgb = space && CGColorSpaceGetModel(space) == kCGColorSpaceModelRGB;
    CGColorSpaceRef own = rgb ? NULL : CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(all, w, h, 8, w * 4, rgb ? space : own, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    if (context) {
        CGContextDrawImage(context, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), image->opaque);
        for (size_t y = 0; y < h; y++) for (size_t x = 0; x < w; x++) {
            const unsigned char *from = all + (y * w + x) * 4;
            unsigned char *to = (unsigned char *)buffer + (stride < 0 ? h - 1 - y : y) * row + x * n;
            for (size_t k = 0; k < 3; k++) to[k] = from[3] ? (unsigned char)(from[k] * 255 / from[3]) : 0;
            if (n == 4) to[3] = from[3];
        }
        CGContextRelease(context);
    }
    if (own) CGColorSpaceRelease(own);
    free(all);
    png_image_free(image);
    return context != NULL;
}
#endif
#endif
