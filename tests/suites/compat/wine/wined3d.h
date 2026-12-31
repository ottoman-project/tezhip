/* Tezhip's external test suites: <wine/wined3d.h>, the one name Wine's d3d11 tests use (their
 * START_TEST asks wined3d.dll, which is not loaded here, for its renderer). Wine's values. */
#ifndef TEZHIP_SUITES_WINED3D_H
#define TEZHIP_SUITES_WINED3D_H
enum wined3d_renderer { WINED3D_RENDERER_AUTO, WINED3D_RENDERER_VULKAN, WINED3D_RENDERER_OPENGL, WINED3D_RENDERER_GDI,
    WINED3D_RENDERER_NO3D };
#endif
