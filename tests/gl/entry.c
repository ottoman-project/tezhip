// Tezhip's OpenGL ES and EGL entry points. libEGL.dylib and libGLESv2.dylib, opened
// by path as applications open them, re-export one libtezhip_gl. eglGetProcAddress finds the
// commands Tezhip implements and no others, GL commands without a current context return zero,
// client extensions answer without a display, and each thread keeps its own EGL error.
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static PFNEGLGETERRORPROC get_error;

static void *other_thread(void *unused) {
    (void)unused;
    // This thread has made no EGL call: its error is EGL_SUCCESS whatever the first thread's is.
    return (void *)(size_t)(get_error() == EGL_SUCCESS);
}

int main(int argc, char **argv) {
    // argv[1] and argv[2]: libEGL.dylib's and libGLESv2.dylib's paths.
    EXPECT(argc == 3);
    void *egl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!egl) fprintf(stderr, "%s\n", dlerror());
    EXPECT(egl != NULL);
    void *gles = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    if (!gles) fprintf(stderr, "%s\n", dlerror());
    EXPECT(gles != NULL);

    PFNEGLGETPROCADDRESSPROC get_proc = (PFNEGLGETPROCADDRESSPROC)dlsym(egl, "eglGetProcAddress");
    PFNEGLQUERYSTRINGPROC query = (PFNEGLQUERYSTRINGPROC)dlsym(egl, "eglQueryString");
    get_error = (PFNEGLGETERRORPROC)dlsym(egl, "eglGetError");
    PFNGLGETERRORPROC gl_get_error = (PFNGLGETERRORPROC)dlsym(gles, "glGetError");
    EXPECT(get_proc && query && get_error && gl_get_error);

    // Both names lead to one image, libtezhip_gl.
    Dl_info from_egl, from_gles;
    EXPECT(dladdr((const void *)get_proc, &from_egl) && dladdr((const void *)gl_get_error, &from_gles));
    EXPECT(strcmp(from_egl.dli_fname, from_gles.dli_fname) == 0);
    EXPECT(strstr(from_egl.dli_fname, "libtezhip_gl.dylib") != NULL);

    // eglGetProcAddress finds core commands too (EGL_KHR_client_get_all_proc_addresses), and
    // nothing Tezhip does not implement.
    EXPECT(get_proc("glGetError") == (__eglMustCastToProperFunctionPointerType)gl_get_error);
    EXPECT(get_proc("eglQueryString") == (__eglMustCastToProperFunctionPointerType)query);
    EXPECT(get_proc("glNotACommand") == NULL);
    EXPECT(get_proc("glGetErro") == NULL);
    EXPECT(get_proc(NULL) == NULL);

    // No context is current: GL commands do nothing and return zero.
    EXPECT(gl_get_error() == GL_NO_ERROR);

    // Client queries need no display; other queries need one.
    EXPECT(get_error() == EGL_SUCCESS);
    const char *extensions = query(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    EXPECT(extensions != NULL);
    EXPECT(strcmp(extensions, "EGL_EXT_client_extensions EGL_EXT_platform_base EGL_KHR_client_get_all_proc_addresses EGL_MESA_platform_surfaceless") == 0);
    EXPECT(get_error() == EGL_SUCCESS);
    EXPECT(query(EGL_NO_DISPLAY, EGL_VENDOR) == NULL);

    // The error belongs to this thread; reading it resets it.
    pthread_t thread;
    void *other_ok = NULL;
    EXPECT(pthread_create(&thread, NULL, other_thread, NULL) == 0);
    EXPECT(pthread_join(thread, &other_ok) == 0);
    EXPECT(other_ok == (void *)1);
    EXPECT(get_error() == EGL_BAD_DISPLAY);
    EXPECT(get_error() == EGL_SUCCESS);

    printf("gl entry points: ok\n");
    return 0;
}
