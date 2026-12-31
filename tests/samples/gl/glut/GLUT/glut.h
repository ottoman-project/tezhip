// The GLUT the OpenGL Programming Guide's and Mesa's small programs are built with here (tests/samples/gl.py, mesa-demos), over GLFW:
// macOS's own opens Apple's OpenGL alone. Declares what those programs use (gl/glut.c), and, as GLUT's header does, GL and GLU.
#ifndef TEZHIP_SAMPLES_GLUT_H
#define TEZHIP_SAMPLES_GLUT_H
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef near
#undef far
#ifndef GLAD_GL_H_
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <GL/glu.h>
#else
#ifndef GLAD_GL_H_
#include <OpenGL/gl.h>
#endif
#include <OpenGL/glu.h>
#endif

enum { GLUT_RGB = 0, GLUT_RGBA = 0, GLUT_INDEX = 1, GLUT_SINGLE = 0, GLUT_DOUBLE = 2, GLUT_ACCUM = 4, GLUT_ALPHA = 8, GLUT_DEPTH = 16, GLUT_STENCIL = 32,
       GLUT_MULTISAMPLE = 128 };
enum { GLUT_LEFT_BUTTON, GLUT_MIDDLE_BUTTON, GLUT_RIGHT_BUTTON };
enum { GLUT_DOWN, GLUT_UP };
enum { GLUT_NOT_VISIBLE, GLUT_VISIBLE };
enum { GLUT_KEY_F1 = 1, GLUT_KEY_LEFT = 100, GLUT_KEY_UP, GLUT_KEY_RIGHT, GLUT_KEY_DOWN, GLUT_KEY_PAGE_UP, GLUT_KEY_PAGE_DOWN, GLUT_KEY_HOME, GLUT_KEY_END };
enum { GLUT_WINDOW_WIDTH = 102, GLUT_WINDOW_HEIGHT = 103, GLUT_WINDOW_STENCIL_SIZE = 105, GLUT_WINDOW_DEPTH_SIZE = 106, GLUT_ELAPSED_TIME = 700 };
// (One font stands for all.)
#define GLUT_BITMAP_9_BY_15 ((void *)2)
#define GLUT_BITMAP_8_BY_13 ((void *)3)
#define GLUT_BITMAP_TIMES_ROMAN_10 ((void *)4)
#define GLUT_BITMAP_TIMES_ROMAN_24 ((void *)5)
#define GLUT_BITMAP_HELVETICA_10 ((void *)6)
#define GLUT_BITMAP_HELVETICA_12 ((void *)7)
#define GLUT_BITMAP_HELVETICA_18 ((void *)8)
enum { GLUT_CURSOR_CROSSHAIR = 9 };
enum { GLUT_ACTIVE_SHIFT = 1, GLUT_ACTIVE_CTRL = 2, GLUT_ACTIVE_ALT = 4 };

void glutInit(int *argc, char **argv);
void glutInitDisplayMode(unsigned mode);
void glutInitWindowSize(int width, int height);
void glutInitWindowPosition(int x, int y);
int glutCreateWindow(const char *title);
void glutDestroyWindow(int window);
void glutDisplayFunc(void (*f)(void));
void glutReshapeFunc(void (*f)(int, int));
void glutKeyboardFunc(void (*f)(unsigned char, int, int));
void glutSpecialFunc(void (*f)(int, int, int));
void glutMouseFunc(void (*f)(int, int, int, int));
void glutMotionFunc(void (*f)(int, int));
void glutPassiveMotionFunc(void (*f)(int, int));
void glutIdleFunc(void (*f)(void));
void glutVisibilityFunc(void (*f)(int));
void glutTimerFunc(unsigned milliseconds, void (*f)(int), int value);
int glutCreateMenu(void (*f)(int));
void glutAddMenuEntry(const char *label, int value);
void glutAttachMenu(int button);
int glutGet(int what);
int glutGetModifiers(void);
int glutExtensionSupported(const char *name);
void glutPostRedisplay(void);
void glutSwapBuffers(void);
void glutMainLoop(void);
int glutGetWindow(void);
void glutSetWindow(int window);
void glutSetWindowTitle(const char *title);
void glutSetCursor(int cursor);
void glutFullScreen(void);
void glutReshapeWindow(int width, int height);
void glutInitDisplayString(const char *wanted);
void glutBitmapCharacter(void *font, int c);
int glutBitmapWidth(void *font, int c);
void glutSolidSphere(double radius, int slices, int stacks);
void glutWireSphere(double radius, int slices, int stacks);
void glutSolidCone(double base, double height, int slices, int stacks);
void glutWireCone(double base, double height, int slices, int stacks);
void glutSolidTorus(double inner, double outer, int sides, int rings);
void glutWireTorus(double inner, double outer, int sides, int rings);
void glutSolidCube(double size);
void glutWireCube(double size);
void glutSolidOctahedron(void);
void glutWireOctahedron(void);
void glutSolidIcosahedron(void);
void glutWireIcosahedron(void);
void glutSolidDodecahedron(void);
void glutWireDodecahedron(void);
void glutSolidTeapot(double size);
void glutWireTeapot(double size);
#endif
