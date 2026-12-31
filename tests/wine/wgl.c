/* OpenGL in a Win32 program's own windows under Wine, on Tezhip's opengl32.dll. What a program draws
 * is read back, and what the window server shows is looked at through window_host.m (argument 1). `wgl.exe HOST CASE`, a process a
 * case. Wine's own tests of opengl32 check WGL's rules and errors; these check what is drawn:
 * - shown: a double-buffered window shows its swaps, upside right, and follows its size; a child window its own;
 * - front: a single-buffered window shows what glFlush ends;
 * - both: a double-buffered window's front buffer shows what glFlush ends, and keeps apart from its back one;
 * - threads: two threads draw to one window's contexts and share objects, and a context outlives the thread it was current on;
 * - fonts: wglUseFontBitmaps' and wglUseFontOutlines' characters have GDI's sizes and ink;
 * - text: wglUseFontBitmaps with a font GDI has as bitmaps alone;
 * - core: a core profile's program draws, into a pbuffer too;
 * - covered: a window another covers keeps swapping without long waits, and shows its swaps again after;
 * - memory: what the program is given addresses of (mapped buffers, fences, a debug callback's parameter).
 * The same source is a 32-bit program's test, on the 32-bit opengl32.dll. */
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s (error %lu)\n", __LINE__, #x, GetLastError());                        \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#define PROC_OF(type, name) type name = (type)(void *)wglGetProcAddress(#name)

typedef struct { uint64_t root; int32_t x, y; uint32_t color, views; } Shown;
static int (WINAPI *dispatch)(uint64_t, uint32_t, void *);
static uint64_t eyes;

static void pump(uint32_t milliseconds) {
    for (uint32_t waited = 0; waited <= milliseconds; waited += 10) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(10);
    }
}

static int open_eyes(const char *path) {
    static WCHAR wide[1024];
    size_t n = 0;
    for (const char *p = "\\??\\Z:"; *p; p++) wide[n++] = (WCHAR)*p;
    for (const char *p = path; *p && n < 1023; p++) wide[n++] = *p == '/' ? '\\' : (WCHAR)*p;
    struct { USHORT length, most; const WCHAR *text; } name = {(USHORT)(2 * n), (USHORT)(2 * n + 2), wide};
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    int (WINAPI *query)(void *, void *, uint32_t, void *, size_t, size_t *) = (void *)GetProcAddress(nt, "NtQueryVirtualMemory");
    void **pointer = (void *)GetProcAddress(nt, "__wine_unix_call_dispatcher");
    uint64_t out[2] = {0};
    EXPECT(query && pointer);
    EXPECT(query((void *)(intptr_t)-1, &name, 1002, out, sizeof(out), NULL) == 0);
    dispatch = *pointer, eyes = out[1];
    return 0;
}

/* Whether the window server shows `color` (0xRRGGBB, each part within 12: the display's profile) at the client area's x, y. Shown a
 * few refreshes late, so asked for up to 5 seconds. */
static int shows(HWND window, int x, int y, uint32_t color) {
    Shown seen = {0};
    for (int k = 0; k < 100; k++) {
        POINT at = {x, y};
        ClientToScreen(window, &at);
        seen.root = (uintptr_t)GetAncestor(window, GA_ROOT), seen.x = at.x, seen.y = at.y;
        if (dispatch(eyes, 0, &seen) == 0) {
            int off = 0;
            for (int s = 0; s < 24; s += 8) {
                int d = (int)(seen.color >> s & 255) - (int)(color >> s & 255);
                off = max(off, abs(d));
            }
            if (off <= 12) return 1;
        }
        pump(40);
    }
    fprintf(stderr, "at %d, %d: shows %06x, not %06x\n", x, y, seen.color, color);
    return 0;
}

static HWND window_at(int x, int y, int width, int height, HWND parent) {
    static int made;
    if (!made++) {
        WNDCLASSW c = {.style = CS_OWNDC, .lpfnWndProc = DefWindowProcW, .lpszClassName = L"wgl test", .hInstance = GetModuleHandleW(NULL)};
        RegisterClassW(&c);
    }
    HWND w = CreateWindowExW(0, L"wgl test", L"Tezhip WGL", (parent ? WS_CHILD : WS_POPUP) | WS_VISIBLE, x, y, width, height, parent, NULL, NULL, NULL);
    pump(50);
    return w;
}

static HDC formatted(HWND window, DWORD flags) {
    PIXELFORMATDESCRIPTOR p = {.nSize = sizeof(p), .nVersion = 1, .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | flags, .cColorBits = 24, .cDepthBits = 24};
    HDC dc = GetDC(window);
    return SetPixelFormat(dc, ChoosePixelFormat(dc, &p), &p) ? dc : NULL;
}

/* The top half red, the bottom green, by immediate mode. */
static void halves(int width, int height) {
    glViewport(0, 0, width, height);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_QUADS);
    glColor3f(1, 0, 0); glVertex2f(-1, 0); glVertex2f(1, 0); glVertex2f(1, 1); glVertex2f(-1, 1);
    glColor3f(0, 1, 0); glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 0); glVertex2f(-1, 0);
    glEnd();
}

static uint32_t pixel(int x, int y) {
    uint32_t p = 0;
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &p);
    return p & 0xffffff;
}

static int shown(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC c = wglCreateContext(dc);
    EXPECT(dc && c && wglMakeCurrent(dc, c));
    halves(200, 160);
    EXPECT(pixel(10, 150) == 0x0000ff && pixel(10, 10) == 0x00ff00);
    EXPECT(SwapBuffers(dc));
    EXPECT(shows(w, 5, 5, 0xff0000) && shows(w, 195, 155, 0x00ff00));
    /* What was drawn stays in the back buffer. */
    EXPECT(pixel(10, 150) == 0x0000ff);
    SetWindowPos(w, NULL, 90, 80, 320, 240, SWP_NOZORDER);
    pump(50);
    for (int k = 0; k < 3; k++) { halves(320, 240); EXPECT(SwapBuffers(dc)); }
    EXPECT(shows(w, 315, 5, 0xff0000) && shows(w, 315, 235, 0x00ff00));
    HWND child = window_at(40, 40, 80, 60, w);
    HDC own = formatted(child, PFD_DOUBLEBUFFER);
    EXPECT(own && wglMakeCurrent(own, c));
    glClearColor(1, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(SwapBuffers(own));
    EXPECT(shows(child, 40, 30, 0xffff00) && shows(w, 5, 5, 0xff0000));
    EXPECT(wglMakeCurrent(NULL, NULL) && wglDeleteContext(c));
    DestroyWindow(w);
    return 0;
}

static int front(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, 0);
    HGLRC c = wglCreateContext(dc);
    GLboolean two = 1;
    GLint buffer = 0;
    EXPECT(c && wglMakeCurrent(dc, c));
    glGetBooleanv(GL_DOUBLEBUFFER, &two);
    glGetIntegerv(GL_DRAW_BUFFER, &buffer);
    EXPECT(!two && buffer == GL_FRONT);
    halves(200, 160);
    glFlush();
    EXPECT(shows(w, 5, 5, 0xff0000) && shows(w, 5, 155, 0x00ff00));
    /* Drawn on, over what is there. */
    glDrawBuffer(GL_FRONT);
    glColor3f(1, 1, 1);
    glRectf(-1, -1, 0, 0);
    glFlush();
    EXPECT(glGetError() == 0 && shows(w, 5, 155, 0xffffff) && shows(w, 195, 155, 0x00ff00));
    return 0;
}

static void clear(GLenum buffer, float r, float g, float b) {
    glDrawBuffer(buffer);
    glClearColor(r, g, b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}

static int both(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC c = wglCreateContext(dc);
    GLint buffer = 0;
    EXPECT(c && wglMakeCurrent(dc, c));
    PROC_OF(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer);
    halves(200, 160);
    EXPECT(SwapBuffers(dc) && shows(w, 5, 5, 0xff0000));
    /* The front buffer has what was swapped; drawn over in part, it shows once flushed. */
    glDrawBuffer(GL_FRONT);
    glGetIntegerv(GL_DRAW_BUFFER, &buffer);
    EXPECT(buffer == GL_FRONT && glGetError() == 0);
    glColor3f(1, 1, 1);
    glRectf(-1, -1, 0, 0);
    glFlush();
    EXPECT(shows(w, 5, 155, 0xffffff) && shows(w, 5, 5, 0xff0000) && shows(w, 195, 155, 0x00ff00));
    /* The back one does not have it; each is read by its name, whichever is drawn to. */
    EXPECT(pixel(5, 5) == 0x00ff00);
    glReadBuffer(GL_FRONT);
    EXPECT(pixel(5, 5) == 0xffffff && pixel(5, 155) == 0x0000ff);
    glDrawBuffer(GL_BACK);
    EXPECT(pixel(5, 5) == 0xffffff);
    clear(GL_BACK, 0, 1, 1);
    glFlush();
    EXPECT(pixel(5, 5) == 0xffffff && shows(w, 5, 155, 0xffffff));
    glReadBuffer(GL_BACK);
    EXPECT(pixel(5, 5) == 0xffff00);
    /* The back buffer blitted to the front, as Wine's DirectDraw shows its frames. */
    glDrawBuffer(GL_FRONT);
    glBlitFramebuffer(0, 0, 200, 80, 0, 0, 200, 80, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glFlush();
    EXPECT(glGetError() == 0 && shows(w, 5, 155, 0x00ffff) && shows(w, 5, 5, 0xff0000));
    /* A swap shows the back buffer with the front one drawn to, which has it then. */
    clear(GL_BACK, 1, 0, 1);
    glDrawBuffer(GL_FRONT);
    EXPECT(SwapBuffers(dc) && shows(w, 5, 5, 0xff00ff));
    glReadBuffer(GL_FRONT);
    EXPECT(pixel(5, 5) == 0xff00ff);
    glRectf(0, 0, 1, 1);
    glFlush();
    EXPECT(shows(w, 195, 5, 0xffffff) && shows(w, 5, 5, 0xff00ff));
    /* Resized; and bound again with the front buffer still named. */
    SetWindowPos(w, NULL, 90, 80, 320, 240, SWP_NOZORDER);
    pump(50);
    EXPECT(wglMakeCurrent(NULL, NULL) && wglMakeCurrent(dc, c));
    clear(GL_FRONT, 1, 1, 0);
    glFlush();
    EXPECT(shows(w, 315, 235, 0xffff00) && shows(w, 5, 5, 0xffff00));
    clear(GL_BACK, 0, 0, 1);
    EXPECT(SwapBuffers(dc) && shows(w, 315, 235, 0x0000ff) && glGetError() == 0);
    return 0;
}

typedef struct { HDC dc; HGLRC context; HANDLE ready, go; GLuint texture; int problem; } Worker;

static DWORD WINAPI load(void *raw) {
    Worker *w = raw;
    uint32_t texel = 0xff00ffff;
    w->problem = !wglMakeCurrent(w->dc, w->context);
    glGenTextures(1, &w->texture);
    glBindTexture(GL_TEXTURE_2D, w->texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &texel);
    glFinish();
    SetEvent(w->ready);
    WaitForSingleObject(w->go, INFINITE);
    /* Ends with its context current. */
    return 0;
}

static int threads(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC c = wglCreateContext(dc), other = wglCreateContext(dc);
    EXPECT(c && other && wglShareLists(c, other) && wglMakeCurrent(dc, c));
    Worker worker = {dc, other, CreateEventW(NULL, 0, 0, NULL), CreateEventW(NULL, 0, 0, NULL), 0, 0};
    HANDLE thread = CreateThread(NULL, 0, load, &worker, 0, NULL);
    WaitForSingleObject(worker.ready, INFINITE);
    EXPECT(!worker.problem && glIsTexture(worker.texture));
    EXPECT(!wglMakeCurrent(dc, other) && GetLastError() == ERROR_BUSY);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, worker.texture);
    halves(200, 160);
    glColor3f(1, 1, 1);
    glRectf(-1, -1, 1, 1);
    EXPECT(pixel(100, 80) == 0x00ffff);
    EXPECT(SwapBuffers(dc) && shows(w, 100, 80, 0xffff00));
    SetEvent(worker.go);
    WaitForSingleObject(thread, INFINITE);
    EXPECT(wglMakeCurrent(dc, other) && wglGetCurrentContext() == other);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(pixel(5, 5) == 0x00ff00);
    EXPECT(wglDeleteContext(other) && wglDeleteContext(c));
    return 0;
}

/* The box of what is not black, in GL's coordinates. */
static RECT ink(void) {
    static uint32_t all[160][200];
    RECT r = {200, 160, 0, 0};
    glReadPixels(0, 0, 200, 160, GL_RGBA, GL_UNSIGNED_BYTE, all);
    for (int y = 0; y < 160; y++)
        for (int x = 0; x < 200; x++)
            if (all[y][x] & 0xffffff) r.left = min(r.left, x), r.right = max(r.right, x + 1), r.top = min(r.top, y), r.bottom = max(r.bottom, y + 1);
    return r;
}

static int fonts(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC c = wglCreateContext(dc);
    const MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS m;
    GLfloat raster[4];
    EXPECT(c && wglMakeCurrent(dc, c));
    HFONT font = CreateFontW(-64, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, OUT_TT_PRECIS, 0, ANTIALIASED_QUALITY, 0, L"Tahoma");
    SelectObject(dc, font);
    EXPECT(GetGlyphOutlineW(dc, 'L', GGO_BITMAP, &m, 0, NULL, &same) != GDI_ERROR);
    GLuint base = glGenLists(256);
    EXPECT(wglUseFontBitmapsA(dc, 32, 96, base + 32));
    glViewport(0, 0, 200, 160);
    glMatrixMode(GL_PROJECTION);
    glOrtho(0, 200, 0, 160, -200, 200);
    glMatrixMode(GL_MODELVIEW);
    glClear(GL_COLOR_BUFFER_BIT);
    glRasterPos2i(20, 40);
    glListBase(base);
    glCallLists(1, GL_UNSIGNED_BYTE, "L");
    glGetFloatv(GL_CURRENT_RASTER_POSITION, raster);
    RECT box = ink();
    EXPECT(box.left == 20 + m.gmptGlyphOrigin.x && box.right - box.left == (LONG)m.gmBlackBoxX);
    EXPECT(box.bottom == 40 + m.gmptGlyphOrigin.y && box.bottom - box.top == (LONG)m.gmBlackBoxY);
    EXPECT(raster[0] == 20.0f + m.gmCellIncX);
    /* An L is at its left and its bottom. */
    EXPECT(pixel(box.left + 1, box.bottom - 2) && pixel(box.right - 2, box.top + 1) && !pixel(box.right - 2, box.bottom - 2));
    /* The outlines at the same size: within a pixel. */
    GLYPHMETRICSFLOAT f[2];
    EXPECT(wglUseFontOutlinesW(dc, 'L', 1, base + 1, 0, 0, WGL_FONT_POLYGONS, f));
    EXPECT(wglUseFontOutlinesW(dc, 'O', 1, base + 2, 0, 0.5f, WGL_FONT_POLYGONS, f + 1));
    glClear(GL_COLOR_BUFFER_BIT);
    glTranslatef(20, 40, 0);
    glScalef(64, 64, 1);
    glCallList(base + 1);
    RECT drawn = ink();
    EXPECT(abs(drawn.left - box.left) <= 1 && abs(drawn.right - box.right) <= 1 && abs(drawn.top - box.top) <= 1 && abs(drawn.bottom - box.bottom) <= 1);
    EXPECT(abs((int)(f[0].gmfCellIncX * 64 + 0.5f) - m.gmCellIncX) <= 1);
    /* An O has a hole, and its front faces the viewer. */
    glLoadIdentity();
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_CULL_FACE);
    glTranslatef(20, 40, 0);
    glScalef(64, 64, 1);
    glCallList(base + 2);
    drawn = ink();
    int x = (drawn.left + drawn.right) / 2, y = (drawn.top + drawn.bottom) / 2;
    EXPECT(drawn.right - drawn.left > 30 && drawn.bottom - drawn.top > 30 && !pixel(x, y) && pixel(drawn.left + 3, y));
    EXPECT(glGetError() == 0);
    return 0;
}

static int text(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC c = wglCreateContext(dc);
    INT width = 0;
    GLfloat raster[4];
    EXPECT(c && wglMakeCurrent(dc, c));
    SelectObject(dc, GetStockObject(SYSTEM_FONT));
    GLuint base = glGenLists(256);
    EXPECT(wglUseFontBitmapsW(dc, 0, 255, base) && GetCharWidth32W(dc, 'T', 'T', &width));
    glClear(GL_COLOR_BUFFER_BIT);
    glRasterPos2f(0, 0);
    glListBase(base);
    glCallLists(1, GL_UNSIGNED_BYTE, "T");
    glGetFloatv(GL_CURRENT_RASTER_POSITION, raster);
    RECT box = ink();
    EXPECT(raster[0] == 100.0f + width && box.left >= 99 && box.right <= 100 + width && box.top >= 79 && box.bottom - box.top >= 6);
    /* A T has its bar on top. */
    int across[2] = {0, 0};
    for (int x = box.left; x < box.right; x++) across[0] += pixel(x, box.top) != 0, across[1] += pixel(x, box.bottom - 1) != 0;
    EXPECT(across[1] > across[0]);
    return 0;
}

static int core(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC first = wglCreateContext(dc);
    EXPECT(first && wglMakeCurrent(dc, first));
    PROC_OF(PFNWGLCREATECONTEXTATTRIBSARBPROC, wglCreateContextAttribsARB);
    PROC_OF(PFNWGLCREATEPBUFFERARBPROC, wglCreatePbufferARB);
    PROC_OF(PFNWGLGETPBUFFERDCARBPROC, wglGetPbufferDCARB);
    PROC_OF(PFNGLCREATESHADERPROC, glCreateShader);
    PROC_OF(PFNGLSHADERSOURCEPROC, glShaderSource);
    PROC_OF(PFNGLCOMPILESHADERPROC, glCompileShader);
    PROC_OF(PFNGLCREATEPROGRAMPROC, glCreateProgram);
    PROC_OF(PFNGLATTACHSHADERPROC, glAttachShader);
    PROC_OF(PFNGLLINKPROGRAMPROC, glLinkProgram);
    PROC_OF(PFNGLUSEPROGRAMPROC, glUseProgram);
    PROC_OF(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays);
    PROC_OF(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray);
    EXPECT(wglCreateContextAttribsARB && wglCreatePbufferARB && glLinkProgram && !wglGetProcAddress("glClear") && !wglGetProcAddress("eglGetDisplay"));
    const int attributes[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 4, WGL_CONTEXT_MINOR_VERSION_ARB, 1, WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
    HGLRC c = wglCreateContextAttribsARB(dc, NULL, attributes);
    EXPECT(c && wglMakeCurrent(dc, c) && wglDeleteContext(first));
    EXPECT(strstr((const char *)glGetString(GL_VERSION), "Core Profile"));
    const char *vertex = "#version 410 core\nvoid main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); gl_Position = vec4(p * 4.0 - 1.0, 0.0, 1.0); }";
    const char *fragment = "#version 410 core\nout vec4 color; void main() { color = vec4(gl_FragCoord.x < 50.0 ? 1.0 : 0.0, 0.0, 1.0, 1.0); }";
    GLuint p = glCreateProgram(), v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER), array;
    glShaderSource(v, 1, &vertex, NULL), glCompileShader(v), glAttachShader(p, v);
    glShaderSource(f, 1, &fragment, NULL), glCompileShader(f), glAttachShader(p, f);
    glLinkProgram(p), glUseProgram(p);
    glGenVertexArrays(1, &array), glBindVertexArray(array);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    EXPECT(glGetError() == 0 && pixel(10, 10) == 0xff00ff && pixel(100, 10) == 0xff0000);
    EXPECT(SwapBuffers(dc) && shows(w, 10, 80, 0xff00ff) && shows(w, 150, 80, 0x0000ff));
    HPBUFFERARB buffer = wglCreatePbufferARB(dc, GetPixelFormat(dc), 600, 400, NULL);
    HDC off = wglGetPbufferDCARB(buffer);
    EXPECT(buffer && off && wglMakeCurrent(off, c));
    glViewport(0, 0, 600, 400);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    EXPECT(pixel(10, 399) == 0xff00ff && pixel(599, 399) == 0xff0000 && glGetError() == 0);
    return 0;
}

static int covered(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC c = wglCreateContext(dc);
    EXPECT(c && wglMakeCurrent(dc, c));
    for (int k = 0; k < 60; k++) { halves(200, 160); EXPECT(SwapBuffers(dc)); }
    HWND over = CreateWindowExW(WS_EX_TOPMOST, L"wgl test", L"over", WS_POPUP | WS_VISIBLE, 20, 20, 300, 260, NULL, NULL, NULL, NULL);
    /* macOS keeps a covered window's images for up to a second. */
    DWORD worst = 0;
    for (DWORD begin = GetTickCount(), last = begin; last - begin < 3000;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        halves(200, 160);
        EXPECT(SwapBuffers(dc));
        const DWORD now = GetTickCount();
        worst = max(worst, now - last), last = now;
    }
    if (worst >= 500) fprintf(stderr, "a swap took %lu ms\n", worst);
    EXPECT(worst < 500);
    DestroyWindow(over);
    pump(200);
    glClearColor(1, 1, 0, 1);
    for (int k = 0; k < 10; k++) { glClear(GL_COLOR_BUFFER_BIT); EXPECT(SwapBuffers(dc)); }
    EXPECT(shows(w, 100, 80, 0xffff00));
    /* What a covered window drew last is there when it is uncovered, though the program draws no more. */
    for (int last = 0; last < 2; last++) {
        over = CreateWindowExW(WS_EX_TOPMOST, L"wgl test", L"over", WS_POPUP | WS_VISIBLE, 20, 20, 300, 260, NULL, NULL, NULL, NULL);
        pump(700);
        glClearColor(0, last, 1, 1);
        for (int k = 0; k < (last ? 20 : 1); k++) { glClear(GL_COLOR_BUFFER_BIT); EXPECT(SwapBuffers(dc)); }
        pump(700);
        DestroyWindow(over);
        EXPECT(shows(w, 100, 80, last ? 0x00ffff : 0x0000ff));
    }
    return 0;
}

typedef struct { int calls, wrong; } Said;

static void APIENTRY said(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *text, const void *mine) {
    Said *s = (Said *)mine;
    s->calls++;
    s->wrong += source != GL_DEBUG_SOURCE_APPLICATION || type != GL_DEBUG_TYPE_MARKER || id != 7 || severity != GL_DEBUG_SEVERITY_HIGH || length != 5 || memcmp(text, "hello", 6);
    /* OpenGL and the system called from within, as programs log. */
    s->wrong += !glIsEnabled(GL_DEBUG_OUTPUT) || !wglGetCurrentDC();
    Sleep(0);
    s->wrong += !GetDesktopWindow();
}

static int memory(void) {
    HWND w = window_at(60, 60, 200, 160, NULL);
    HDC dc = formatted(w, PFD_DOUBLEBUFFER);
    HGLRC c = wglCreateContext(dc);
    EXPECT(c && wglMakeCurrent(dc, c));
    PROC_OF(PFNGLGENBUFFERSPROC, glGenBuffers);
    PROC_OF(PFNGLBINDBUFFERPROC, glBindBuffer);
    PROC_OF(PFNGLDELETEBUFFERSPROC, glDeleteBuffers);
    PROC_OF(PFNGLBUFFERDATAPROC, glBufferData);
    PROC_OF(PFNGLBUFFERSTORAGEPROC, glBufferStorage);
    PROC_OF(PFNGLGETBUFFERSUBDATAPROC, glGetBufferSubData);
    PROC_OF(PFNGLMAPBUFFERPROC, glMapBuffer);
    PROC_OF(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange);
    PROC_OF(PFNGLUNMAPBUFFERPROC, glUnmapBuffer);
    PROC_OF(PFNGLGETBUFFERPOINTERVPROC, glGetBufferPointerv);
    PROC_OF(PFNGLFENCESYNCPROC, glFenceSync);
    PROC_OF(PFNGLCLIENTWAITSYNCPROC, glClientWaitSync);
    PROC_OF(PFNGLISSYNCPROC, glIsSync);
    PROC_OF(PFNGLDELETESYNCPROC, glDeleteSync);
    PROC_OF(PFNGLDEBUGMESSAGECALLBACKPROC, glDebugMessageCallback);
    PROC_OF(PFNGLDEBUGMESSAGEINSERTPROC, glDebugMessageInsert);
    enum { count = 1 << 18 };
    static uint32_t in[count], out[count];
    for (uint32_t k = 0; k < count; k++) in[k] = k * 2654435761u;
    GLuint b[2];
    void *asked = NULL;
    glGenBuffers(2, b);
    glBindBuffer(GL_ARRAY_BUFFER, b[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof(in), in, GL_DYNAMIC_DRAW);
    /* Read, written in part, and written anew; many times, as a program that streams does. */
    uint32_t *p = glMapBuffer(GL_ARRAY_BUFFER, GL_READ_ONLY);
    EXPECT(p && !memcmp(p, in, sizeof(in)));
    glGetBufferPointerv(GL_ARRAY_BUFFER, GL_BUFFER_MAP_POINTER, &asked);
    EXPECT(asked == p && glUnmapBuffer(GL_ARRAY_BUFFER));
    for (uint32_t round = 1; round <= 300; round++) {
        const uint32_t at = round * 97 % (count - 64);
        p = glMapBufferRange(GL_ARRAY_BUFFER, at * 4, 64 * 4, GL_MAP_WRITE_BIT | (round % 3 ? 0 : GL_MAP_INVALIDATE_RANGE_BIT));
        EXPECT(p);
        for (uint32_t k = 0; k < 64; k++) in[at + k] = p[k] = round ^ k;
        EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    }
    glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(out), out);
    EXPECT(!memcmp(in, out, sizeof(in)));
    p = glMapBufferRange(GL_ARRAY_BUFFER, 0, sizeof(in), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
    EXPECT(p);
    for (uint32_t k = 0; k < count; k++) p[k] = in[k] = ~k;
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(out), out);
    EXPECT(!memcmp(in, out, sizeof(in)));
    /* A buffer mapped while it is drawn from: a triangle over the window, then none of it. */
    const GLbitfield kept = GL_MAP_WRITE_BIT | GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glBindBuffer(GL_ARRAY_BUFFER, b[1]);
    glBufferStorage(GL_ARRAY_BUFFER, 4096, NULL, kept);
    float *corner = glMapBufferRange(GL_ARRAY_BUFFER, 0, 4096, kept);
    EXPECT(corner && glGetError() == 0);
    glVertexPointer(2, GL_FLOAT, 0, (void *)64);
    glEnableClientState(GL_VERTEX_ARRAY);
    glColor3f(0, 1, 0);
    for (int round = 0; round < 4; round++) {
        const float full[] = {-1, -1, 3, -1, -1, 3}, none[] = {0, 0, 0, 0, 0, 0};
        memcpy(corner + 16, round & 1 ? none : full, sizeof(full));
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        EXPECT(pixel(20, 20) == (round & 1 ? 0u : 0x00ff00u));
    }
    GLsync s[3] = {glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0)};
    EXPECT(s[0] && s[1] && s[2] && s[0] != s[1] && s[1] != s[2]);
    glDeleteSync(s[1]);
    EXPECT(glIsSync(s[0]) && !glIsSync(s[1]) && glIsSync(s[2]));
    for (int k = 0; k < 3; k += 2) {
        GLenum was = glClientWaitSync(s[k], GL_SYNC_FLUSH_COMMANDS_BIT, 5000000000ull);
        EXPECT(was == GL_CONDITION_SATISFIED || was == GL_ALREADY_SIGNALED);
        glDeleteSync(s[k]);
    }
    EXPECT(glGetError() == 0 && !glIsSync((GLsync)(uintptr_t)0x12345678));
    Said seen = {0, 0};
    glEnable(GL_DEBUG_OUTPUT);
    glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    glDebugMessageCallback(said, &seen);
    for (int k = 0; k < 100; k++) glDebugMessageInsert(GL_DEBUG_SOURCE_APPLICATION, GL_DEBUG_TYPE_MARKER, 7, GL_DEBUG_SEVERITY_HIGH, k & 1 ? 5 : -1, "hello");
    EXPECT(seen.calls == 100 && !seen.wrong);
    glDebugMessageCallback(NULL, NULL);
    glDeleteBuffers(2, b);
    EXPECT(glGetError() == 0 && wglMakeCurrent(NULL, NULL) && wglDeleteContext(c));
    return 0;
}

int main(int argc, char **argv) {
    static const struct { const char *name; int (*run)(void); } cases[] = {{"shown", shown}, {"front", front}, {"both", both}, {"threads", threads}, {"fonts", fonts}, {"text", text}, {"core", core}, {"covered", covered}, {"memory", memory}};
    if (argc < 3 || open_eyes(argv[1])) return 2;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++)
        if (!strcmp(cases[k].name, argv[2])) return cases[k].run();
    return 2;
}
