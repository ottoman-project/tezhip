// Tezhip's dEQP platform (suite X10, tests/suites/README.md): dEQP's EGL and GL ES modules over Tezhip's libEGL
// on macOS, where VK-GL-CTS has no EGL platform. tests/suites/deqp/tezhip.cmake builds it in place of
// framework/platform's choice.
//
// The library is the one TEZHIP_SUITES_EGL names (else "libEGL.dylib", found as dyld finds it); GL ES entry
// points come through its eglGetProcAddress (EGL_KHR_get_all_proc_addresses). Two displays, chosen with
// --deqp-egl-display-type:
//
//   tezhip       (the default) eglGetDisplay(EGL_DEFAULT_DISPLAY). Native windows are CALayers that no screen
//                shows, which Tezhip's window surfaces draw and present into (a CAMetalLayer sublayer). Their
//                size can be read and set; resizing takes effect at the next eglSwapBuffers, as for a view.
//   surfaceless  eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY): pbuffers and
//                surfaceless contexts only.
//
// No pixmaps: no Tezhip config offers EGL_PIXMAP_BIT. Nothing here reads the screen; dEQP reads surfaces
// through glReadPixels.
#include "egluGLContextFactory.hpp"
#include "egluNativeDisplay.hpp"
#include "egluNativeWindow.hpp"
#include "egluPlatform.hpp"
#include "eglwEnums.hpp"
#include "eglwLibrary.hpp"
#include "gluPlatform.hpp"
#include "tcuPlatform.hpp"

#include <CoreGraphics/CGGeometry.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <cstdlib>

// EGL_MESA_platform_surfaceless, which dEQP's enumerations lack.
#define TEZHIP_EGL_PLATFORM_SURFACELESS_MESA 0x31DD

namespace tcu
{
namespace tezhip
{

static const char *library_path(void)
{
    const char *path = std::getenv("TEZHIP_SUITES_EGL");
    return path != nullptr && path[0] != '\0' ? path : "libEGL.dylib";
}

// CALayer through the Objective-C runtime: this file is C++, as dEQP's build compiles it.
static id send(id object, const char *selector)
{
    return ((id(*)(id, SEL))objc_msgSend)(object, sel_registerName(selector));
}

static id layer_create(int width, int height)
{
    id layer = send(send((id)objc_getClass("CALayer"), "alloc"), "init");
    if (layer == nil)
        throw tcu::ResourceError("CALayer is unavailable (QuartzCore not loaded)");
    ((void (*)(id, SEL, CGRect))objc_msgSend)(layer, sel_registerName("setBounds:"), CGRectMake(0, 0, width, height));
    return layer;
}

static void layer_resize(id layer, int width, int height)
{
    ((void (*)(id, SEL, CGRect))objc_msgSend)(layer, sel_registerName("setBounds:"), CGRectMake(0, 0, width, height));
}

class Window : public eglu::NativeWindow
{
public:
    static const Capability CAPABILITIES =
        Capability(CAPABILITY_CREATE_SURFACE_LEGACY | CAPABILITY_GET_SURFACE_SIZE | CAPABILITY_SET_SURFACE_SIZE);
    // The size of a window whose size dEQP leaves open, as dEQP's X11 windows.
    static const int DEFAULT_WIDTH  = 400;
    static const int DEFAULT_HEIGHT = 300;

    Window(const eglu::WindowParams &params)
        : NativeWindow(CAPABILITIES)
        , m_size(params.width != eglu::WindowParams::SIZE_DONT_CARE ? params.width : DEFAULT_WIDTH,
                 params.height != eglu::WindowParams::SIZE_DONT_CARE ? params.height : DEFAULT_HEIGHT)
        , m_layer(layer_create(m_size.x(), m_size.y()))
    {
    }

    ~Window(void)
    {
        send(m_layer, "release");
    }

    eglw::EGLNativeWindowType getLegacyNative(void)
    {
        return (eglw::EGLNativeWindowType)m_layer;
    }

    tcu::IVec2 getSurfaceSize(void) const
    {
        return m_size;
    }

    void setSurfaceSize(tcu::IVec2 size)
    {
        m_size = size;
        layer_resize(m_layer, size.x(), size.y());
    }

private:
    tcu::IVec2 m_size;
    id m_layer;
};

class WindowFactory : public eglu::NativeWindowFactory
{
public:
    WindowFactory(void) : NativeWindowFactory("calayer", "A CALayer no screen shows", Window::CAPABILITIES)
    {
    }

    eglu::NativeWindow *createWindow(eglu::NativeDisplay *, const eglu::WindowParams &params) const
    {
        return new Window(params);
    }
};

class Display : public eglu::NativeDisplay
{
public:
    static const Capability CAPABILITIES = CAPABILITY_GET_DISPLAY_LEGACY;

    Display(void) : NativeDisplay(CAPABILITIES), m_library(library_path())
    {
    }

    eglw::EGLNativeDisplayType getLegacyNative(void)
    {
        return EGL_DEFAULT_DISPLAY;
    }

    const eglw::Library &getLibrary(void) const
    {
        return m_library;
    }

private:
    eglw::DefaultLibrary m_library;
};

class DisplayFactory : public eglu::NativeDisplayFactory
{
public:
    DisplayFactory(void)
        : NativeDisplayFactory("tezhip", "Tezhip's default display, windows on CALayers", Display::CAPABILITIES)
    {
        m_nativeWindowRegistry.registerFactory(new WindowFactory());
    }

    eglu::NativeDisplay *createDisplay(const eglw::EGLAttrib *) const
    {
        return new Display();
    }
};

// dEQP requires a display it can also open with eglGetDisplay; that is the fallback when the client
// extensions lack EGL_MESA_platform_surfaceless, and opens the default display.
class SurfacelessDisplay : public eglu::NativeDisplay
{
public:
    static const Capability CAPABILITIES =
        Capability(CAPABILITY_GET_DISPLAY_LEGACY | CAPABILITY_GET_DISPLAY_PLATFORM_EXT);

    SurfacelessDisplay(void)
        : NativeDisplay(CAPABILITIES, TEZHIP_EGL_PLATFORM_SURFACELESS_MESA, "EGL_MESA_platform_surfaceless")
        , m_library(library_path())
    {
    }

    eglw::EGLNativeDisplayType getLegacyNative(void)
    {
        return EGL_DEFAULT_DISPLAY;
    }

    void *getPlatformNative(void)
    {
        return nullptr; // EGL_DEFAULT_DISPLAY, the platform's only native display
    }

    const eglw::Library &getLibrary(void) const
    {
        return m_library;
    }

private:
    eglw::DefaultLibrary m_library;
};

class SurfacelessDisplayFactory : public eglu::NativeDisplayFactory
{
public:
    SurfacelessDisplayFactory(void)
        : NativeDisplayFactory("surfaceless", "Mesa's surfaceless platform (pbuffers only)",
                               SurfacelessDisplay::CAPABILITIES, TEZHIP_EGL_PLATFORM_SURFACELESS_MESA,
                               "EGL_MESA_platform_surfaceless")
    {
    }

    eglu::NativeDisplay *createDisplay(const eglw::EGLAttrib *) const
    {
        return new SurfacelessDisplay();
    }
};

class Platform : public tcu::Platform, private glu::Platform, private eglu::Platform
{
public:
    Platform(void)
    {
        m_nativeDisplayFactoryRegistry.registerFactory(new DisplayFactory());
        m_nativeDisplayFactoryRegistry.registerFactory(new SurfacelessDisplayFactory());
        m_contextFactoryRegistry.registerFactory(new eglu::GLContextFactory(m_nativeDisplayFactoryRegistry));
    }

    const glu::Platform &getGLPlatform(void) const
    {
        return static_cast<const glu::Platform &>(*this);
    }

    const eglu::Platform &getEGLPlatform(void) const
    {
        return static_cast<const eglu::Platform &>(*this);
    }
};

} // namespace tezhip
} // namespace tcu

tcu::Platform *createPlatform(void)
{
    return new tcu::tezhip::Platform();
}
