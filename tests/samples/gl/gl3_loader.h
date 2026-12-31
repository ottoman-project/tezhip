// Tezhip's GL sample gate: the OpenGL 3 samples' GL declarations (Dear ImGui's IMGUI_IMPL_OPENGL_LOADER_CUSTOM), included
// before each source (-include). Khronos's glcorearb.h with its prototypes, so the samples call Tezhip's libGLESv2
// (which re-exports libtezhip_gl's desktop core entry points) directly; ImGui's own loader would open Apple's
// OpenGL.framework on macOS instead. GLFW_INCLUDE_NONE keeps GLFW from including Apple's gl.h beside it.
#ifndef TEZHIP_SAMPLES_GL3_LOADER_H
#define TEZHIP_SAMPLES_GL3_LOADER_H
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>
#endif
