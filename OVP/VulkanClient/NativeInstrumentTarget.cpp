// Licensed under the MIT License
#include "NativeInstrumentTarget.h"

#include <EGL/egl.h>
#include <GL/gl.h>
#include <dlfcn.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif
#ifndef EGL_CONTEXT_MAJOR_VERSION
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#endif
#ifndef EGL_CONTEXT_MINOR_VERSION
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#endif
#ifndef EGL_CONTEXT_OPENGL_PROFILE_MASK
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD
#endif
#ifndef EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT
#define EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT 0x00000002
#endif

#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_ACTIVE_TEXTURE
#define GL_ACTIVE_TEXTURE 0x84E0
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER 0x88EB
#endif
#ifndef GL_PIXEL_PACK_BUFFER_BINDING
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#endif
#ifndef GL_PACK_IMAGE_HEIGHT
#define GL_PACK_IMAGE_HEIGHT 0x806C
#endif
#ifndef GL_PACK_SKIP_IMAGES
#define GL_PACK_SKIP_IMAGES 0x806B
#endif

namespace orbiter::vulkan {
namespace {

using orbiter::production::NativeGraphicsContext;
using orbiter::production::NativeInstrumentTarget;

void RequireTarget(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

struct GlApi {
    void* libEgl = nullptr;
    void* libGl = nullptr;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    bool initialized = false;
    bool failed = false;
    std::string initError;

    // EGL
    decltype(&eglGetDisplay) getDisplay = nullptr;
    EGLDisplay (*getPlatformDisplay)(EGLenum, void*, const EGLint*) = nullptr;
    decltype(&eglInitialize) initialize = nullptr;
    decltype(&eglBindAPI) bindApi = nullptr;
    decltype(&eglChooseConfig) chooseConfig = nullptr;
    decltype(&eglCreatePbufferSurface) createPbufferSurface = nullptr;
    decltype(&eglDestroySurface) destroySurface = nullptr;
    decltype(&eglCreateContext) createContext = nullptr;
    decltype(&eglDestroyContext) destroyContext = nullptr;
    decltype(&eglMakeCurrent) makeCurrent = nullptr;
    decltype(&eglGetCurrentDisplay) getCurrentDisplay = nullptr;
    decltype(&eglGetCurrentSurface) getCurrentSurface = nullptr;
    decltype(&eglGetCurrentContext) getCurrentContext = nullptr;
    decltype(&eglGetProcAddress) getProcAddress = nullptr;

    // Core GL 1.x
    decltype(&glGetError) getError = nullptr;
    decltype(&glGetIntegerv) getIntegerv = nullptr;
    decltype(&glPixelStorei) pixelStorei = nullptr;
    decltype(&glBindTexture) bindTexture = nullptr;
    decltype(&glDrawBuffer) drawBuffer = nullptr;
    decltype(&glReadBuffer) readBuffer = nullptr;
    decltype(&glReadPixels) readPixels = nullptr;

    // Extension / GL 3.0+
    void (*activeTexture)(GLenum) = nullptr;
    void (*bindBuffer)(GLenum, GLuint) = nullptr;
    void (*genFramebuffers)(GLsizei, GLuint*) = nullptr;
    void (*deleteFramebuffers)(GLsizei, const GLuint*) = nullptr;
    void (*bindFramebuffer)(GLenum, GLuint) = nullptr;
    GLenum (*checkFramebufferStatus)(GLenum) = nullptr;
    void (*genRenderbuffers)(GLsizei, GLuint*) = nullptr;
    void (*deleteRenderbuffers)(GLsizei, const GLuint*) = nullptr;
    void (*bindRenderbuffer)(GLenum, GLuint) = nullptr;
    void (*renderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei) = nullptr;
    void (*framebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint) = nullptr;

    template<class Fn>
    bool LoadEgl(Fn& out, const char* name)
    {
        out = reinterpret_cast<Fn>(dlsym(libEgl, name));
        return out != nullptr;
    }

    template<class Fn>
    bool LoadGl(Fn& out, const char* name)
    {
        void* sym = dlsym(libGl, name);
        if (!sym && getProcAddress) sym = reinterpret_cast<void*>(getProcAddress(name));
        out = reinterpret_cast<Fn>(sym);
        return out != nullptr;
    }

    bool EnsureInitialized()
    {
        static std::mutex mutex;
        std::lock_guard lock(mutex);
        if (initialized) return true;
        if (failed) return false;
        auto fail = [&](const char* reason) {
            failed = true;
            initError = reason;
            return false;
        };

        libEgl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!libEgl) return fail("Cannot load libEGL.so.1 for native instrument target");
        libGl = dlopen("libGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!libGl) return fail("Cannot load libGL.so.1 for native instrument target");

        LoadEgl(getPlatformDisplay, "eglGetPlatformDisplay");
        if (!LoadEgl(getDisplay, "eglGetDisplay") ||
            !LoadEgl(initialize, "eglInitialize") ||
            !LoadEgl(bindApi, "eglBindAPI") ||
            !LoadEgl(chooseConfig, "eglChooseConfig") ||
            !LoadEgl(createPbufferSurface, "eglCreatePbufferSurface") ||
            !LoadEgl(destroySurface, "eglDestroySurface") ||
            !LoadEgl(createContext, "eglCreateContext") ||
            !LoadEgl(destroyContext, "eglDestroyContext") ||
            !LoadEgl(makeCurrent, "eglMakeCurrent") ||
            !LoadEgl(getCurrentDisplay, "eglGetCurrentDisplay") ||
            !LoadEgl(getCurrentSurface, "eglGetCurrentSurface") ||
            !LoadEgl(getCurrentContext, "eglGetCurrentContext") ||
            !LoadEgl(getProcAddress, "eglGetProcAddress"))
            return fail("Missing required EGL symbols for native instrument target");

        if (!LoadGl(getError, "glGetError") ||
            !LoadGl(getIntegerv, "glGetIntegerv") ||
            !LoadGl(pixelStorei, "glPixelStorei") ||
            !LoadGl(bindTexture, "glBindTexture") ||
            !LoadGl(drawBuffer, "glDrawBuffer") ||
            !LoadGl(readBuffer, "glReadBuffer") ||
            !LoadGl(readPixels, "glReadPixels") ||
            !LoadGl(activeTexture, "glActiveTexture") ||
            !LoadGl(bindBuffer, "glBindBuffer") ||
            !LoadGl(genFramebuffers, "glGenFramebuffers") ||
            !LoadGl(deleteFramebuffers, "glDeleteFramebuffers") ||
            !LoadGl(bindFramebuffer, "glBindFramebuffer") ||
            !LoadGl(checkFramebufferStatus, "glCheckFramebufferStatus") ||
            !LoadGl(genRenderbuffers, "glGenRenderbuffers") ||
            !LoadGl(deleteRenderbuffers, "glDeleteRenderbuffers") ||
            !LoadGl(bindRenderbuffer, "glBindRenderbuffer") ||
            !LoadGl(renderbufferStorage, "glRenderbufferStorage") ||
            !LoadGl(framebufferRenderbuffer, "glFramebufferRenderbuffer"))
            return fail("Missing required OpenGL symbols for native instrument target");

        if (getPlatformDisplay) {
            display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
            if (display != EGL_NO_DISPLAY && !initialize(display, nullptr, nullptr))
                display = EGL_NO_DISPLAY;
        }
        if (display == EGL_NO_DISPLAY) {
            display = getDisplay(EGL_DEFAULT_DISPLAY);
            if (display == EGL_NO_DISPLAY || !initialize(display, nullptr, nullptr))
                return fail("Cannot initialize EGL display for native instrument target");
        }
        if (!bindApi(EGL_OPENGL_API))
            return fail("EGL does not support full OpenGL API for native instrument target");

        const EGLint configAttrs[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
            EGL_RED_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8,
            EGL_DEPTH_SIZE, 0,
            EGL_STENCIL_SIZE, 0,
            EGL_NONE
        };
        EGLint numConfigs = 0;
        if (!chooseConfig(display, configAttrs, &config, 1, &numConfigs) || numConfigs < 1)
            return fail("No matching EGL pbuffer OpenGL config for native instrument target");

        initialized = true;
        return true;
    }
};

GlApi& Api()
{
    static GlApi api;
    return api;
}

class EglContextRestore final : public NativeGraphicsContext {
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLSurface draw_ = EGL_NO_SURFACE;
    EGLSurface read_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
    bool active_ = false;
public:
    explicit EglContextRestore(bool unbind = false)
    {
        auto& api = Api();
        if (!api.initialized || !api.getCurrentDisplay || !api.getCurrentContext) return;
        display_ = api.getCurrentDisplay();
        if (display_ != EGL_NO_DISPLAY) {
            draw_ = api.getCurrentSurface(EGL_DRAW);
            read_ = api.getCurrentSurface(EGL_READ);
            context_ = api.getCurrentContext();
            active_ = true;
            if (unbind && context_ != EGL_NO_CONTEXT)
                api.makeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
    }
    void Discard(EGLContext removed)
    {
        if (context_ == removed) {
            context_ = EGL_NO_CONTEXT;
            draw_ = read_ = EGL_NO_SURFACE;
        }
    }
    ~EglContextRestore() override
    {
        auto& api = Api();
        if (!active_ || !api.initialized || !api.makeCurrent || display_ == EGL_NO_DISPLAY) return;
        api.makeCurrent(display_, draw_, read_, context_);
    }
};

class PixelTransfer {
    const std::array<GLenum, 8> parameters{
        GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_PIXELS, GL_PACK_SKIP_ROWS,
        GL_PACK_IMAGE_HEIGHT, GL_PACK_SKIP_IMAGES, GL_PACK_SWAP_BYTES, GL_PACK_LSB_FIRST
    };
    GLint values[8]{}, previousActive = 0, texture = 0, buffer = 0;
public:
    PixelTransfer()
    {
        auto& api = Api();
        api.getIntegerv(GL_ACTIVE_TEXTURE, &previousActive);
        api.activeTexture(GL_TEXTURE0);
        api.getIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        api.getIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &buffer);
        api.bindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        for (unsigned i = 0; i < parameters.size(); ++i) {
            api.getIntegerv(parameters[i], &values[i]);
            api.pixelStorei(parameters[i], i ? 0 : 1);
        }
    }
    ~PixelTransfer()
    {
        auto& api = Api();
        for (unsigned i = 0; i < parameters.size(); ++i) api.pixelStorei(parameters[i], values[i]);
        api.bindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(buffer));
        api.bindTexture(GL_TEXTURE_2D, GLuint(texture));
        api.activeTexture(GLenum(previousActive));
    }
};

class InstrumentTarget final : public NativeInstrumentTarget {
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
    GLuint framebuffer_ = 0;
    GLuint color_ = 0;
    int width_ = 0;
    int height_ = 0;

    void Close() noexcept
    {
        auto& api = Api();
        if (!api.initialized || api.display == EGL_NO_DISPLAY) return;
        EglContextRestore restore;
        restore.Discard(context_);
        if (context_ != EGL_NO_CONTEXT && surface_ != EGL_NO_SURFACE) {
            if (api.makeCurrent(api.display, surface_, surface_, context_)) {
                if (framebuffer_) api.deleteFramebuffers(1, &framebuffer_);
                if (color_) api.deleteRenderbuffers(1, &color_);
            }
            api.makeCurrent(api.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
        framebuffer_ = color_ = 0;
        if (context_ != EGL_NO_CONTEXT) api.destroyContext(api.display, context_);
        if (surface_ != EGL_NO_SURFACE) api.destroySurface(api.display, surface_);
        context_ = EGL_NO_CONTEXT;
        surface_ = EGL_NO_SURFACE;
    }

public:
    InstrumentTarget(int w, int h) : width_(w), height_(h)
    {
        RequireTarget(width_ > 0 && height_ > 0 && width_ <= 16384 && height_ <= 16384,
            "Invalid native instrument dimensions");
        auto& api = Api();
        if (!api.EnsureInitialized())
            throw std::runtime_error(api.initError.empty() ? "EGL instrument target initialization failed" : api.initError);

        EglContextRestore restore;
        try {
            const EGLint pbufferAttrs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
            surface_ = api.createPbufferSurface(api.display, api.config, pbufferAttrs);
            RequireTarget(surface_ != EGL_NO_SURFACE, "Native instrument EGL pbuffer creation failed");

            const EGLint compatAttrs[] = {
                EGL_CONTEXT_MAJOR_VERSION, 3,
                EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT,
                EGL_NONE
            };
            context_ = api.createContext(api.display, api.config, EGL_NO_CONTEXT, compatAttrs);
            if (context_ == EGL_NO_CONTEXT) {
                const EGLint fallbackAttrs[] = {EGL_NONE};
                context_ = api.createContext(api.display, api.config, EGL_NO_CONTEXT, fallbackAttrs);
            }
            RequireTarget(context_ != EGL_NO_CONTEXT, "Native instrument OpenGL compatibility context creation failed");
            RequireTarget(api.makeCurrent(api.display, surface_, surface_, context_) == EGL_TRUE,
                "Native instrument activation failed");

            api.genFramebuffers(1, &framebuffer_);
            api.bindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
            api.genRenderbuffers(1, &color_);
            api.bindRenderbuffer(GL_RENDERBUFFER, color_);
            api.renderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width_, height_);
            api.framebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_);
            api.drawBuffer(GL_COLOR_ATTACHMENT0);
            api.readBuffer(GL_COLOR_ATTACHMENT0);
            RequireTarget(api.checkFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
                          api.getError() == GL_NO_ERROR,
                "Native instrument offscreen framebuffer creation failed");
        } catch (...) {
            Close();
            throw;
        }
    }

    ~InstrumentTarget() override { Close(); }

    void Activate() override
    {
        auto& api = Api();
        RequireTarget(api.makeCurrent(api.display, surface_, surface_, context_) == EGL_TRUE,
            "Native instrument activation failed");
        api.bindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    }

    void Readback(std::vector<std::uint8_t>& pixels) override
    {
        auto& api = Api();
        RequireTarget(api.getCurrentContext() == context_, "Native instrument readback requires its own context");
        pixels.resize(std::size_t(width_) * std::size_t(height_) * 4);
        PixelTransfer transfer;
        GLint previousFramebuffer = 0, previousBuffer = 0;
        api.getIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousFramebuffer);
        api.getIntegerv(GL_READ_BUFFER, &previousBuffer);
        api.bindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
        api.readBuffer(GL_COLOR_ATTACHMENT0);
        api.readPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        const GLenum error = api.getError();
        api.bindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(previousFramebuffer));
        api.readBuffer(GLenum(previousBuffer));
        RequireTarget(error == GL_NO_ERROR, "Native instrument framebuffer readback failed");
    }
};

} // namespace

std::unique_ptr<NativeGraphicsContext> SaveInstrumentGraphicsContext()
{
    return std::make_unique<EglContextRestore>(false);
}

std::unique_ptr<NativeGraphicsContext> ActivateInstrumentMainContext()
{
    return std::make_unique<EglContextRestore>(true);
}

std::unique_ptr<NativeInstrumentTarget> CreateInstrumentRenderTarget(int width, int height)
{
    return std::make_unique<InstrumentTarget>(width, height);
}

} // namespace orbiter::vulkan
