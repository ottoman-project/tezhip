/* libEGL.dylib and libGLESv2.dylib: the names applications load EGL and OpenGL ES by (as they do
 * ANGLE's), each only re-exporting libtezhip_gl (LC_REEXPORT_DYLIB, build.yugo), so a process that
 * loads both has one copy of Tezhip's GL state. This translation unit holds nothing of its own. */
typedef int tezhip_gl_reexport_unit;
