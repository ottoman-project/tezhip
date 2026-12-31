// GLUT over GLFW for the mesa-demos samples (gl/glut/GLUT/glut.h): one window, whose framebuffer is as large as the program asks for
// whatever the display's scale. The clock counts frames (gl/glfw_sample.h). A capture run draws again and again until the frame is
// captured, as a window uncovered would be, and takes input from TEZHIP_SAMPLES_INPUT after the first frame: words `kX` (a key),
// `sN` (a special key), `mB,X,Y` (button B pressed and released at X, Y) and `n` (a further frame first).
// Shapes are GLUT's with quadrilateral strips and GLU's quadrics; the teapot is a pot of Bezier patches of its own, drawn by
// evaluators with automatic normals as GLUT 3.7's.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#ifdef TEZHIP_SAMPLES_GLAD
#include "glad/gl.h"
#endif
#include "GLUT/glut.h"

static GLFWwindow *window;
static float scale = 1;     // framebuffer pixels a point
static unsigned mode;
static int wide = 300, high = 300, posted = 1, visible_told, menu_count, seen_width, seen_height, modifiers, held = -1;
static void (*display)(void), (*reshape)(int, int), (*key)(unsigned char, int, int), (*special)(int, int, int), (*mouse)(int, int, int, int), (*motion)(int, int),
    (*passive)(int, int), (*idle)(void), (*visibility)(int);
static struct { void (*f)(int); int value; double at; } timers[16];

#ifdef TEZHIP_SAMPLES_GLAD
// In place of glad's loader, which opens Apple's OpenGL on macOS.
int tezhip_samples_load_gl(void) { return gladLoadGL((GLADloadfunc)glfwGetProcAddress); }
void tezhip_samples_unload_gl(void) {}
#endif

// Milliseconds: while a frame is captured, 16 for each displayed, so that what moves by the time is the same in every run.
static int displayed;
static double now(void) { return getenv("TEZHIP_SAMPLES_CAPTURE") ? displayed * 16 : glfwGetTime() * 1000; }

void glutInit(int *argc, char **argv) { if (!glfwInit()) exit(5); }
void glutInitDisplayMode(unsigned m) { mode = m; }
void glutInitWindowSize(int width, int height) { wide = width; high = height; }
void glutInitWindowPosition(int x, int y) {}

static void on_key(GLFWwindow *w, int k, int scan, int action, int mods) {
    modifiers = (mods & GLFW_MOD_SHIFT ? GLUT_ACTIVE_SHIFT : 0) | (mods & GLFW_MOD_CONTROL ? GLUT_ACTIVE_CTRL : 0) | (mods & GLFW_MOD_ALT ? GLUT_ACTIVE_ALT : 0);
    if (action == GLFW_RELEASE) return;
    if (k == GLFW_KEY_ESCAPE && key) key(27, 0, 0);
    const int from[4] = {GLFW_KEY_LEFT, GLFW_KEY_UP, GLFW_KEY_RIGHT, GLFW_KEY_DOWN};
    for (int n = 0; n < 4; n++) if (k == from[n] && special) special(GLUT_KEY_LEFT + n, 0, 0);
}
static void on_char(GLFWwindow *w, unsigned c) { if (key && c < 256) key((unsigned char)c, 0, 0); }
static void on_mouse(GLFWwindow *w, int button, int action, int mods) {
    double x, y;
    glfwGetCursorPos(w, &x, &y);
    x *= scale; y *= scale;
    held = action == GLFW_PRESS ? button : -1;
    if (mouse) mouse(button == GLFW_MOUSE_BUTTON_RIGHT ? GLUT_RIGHT_BUTTON : button == GLFW_MOUSE_BUTTON_MIDDLE ? GLUT_MIDDLE_BUTTON : GLUT_LEFT_BUTTON, action == GLFW_PRESS ? GLUT_DOWN : GLUT_UP, (int)x, (int)y);
}
static void on_move(GLFWwindow *w, double x, double y) { x *= scale; y *= scale; if (held >= 0 && motion) motion((int)x, (int)y); else if (held < 0 && passive) passive((int)x, (int)y); }
static void on_uncover(GLFWwindow *w) { posted = 1; }

int glutCreateWindow(const char *title) {
    // (GLFW's hint for that leaves EGL's windows at the display's scale, so the window is as much smaller.)
    float down = 1;
    glfwGetMonitorContentScale(glfwGetPrimaryMonitor(), &scale, &down);
    if (scale < 1) scale = 1;
    if (mode & GLUT_ACCUM) { glfwWindowHint(GLFW_ACCUM_RED_BITS, 16); glfwWindowHint(GLFW_ACCUM_GREEN_BITS, 16); glfwWindowHint(GLFW_ACCUM_BLUE_BITS, 16); glfwWindowHint(GLFW_ACCUM_ALPHA_BITS, 16); }
    if (mode & GLUT_MULTISAMPLE) glfwWindowHint(GLFW_SAMPLES, 4);
    window = glfwCreateWindow((int)(wide / scale), (int)(high / scale), title, NULL, NULL);
    if (!window) { const char *why = NULL; glfwGetError(&why); fprintf(stderr, "no window: %s\n", why ? why : "?"); exit(5); }
    glfwMakeContextCurrent(window);
#ifdef TEZHIP_SAMPLES_GLAD
    tezhip_samples_load_gl();       // (reflect.c forgets to.)
#endif
    glfwSetKeyCallback(window, on_key);
    glfwSetCharCallback(window, on_char);
    glfwSetMouseButtonCallback(window, on_mouse);
    glfwSetCursorPosCallback(window, on_move);
    glfwSetWindowRefreshCallback(window, on_uncover);
    return 1;
}
void glutDestroyWindow(int w) {}
void glutDisplayFunc(void (*f)(void)) { display = f; }
void glutReshapeFunc(void (*f)(int, int)) { reshape = f; }
void glutKeyboardFunc(void (*f)(unsigned char, int, int)) { key = f; }
void glutSpecialFunc(void (*f)(int, int, int)) { special = f; }
void glutMouseFunc(void (*f)(int, int, int, int)) { mouse = f; }
void glutMotionFunc(void (*f)(int, int)) { motion = f; }
void glutPassiveMotionFunc(void (*f)(int, int)) { passive = f; }
void glutIdleFunc(void (*f)(void)) { idle = f; }
void glutVisibilityFunc(void (*f)(int)) { visibility = f; }
void glutTimerFunc(unsigned milliseconds, void (*f)(int), int value) {
    for (int k = 0; k < 16; k++) if (!timers[k].f) { timers[k].f = f; timers[k].value = value; timers[k].at = now() + milliseconds; return; }
}
int glutCreateMenu(void (*f)(int)) { return ++menu_count; }
void glutAddMenuEntry(const char *label, int value) {}
void glutAttachMenu(int button) {}
int glutGetModifiers(void) { return modifiers; }
int glutGet(int what) {
    int size[2];
    glfwGetFramebufferSize(window, size, size + 1);
    return what == GLUT_ELAPSED_TIME ? (int)now() : what == GLUT_WINDOW_WIDTH ? size[0] : what == GLUT_WINDOW_HEIGHT ? size[1] : what == GLUT_WINDOW_DEPTH_SIZE ? 24 : what == GLUT_WINDOW_STENCIL_SIZE ? 8 : 0;
}
int glutExtensionSupported(const char *name) { return glfwExtensionSupported(name); }
void glutPostRedisplay(void) { posted = 1; }
void glutSwapBuffers(void) { if (mode & GLUT_DOUBLE) glfwSwapBuffers(window); }

int glutGetWindow(void) { return 1; }
void glutSetWindow(int w) {}
void glutSetWindowTitle(const char *title) {}
void glutSetCursor(int cursor) {}
void glutFullScreen(void) {}
void glutReshapeWindow(int width, int height) { glfwSetWindowSize(window, (int)(width / scale), (int)(height / scale)); }
void glutInitDisplayString(const char *wanted) { mode = GLUT_DOUBLE | GLUT_DEPTH | GLUT_STENCIL; }

// Characters 5 by 7 in cells 8 by 13: each five columns, the lowest bit at the top.
static const char font[] =
    "\x00\x00\x00\x00\x00\x00\x00\x5F\x00\x00\x00\x07\x00\x07\x00\x14\x7F\x14\x7F\x14\x24\x2A\x7F\x2A\x12"
    "\x23\x13\x08\x64\x62\x36\x49\x55\x22\x50\x00\x05\x03\x00\x00\x00\x1C\x22\x41\x00\x00\x41\x22\x1C\x00"
    "\x08\x2A\x1C\x2A\x08\x08\x08\x3E\x08\x08\x00\x50\x30\x00\x00\x08\x08\x08\x08\x08\x00\x60\x60\x00\x00"
    "\x20\x10\x08\x04\x02\x3E\x51\x49\x45\x3E\x00\x42\x7F\x40\x00\x42\x61\x51\x49\x46\x21\x41\x45\x4B\x31"
    "\x18\x14\x12\x7F\x10\x27\x45\x45\x45\x39\x3C\x4A\x49\x49\x30\x01\x71\x09\x05\x03\x36\x49\x49\x49\x36"
    "\x06\x49\x49\x29\x1E\x00\x36\x36\x00\x00\x00\x56\x36\x00\x00\x00\x08\x14\x22\x41\x14\x14\x14\x14\x14"
    "\x41\x22\x14\x08\x00\x02\x01\x51\x09\x06\x32\x49\x79\x41\x3E\x7E\x11\x11\x11\x7E\x7F\x49\x49\x49\x36"
    "\x3E\x41\x41\x41\x22\x7F\x41\x41\x22\x1C\x7F\x49\x49\x49\x41\x7F\x09\x09\x09\x01\x3E\x41\x41\x51\x32"
    "\x7F\x08\x08\x08\x7F\x00\x41\x7F\x41\x00\x20\x40\x41\x3F\x01\x7F\x08\x14\x22\x41\x7F\x40\x40\x40\x40"
    "\x7F\x02\x04\x02\x7F\x7F\x04\x08\x10\x7F\x3E\x41\x41\x41\x3E\x7F\x09\x09\x09\x06\x3E\x41\x51\x21\x5E"
    "\x7F\x09\x19\x29\x46\x46\x49\x49\x49\x31\x01\x01\x7F\x01\x01\x3F\x40\x40\x40\x3F\x1F\x20\x40\x20\x1F"
    "\x7F\x20\x18\x20\x7F\x63\x14\x08\x14\x63\x03\x04\x78\x04\x03\x61\x51\x49\x45\x43\x00\x00\x7F\x41\x41"
    "\x02\x04\x08\x10\x20\x41\x41\x7F\x00\x00\x04\x02\x01\x02\x04\x40\x40\x40\x40\x40\x00\x01\x02\x04\x00"
    "\x20\x54\x54\x54\x78\x7F\x48\x44\x44\x38\x38\x44\x44\x44\x20\x38\x44\x44\x48\x7F\x38\x54\x54\x54\x18"
    "\x08\x7E\x09\x01\x02\x08\x14\x54\x54\x3C\x7F\x08\x04\x04\x78\x00\x44\x7D\x40\x00\x20\x40\x44\x3D\x00"
    "\x00\x7F\x10\x28\x44\x00\x41\x7F\x40\x00\x7C\x04\x18\x04\x78\x7C\x08\x04\x04\x78\x38\x44\x44\x44\x38"
    "\x7C\x14\x14\x14\x08\x08\x14\x14\x18\x7C\x7C\x08\x04\x04\x08\x48\x54\x54\x54\x20\x04\x3F\x44\x40\x20"
    "\x3C\x40\x40\x20\x7C\x1C\x20\x40\x20\x1C\x3C\x40\x30\x40\x3C\x44\x28\x10\x28\x44\x0C\x50\x50\x50\x3C"
    "\x44\x64\x54\x4C\x44\x00\x08\x36\x41\x00\x00\x00\x7F\x00\x00\x00\x41\x36\x08\x00\x02\x01\x02\x04\x02";
void glutBitmapCharacter(void *which, int c) {
    GLubyte rows[13] = {0};
    if (c < 32 || c > 126) c = 32;
    for (int x = 0; x < 5; x++) for (int y = 0; y < 7; y++) if ((unsigned char)font[(c - 32) * 5 + x] >> y & 1) rows[9 - y] |= 0x40 >> x;
    glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
    glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_FALSE); glPixelStorei(GL_UNPACK_LSB_FIRST, GL_FALSE); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBitmap(8, 13, 0, 3, 8, 0, rows);
    glPopClientAttrib();
}
int glutBitmapWidth(void *which, int c) { return 8; }

static void give_input(void) {
    static const char *at;
    static int started;
    if (!started) { started = 1; at = getenv("TEZHIP_SAMPLES_INPUT"); }
    while (at && *at) {
        while (*at == ' ') at++;
        const char kind = *at ? *at++ : 0;
        if (kind == 'n') return;
        if (kind == 'k' && *at) { const unsigned char c = (unsigned char)*at++; if (key) key(c, 0, 0); }
        else if (kind == 's') { char *end; const int k = (int)strtol(at, &end, 10); at = end; if (special) special(k, 0, 0); }
        else if (kind == 'm') {
            int button = 0, x = 0, y = 0, n = 0;
            if (sscanf(at, "%d,%d,%d%n", &button, &x, &y, &n) != 3) exit(6);
            at += n;
            if (mouse) { mouse(button, GLUT_DOWN, x, y); mouse(button, GLUT_UP, x, y); }
        } else if (kind) exit(6);
    }
}

void glutMainLoop(void) {
    const int capturing = getenv("TEZHIP_SAMPLES_CAPTURE") != NULL;
    while (!glfwWindowShouldClose(window)) {
        int size[2];
        glfwGetFramebufferSize(window, size, size + 1);
        if (size[0] != seen_width || size[1] != seen_height) {
            seen_width = size[0]; seen_height = size[1];
            if (reshape) reshape(size[0], size[1]); else glViewport(0, 0, size[0], size[1]);
            posted = 1;
        }
        if (!visible_told) { visible_told = 1; if (visibility) visibility(GLUT_VISIBLE); }
        if (posted || capturing) {
            posted = 0;
            displayed++;
            if (display) display();
            fflush(stdout);
            if (!(mode & GLUT_DOUBLE)) glfwSwapBuffers(window);
            if (capturing) give_input();
        }
        for (int k = 0; k < 16; k++) if (timers[k].f && now() >= timers[k].at) { void (*f)(int) = timers[k].f; timers[k].f = NULL; f(timers[k].value); }
        if (idle) idle();
        if (capturing || idle || posted) glfwPollEvents(); else glfwWaitEventsTimeout(0.016);
    }
    exit(0);
}

// Shapes

static GLUquadric *quadric(int wire) {
    static GLUquadric *q;
    if (!q) q = gluNewQuadric();
    gluQuadricDrawStyle(q, wire ? GLU_LINE : GLU_FILL);
    gluQuadricNormals(q, GLU_SMOOTH);
    return q;
}
void glutSolidSphere(double radius, int slices, int stacks) { gluSphere(quadric(0), radius, slices, stacks); }
void glutWireSphere(double radius, int slices, int stacks) { gluSphere(quadric(1), radius, slices, stacks); }
void glutSolidCone(double base, double height, int slices, int stacks) { gluCylinder(quadric(0), base, 0, height, slices, stacks); }
void glutWireCone(double base, double height, int slices, int stacks) { gluCylinder(quadric(1), base, 0, height, slices, stacks); }

static void torus(double inner, double outer, int sides, int rings) {
    for (int i = 0; i < rings; i++) {
        glBegin(GL_QUAD_STRIP);
        for (int j = 0; j <= sides; j++) for (int s = 1; s >= 0; s--) {
            const double a = 2 * M_PI * (i + s) / rings, b = 2 * M_PI * j / sides, r = outer + inner * cos(b);
            glNormal3d(cos(a) * cos(b), -sin(a) * cos(b), sin(b));
            glVertex3d(cos(a) * r, -sin(a) * r, inner * sin(b));
        }
        glEnd();
    }
}
static void outlined(int wire, void (*f)(double, double, int, int), double a, double b, int c, int d) {
    glPushAttrib(GL_POLYGON_BIT);
    glPolygonMode(GL_FRONT_AND_BACK, wire ? GL_LINE : GL_FILL);
    f(a, b, c, d);
    glPopAttrib();
}
void glutSolidTorus(double inner, double outer, int sides, int rings) { torus(inner, outer, sides, rings); }
void glutWireTorus(double inner, double outer, int sides, int rings) { outlined(1, torus, inner, outer, sides, rings); }

static void box(double size, GLenum primitive) {
    static const float n[6][3] = {{-1, 0, 0}, {0, 1, 0}, {1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const int faces[6][4] = {{0, 1, 2, 3}, {3, 2, 6, 7}, {7, 6, 5, 4}, {4, 5, 1, 0}, {5, 6, 2, 1}, {7, 4, 0, 3}};
    const double h = size / 2;
    for (int f = 5; f >= 0; f--) {
        glBegin(primitive);
        glNormal3fv(n[f]);
        for (int k = 0; k < 4; k++) { const int v = faces[f][k]; glVertex3d(v & 4 ? h : -h, (v & 3) == 2 || (v & 3) == 3 ? h : -h, (v & 3) == 1 || (v & 3) == 2 ? h : -h); }
        glEnd();
    }
}
void glutSolidCube(double size) { box(size, GL_QUADS); }
void glutWireCube(double size) { box(size, GL_LINE_LOOP); }

static void solid(const float (*v)[3], const unsigned char (*faces)[3], int count, int wire) {
    for (int f = 0; f < count; f++) {
        const float *a = v[faces[f][0]], *b = v[faces[f][1]], *c = v[faces[f][2]];
        const float n[3] = {a[0] + b[0] + c[0], a[1] + b[1] + c[1], a[2] + b[2] + c[2]}, l = 1 / sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        glBegin(wire ? GL_LINE_LOOP : GL_TRIANGLES);
        glNormal3f(n[0] * l, n[1] * l, n[2] * l);
        glVertex3fv(a); glVertex3fv(b); glVertex3fv(c);
        glEnd();
    }
}
static const float eight[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
static const unsigned char eight_faces[8][3] = {{0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}};
#define X 0.525731112f
#define Z 0.850650808f
static const float twenty[12][3] = {{-X, 0, Z}, {X, 0, Z}, {-X, 0, -Z}, {X, 0, -Z}, {0, Z, X}, {0, Z, -X}, {0, -Z, X}, {0, -Z, -X}, {Z, X, 0}, {-Z, X, 0}, {Z, -X, 0}, {-Z, -X, 0}};
static const unsigned char twenty_faces[20][3] = {{1, 4, 0}, {4, 9, 0}, {4, 5, 9}, {8, 5, 4}, {1, 8, 4}, {1, 10, 8}, {10, 3, 8}, {8, 3, 5}, {3, 2, 5}, {3, 7, 2}, {3, 10, 7}, {10, 6, 7}, {6, 11, 7},
    {6, 0, 11}, {6, 1, 0}, {10, 1, 6}, {11, 0, 9}, {2, 11, 9}, {5, 2, 9}, {11, 2, 7}};
void glutSolidOctahedron(void) { solid(eight, eight_faces, 8, 0); }
void glutWireOctahedron(void) { solid(eight, eight_faces, 8, 1); }
void glutSolidIcosahedron(void) { solid(twenty, twenty_faces, 20, 0); }
void glutWireIcosahedron(void) { solid(twenty, twenty_faces, 20, 1); }

// The twelve pentagons about an icosahedron's vertices, their corners the middles of the triangles there.
static void twelve(int wire) {
    for (int v = 0; v < 12; v++) {
        float corner[5][3], angle[5];
        const float *n = twenty[v];
        const float side[3] = {n[1] * 0.3f - n[2] * 0.9f, n[2] * 0.2f - n[0] * 0.3f, n[0] * 0.9f - n[1] * 0.2f};      // across n
        const float up[3] = {n[1] * side[2] - n[2] * side[1], n[2] * side[0] - n[0] * side[2], n[0] * side[1] - n[1] * side[0]};
        int count = 0;
        for (int f = 0; f < 20; f++) {
            if (twenty_faces[f][0] != v && twenty_faces[f][1] != v && twenty_faces[f][2] != v) continue;
            float c[3] = {0, 0, 0};
            for (int k = 0; k < 3; k++) for (int j = 0; j < 3; j++) c[j] += twenty[twenty_faces[f][k]][j] * 0.7265f;
            const float a = atan2f(c[0] * up[0] + c[1] * up[1] + c[2] * up[2], c[0] * side[0] + c[1] * side[1] + c[2] * side[2]);
            int at = count++;
            for (; at > 0 && angle[at - 1] > a; at--) { angle[at] = angle[at - 1]; memcpy(corner[at], corner[at - 1], sizeof c); }
            angle[at] = a;
            memcpy(corner[at], c, sizeof c);
        }
        glBegin(wire ? GL_LINE_LOOP : GL_TRIANGLE_FAN);
        glNormal3fv(n);
        for (int k = 0; k < 5; k++) glVertex3fv(corner[k]);
        glEnd();
    }
}
void glutSolidDodecahedron(void) { twelve(0); }
void glutWireDodecahedron(void) { twelve(1); }

// A pot: its body and lid turned from two cubic profiles in four quarters, its spout and handle bent tubes of two halves.
static void patch(float p[4][4][3], double size, GLenum style) {
    static const float t[2][2][2] = {{{0, 0}, {1, 0}}, {{0, 1}, {1, 1}}};
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) for (int k = 0; k < 3; k++) p[i][j][k] *= (float)size;
    glMap2f(GL_MAP2_TEXTURE_COORD_2, 0, 1, 2, 2, 0, 1, 4, 2, &t[0][0][0]);
    glMap2f(GL_MAP2_VERTEX_3, 0, 1, 3, 4, 0, 1, 12, 4, &p[0][0][0]);
    glEnable(GL_MAP2_VERTEX_3);
    glEnable(GL_MAP2_TEXTURE_COORD_2);
    glMapGrid2f(10, 0, 1, 10, 0, 1);
    glEvalMesh2(style, 0, 10, 0, 10);
}
static void pot(double size, GLenum style) {
    // (radius, height), each profile from below, and the bends' middles with their radii.
    static const float profiles[3][4][2] = {{{0.55f, -0.75f}, {1.15f, -0.55f}, {1.1f, 0.1f}, {0.7f, 0.5f}}, {{0.7f, 0.5f}, {0.6f, 0.6f}, {0.1f, 0.6f}, {0.1f, 0.72f}}, {{0.1f, 0.72f}, {0.25f, 0.8f}, {0.15f, 0.92f}, {0.001f, 0.92f}}};
    static const float bends[2][4][3] = {{{0.8f, -0.3f, 0.2f}, {1.35f, -0.25f, 0.14f}, {1.15f, 0.35f, 0.1f}, {1.6f, 0.5f, 0.07f}}, {{-0.75f, 0.4f, 0.07f}, {-1.7f, 0.6f, 0.07f}, {-1.5f, -0.4f, 0.07f}, {-0.85f, -0.4f, 0.07f}}};
    static const float arc = 0.5522847f;    // a quarter circle's control points
    glPushAttrib(GL_ENABLE_BIT | GL_EVAL_BIT | GL_POLYGON_BIT);
    glEnable(GL_AUTO_NORMAL);
    glEnable(GL_NORMALIZE);
    for (int n = 0; n < 3; n++) for (int q = 0; q < 4; q++) {
        static const float turn[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        const float *a = turn[q], *b = turn[(q + 1) & 3];
        float p[4][4][3];
        for (int i = 0; i < 4; i++) {
            const float r = profiles[n][i][0], y = profiles[n][i][1];
            for (int j = 0; j < 4; j++) {
                const float u = j == 0 ? 1 : j == 1 ? 1 : j == 2 ? arc : 0, v = j == 0 ? 0 : j == 1 ? arc : 1;
                p[i][j][0] = r * (a[0] * u + b[0] * v); p[i][j][1] = y; p[i][j][2] = -r * (a[1] * u + b[1] * v);
            }
        }
        patch(p, size, style);
    }
    for (int n = 0; n < 2; n++) for (int half = 0; half < 2; half++) {
        float p[4][4][3];
        for (int i = 0; i < 4; i++) {
            const int from = i ? i - 1 : 0, to = i < 3 ? i + 1 : 3;
            float dx = bends[n][to][0] - bends[n][from][0], dy = bends[n][to][1] - bends[n][from][1];
            const float l = 1 / sqrtf(dx * dx + dy * dy), r = bends[n][i][2], side = half ? -1 : 1;
            dx *= l; dy *= l;
            static const float across[4] = {1, 1, -1, -1}, out[4] = {0, 4.0f / 3, 4.0f / 3, 0};
            for (int j = 0; j < 4; j++) {
                p[i][j][0] = bends[n][i][0] - side * dy * across[j] * r; p[i][j][1] = bends[n][i][1] + side * dx * across[j] * r; p[i][j][2] = side * out[j] * r;
            }
        }
        patch(p, size, style);
    }
    glPopAttrib();
}
void glutSolidTeapot(double size) { pot(size, GL_FILL); }
void glutWireTeapot(double size) { pot(size, GL_LINE); }
