#include "jsd/filesystem.hpp"
#include "frontier/platform.hpp"
#include "gl.hpp"
#include "gl/version.hpp"
#include <dlfcn.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace vl {
void GL::load(const std::function<void *(const char *)> &resolve) {
    GetIntegerv=reinterpret_cast<decltype(GetIntegerv)>(resolve("glGetIntegerv"));
    if (!GetIntegerv)
        throw std::runtime_error("No current OpenGL context");
    int major=0,minor=0,profile=0;
    GetIntegerv(0x821B,&major);   // GL_MAJOR_VERSION
    GetIntegerv(0x821C,&minor);   // GL_MINOR_VERSION
    GetIntegerv(0x9126,&profile); // GL_CONTEXT_PROFILE_MASK
    if ((profile&1)==0 || !rf::gl_version::supports(major,minor,rf::gl_version::minimumMinor))
        throw std::runtime_error("Desktop OpenGL 4.5 Core or newer required. Context reports "+
            std::to_string(major)+"."+std::to_string(minor)+" with profile mask "+std::to_string(profile));
    // ImageMemoryBarrier is the engine field name. Only glMemoryBarrier
    // exists in the GL API. Some GLX resolvers return stubs for unknown names.
    const auto loadEntry=[&](const char* name) {
        const char* symbol=std::string_view(name)=="glImageMemoryBarrier"?"glMemoryBarrier":name;
        auto* entry=resolve(symbol);
        if (!entry) throw std::runtime_error(std::string("Missing OpenGL function: ")+symbol);
        return entry;
    };
#define RF_LOAD(result, name, args)                                                                          \
    name = reinterpret_cast<decltype(name)>(loadEntry("gl" #name));
    VL_GL_FUNCTIONS(RF_LOAD)
    JSD_GL_FUNCTIONS(RF_LOAD)
    JSD_GL_CORE_FEATURES(RF_LOAD)
#undef RF_LOAD
    // Bindless entries exist only with the ARB suffix; resolvers may hand back a stub for the unsuffixed name.
    GetTextureHandle=reinterpret_cast<decltype(GetTextureHandle)>(resolve("glGetTextureHandleARB"));
    MakeTextureHandleResident=reinterpret_cast<decltype(MakeTextureHandleResident)>(resolve("glMakeTextureHandleResidentARB"));
    MakeTextureHandleNonResident=reinterpret_cast<decltype(MakeTextureHandleNonResident)>(resolve("glMakeTextureHandleNonResidentARB"));
    UniformHandleui64=reinterpret_cast<decltype(UniformHandleui64)>(resolve("glUniformHandleui64ARB"));
}
} // namespace vl
namespace rf {
namespace {
template <class F> F symbol(void *lib, const char *name) {
    auto p = reinterpret_cast<F>(dlsym(lib, name));
    if (!p)
        throw std::runtime_error(std::string("Missing platform entry: ") + name);
    return p;
}
} // namespace
std::filesystem::path executableDirectory() {
    char *base = SDL_GetBasePath();
    if (!base) throw std::runtime_error(std::string("Cannot locate executable: ") + SDL_GetError());
    std::filesystem::path result=jsd::utf8_path(base);
    SDL_free(base);
    return result;
}
namespace {
bool containsIgnoringCase(std::string_view text,std::string_view token) noexcept {
    const auto lower=[](char c) { return c>='A' && c<='Z'?char(c-'A'+'a'):c; };
    return std::search(text.begin(),text.end(),token.begin(),token.end(),
        [&](char a,char b) { return lower(a)==lower(b); })!=text.end();
}

class ScopedEnvironment {
public:
    ScopedEnvironment(const char* name,const char* value) : name_(name) {
        if (const auto* previous=std::getenv(name)) previous_=previous;
        if (!set(value)) {
            set(previous_?previous_->c_str():nullptr);
            throw std::runtime_error(std::string("Could not configure ")+name);
        }
    }
    ~ScopedEnvironment() { set(previous_?previous_->c_str():nullptr); }
    ScopedEnvironment(const ScopedEnvironment&)=delete;
    ScopedEnvironment& operator=(const ScopedEnvironment&)=delete;

private:
    bool set(const char* value) const noexcept {
        return value?setenv(name_,value,1)==0:unsetenv(name_)==0;
    }

    const char* name_;
    std::optional<std::string> previous_;
};

class ScopedHint {
public:
    ScopedHint(const char* name,const char* value) : name_(name) {
        if (const auto* previous=SDL_GetHint(name)) previous_=previous;
        if (!SDL_SetHint(name,value))
            throw std::runtime_error(std::string("Could not configure ")+name);
    }
    ~ScopedHint() {
        if (previous_) SDL_SetHint(name_,previous_->c_str());
        else SDL_ResetHint(name_);
    }
    ScopedHint(const ScopedHint&)=delete;
    ScopedHint& operator=(const ScopedHint&)=delete;

private:
    const char* name_;
    std::optional<std::string> previous_;
};

enum class WindowApi { System, Egl, MesaSoftware, MesaSoftwareEgl };
enum class DeviceRequired { Any, Hardware, MesaSoftware };

}

const char* graphicsPathName(GraphicsPath path) noexcept {
    switch (path) {
    case GraphicsPath::System: return "System OpenGL";
    case GraphicsPath::MesaDirect3D12: return "Mesa Direct3D 12";
    case GraphicsPath::MesaSoftware: return "Mesa software";
    case GraphicsPath::OffscreenEgl: return "Surfaceless EGL";
    case GraphicsPath::Direct3D12: return "Native Direct3D 12";
    case GraphicsPath::Direct3D11: return "Native Direct3D 11";
    }
    return "System OpenGL";
}

bool GraphicsDriver::supportsDesktopOpenGL46() const noexcept {
    const auto* begin=version.data();
    const auto* end=begin+version.size();
    int major=0,minor=0;
    const auto first=std::from_chars(begin,end,major);
    if (first.ec!=std::errc{} || first.ptr==end || *first.ptr!='.') return false;
    const auto second=std::from_chars(first.ptr+1,end,minor);
    if (second.ec!=std::errc{} || (second.ptr!=end && *second.ptr!='.' && *second.ptr!=' ')) return false;
    return major>desktopOpenGLMajor || (major==desktopOpenGLMajor && minor>=desktopOpenGLMinor);
}
bool GraphicsDriver::isDirect3D12() const noexcept {
    return renderer.starts_with("D3D12 (");
}
bool GraphicsDriver::isMesa() const noexcept {
    return containsIgnoringCase(version,"Mesa") || containsIgnoringCase(vendor,"Mesa") ||
        containsIgnoringCase(renderer,"Mesa") || isDirect3D12();
}
bool GraphicsDriver::isSoftware() const noexcept {
    constexpr std::array<std::string_view,12> software{
        "llvmpipe","softpipe","swrast","lavapipe","swiftshader","software rasterizer","software renderer",
        "gdi generic","microsoft basic render driver","microsoft basic display adapter","(warp)","apple software renderer"};
    return std::any_of(software.begin(),software.end(),[&](std::string_view name) {
        return containsIgnoringCase(renderer,name);
    });
}

Platform::Platform(bool headless,int w,int h,bool fullscreen,const std::string& title,
                   const std::filesystem::path& direct3d12Driver,DesktopRendering rendering)
    : offscreen(headless), width(w), height(h) {
    if (!direct3d12Driver.empty())
        throw std::invalid_argument("Loading a separate Direct3D 12 graphics driver is unsupported");
    const bool preferNative=rendering==DesktopRendering::PreferNative;
    const bool requireHardware=rendering==DesktopRendering::RequireHardware;
    const bool useDesktopContext=!headless || preferNative || requireHardware;
    if (useDesktopContext) {
        bool sawSystemMesaSoftware=false;
        std::string systemVideo;
        const auto open=[&](WindowApi api,bool acceleratedVisual,DeviceRequired required) {
            std::optional<ScopedHint> egl;
            std::optional<ScopedEnvironment> software,glxVendor;
            if (api==WindowApi::Egl || api==WindowApi::MesaSoftwareEgl)
                egl.emplace("SDL_VIDEO_X11_FORCE_EGL","1");
            if (api==WindowApi::MesaSoftware || api==WindowApi::MesaSoftwareEgl)
                software.emplace("LIBGL_ALWAYS_SOFTWARE","true");
            SDL_SetMainReady();
            if (SDL_Init(vl::sdl::video)<0)
                throw std::runtime_error(SDL_GetError());
            videoInitialized=true;
            const auto* selected=SDL_GetCurrentVideoDriver();
            const std::string_view video=selected?selected:"";
            if (api==WindowApi::System && systemVideo.empty()) systemVideo=video;
            if (!headless && (preferNative || requireHardware) &&
                (video.empty() || video=="offscreen" || video=="dummy"))
                throw std::runtime_error("A desktop video driver is required for play");
            const auto* forceEgl=SDL_GetHint("SDL_VIDEO_X11_FORCE_EGL");
            if (api==WindowApi::MesaSoftware && video=="x11" &&
                (!forceEgl || std::string_view(forceEgl)!="1"))
                glxVendor.emplace("__GLX_VENDOR_LIBRARY_NAME","mesa");
            SDL_GL_SetAttribute(vl::sdl::acceleratedVisual,acceleratedVisual?1:-1);
            SDL_GL_SetAttribute(5,1);
            SDL_GL_SetAttribute(6,24);
            SDL_GL_SetAttribute(21,1);
            SDL_GL_SetAttribute(17,desktopOpenGLMajor);
            SDL_GL_SetAttribute(18,desktopOpenGLMinor);
            window=SDL_CreateWindow(title.c_str(),vl::sdl::centered,vl::sdl::centered,w,h,
                vl::sdl::openGL | vl::sdl::highDPI | vl::sdl::hidden |
                (headless?0u:fullscreen?vl::sdl::fullscreen:vl::sdl::resizable));
            if (!window)
                throw std::runtime_error(std::string("Could not open an OpenGL window: ")+SDL_GetError());
            // GLX and EGL select the version at context creation. Keep the
            // hidden window, pixel format and selected GPU for both attempts.
            std::string failures;
            for (const int minor:gl_version::minorVersions) {
                if (SDL_GL_SetAttribute(18,minor)==0)
                    sdlContext=SDL_GL_CreateContext(window);
                if (sdlContext) break;
                if (!failures.empty()) failures+="; ";
                failures+="OpenGL 4."+std::to_string(minor)+" Core: "+SDL_GetError();
            }
            if (!sdlContext) throw std::runtime_error(failures);
            const auto driver=graphicsDriver();
            if (required==DeviceRequired::Hardware && driver.isSoftware()) {
                if ((api==WindowApi::System || api==WindowApi::Egl) && driver.isMesa())
                    sawSystemMesaSoftware=true;
                throw std::runtime_error("The driver returned software renderer '"+driver.renderer+"'");
            }
            if (required==DeviceRequired::MesaSoftware && (!driver.isMesa() || !driver.isSoftware()))
                throw std::runtime_error("The driver returned '"+driver.renderer+"' instead of Mesa software rendering");
            // Check the renderer's actual entry points before committing to this context.
            vl::GL functions;
            functions.load([this](const char* name) { return resolve(name); });
            graphicsPath_=driver.isDirect3D12()?GraphicsPath::MesaDirect3D12:
                driver.isSoftware() && driver.isMesa()?GraphicsPath::MesaSoftware:GraphicsPath::System;
            SDL_GL_SetSwapInterval(1);
            if (!headless) {
                SDL_SetWindowMinimumSize(window,960,540);
                SDL_ShowWindow(window);
            }
            dimensions();
        };

        if (!preferNative) {
            try {
                open(WindowApi::System,requireHardware,requireHardware?DeviceRequired::Hardware:DeviceRequired::Any);
            } catch (...) {
                closeWindow();
                throw;
            }
            return;
        }
        const auto attempt=[&](const char* name,WindowApi api,bool accelerated,DeviceRequired required) {
            try {
                open(api,accelerated,required);
                return true;
            } catch (const std::runtime_error& error) {
                closeWindow();
                if (!graphicsAttempts_.empty()) graphicsAttempts_+='\n';
                graphicsAttempts_+=std::string(name)+": "+error.what();
                return false;
            } catch (...) {
                closeWindow();
                throw;
            }
        };
        if (attempt("System hardware OpenGL",WindowApi::System,false,DeviceRequired::Hardware)) return;
        const bool tryEgl=systemVideo=="x11" && !SDL_GetHint("SDL_VIDEO_X11_FORCE_EGL");
        if (tryEgl &&
            attempt("System hardware EGL",WindowApi::Egl,false,DeviceRequired::Hardware)) return;
        if (!systemVideo.empty() &&
            attempt("Mesa software fallback",WindowApi::MesaSoftware,false,DeviceRequired::MesaSoftware)) return;
        if (tryEgl &&
            attempt("Mesa software EGL fallback",WindowApi::MesaSoftwareEgl,false,DeviceRequired::MesaSoftware)) return;
        if (sawSystemMesaSoftware &&
            attempt("System Mesa software fallback",WindowApi::System,false,DeviceRequired::MesaSoftware)) return;
        throw std::runtime_error("Could not initialise desktop OpenGL 4.6 or 4.5 Core.\n"+graphicsAttempts_+
            "\nCheck the graphics driver and display in this session with glxinfo -B.");
    }
    graphicsPath_=GraphicsPath::OffscreenEgl;
    try {
        eglLib=dlopen("libEGL.so.1",RTLD_NOW | RTLD_LOCAL);
        glLib=dlopen("libGL.so.1",RTLD_NOW | RTLD_LOCAL);
        if (!eglLib) throw std::runtime_error("Offscreen verification requires EGL");
        const auto proc=symbol<void *(*)(const char *)>(eglLib,"eglGetProcAddress");
        const auto platformDisplay=
            reinterpret_cast<void *(*)(unsigned,void *,const int *)>(proc("eglGetPlatformDisplayEXT"));
        if (!platformDisplay) throw std::runtime_error("Surfaceless EGL unavailable");
        display=platformDisplay(0x31DD,nullptr,nullptr);
        if (!symbol<unsigned (*)(void *,int *,int *)>(eglLib,"eglInitialize")(display,nullptr,nullptr))
            throw std::runtime_error("EGL initialization failed");
        if (!symbol<unsigned (*)(unsigned)>(eglLib,"eglBindAPI")(0x30A2))
            throw std::runtime_error("EGL desktop OpenGL API is unavailable");
        const int cfgAttrib[]={0x3024,8,0x3023,8,0x3022,8,0x3021,8,0x3025,24,0x3033,1,0x3040,8,0x3038};
        void* config=nullptr;
        int count=0;
        if (!symbol<unsigned (*)(void *,const int *,void **,int,int *)>(eglLib,"eglChooseConfig")(
            display,cfgAttrib,&config,1,&count) || !count)
            throw std::runtime_error("EGL config unavailable");
        const int pb[]={0x3057,w,0x3056,h,0x3038};
        surface=symbol<void *(*)(void *,void *,const int *)>(eglLib,"eglCreatePbufferSurface")(display,config,pb);
        if (!surface) throw std::runtime_error("EGL pbuffer creation failed");
        const auto create=symbol<void *(*)(void *,void *,void *,const int *)>(eglLib,"eglCreateContext");
        for (const int minor:gl_version::minorVersions) {
            const int ca[]={0x3098,desktopOpenGLMajor,0x30FB,minor,0x30FD,1,0x3038};
            context=create(display,config,nullptr,ca);
            if (context) break;
        }
        if (!context ||
            !symbol<unsigned (*)(void *,void *,void *,void *)>(eglLib,"eglMakeCurrent")(display,surface,surface,context))
            throw std::runtime_error("Cannot activate an OpenGL 4.6 or 4.5 Core offscreen context");
        vl::GL functions;
        functions.load([this](const char* name) { return resolve(name); });
    } catch (...) {
        closeOffscreen();
        throw;
    }
}
Platform::Platform(bool headless, int w, int h, bool fullscreen, const std::string& title,
                   const std::filesystem::path& direct3d12Driver)
    : Platform(headless,w,h,fullscreen,title,direct3d12Driver,
               headless?DesktopRendering::Automatic:DesktopRendering::PreferNative) {}
Platform::Platform(bool headless, int w, int h, bool fullscreen, const std::string& title)
    : Platform(headless, w, h, fullscreen, title, {}) {}

Platform::~Platform() {
    if (eglLib) closeOffscreen();
    else closeWindow();
}
void Platform::closeOffscreen() noexcept {
    if (eglLib) {
        const auto destroy=[&](const char* name,void* resource) {
            const auto operation=reinterpret_cast<unsigned (*)(void *,void *)>(dlsym(eglLib,name));
            if (resource && operation) operation(display,resource);
        };
        auto makeCurrent =
            reinterpret_cast<unsigned (*)(void *, void *, void *, void *)>(dlsym(eglLib, "eglMakeCurrent"));
        if (display && makeCurrent) makeCurrent(display,nullptr,nullptr,nullptr);
        destroy("eglDestroyContext",context);
        destroy("eglDestroySurface",surface);
        const auto terminate=reinterpret_cast<unsigned (*)(void *)>(dlsym(eglLib,"eglTerminate"));
        if (display && terminate) terminate(display);
        dlclose(eglLib);
        eglLib=nullptr;
    }
    if (glLib) {
        dlclose(glLib);
        glLib=nullptr;
    }
}
void Platform::closeWindow() noexcept {
    if (sdlContext) {
        SDL_GL_DeleteContext(sdlContext);
        sdlContext=nullptr;
    }
    if (window) {
        SDL_DestroyWindow(window);
        window=nullptr;
    }
    if (videoInitialized) {
        SDL_QuitSubSystem(vl::sdl::video);
        videoInitialized=false;
    }
}
GraphicsDriver Platform::graphicsDriver() const {
    const auto getString = reinterpret_cast<decltype(vl::GL::GetString)>(resolve("glGetString"));
    if (!getString)
        throw std::runtime_error("Could not query the graphics driver");
    const auto renderer = getString(vl::GL_RENDERER);
    const auto version = getString(vl::GL_VERSION);
    const auto vendor = getString(0x1F00); // GL_VENDOR
    if (!renderer || !version)
        throw std::runtime_error("Could not identify the current graphics context");
    return {reinterpret_cast<const char*>(renderer),reinterpret_cast<const char*>(version),
        vendor?reinterpret_cast<const char*>(vendor):"",graphicsPath_};
}
void *Platform::resolve(const char *name) const {
    if (window)
        return SDL_GL_GetProcAddress(name);
    auto get = reinterpret_cast<void *(*)(const char *)>(dlsym(eglLib, "eglGetProcAddress"));
    void *p = get(name);
    return p ? p : (glLib ? dlsym(glLib, name) : nullptr);
}
void Platform::present() {
    if (!offscreen)
        SDL_GL_SwapWindow(window);
}
void Platform::captureMouse(bool capture) {
    if (!offscreen) {
        SDL_SetRelativeMouseMode(capture ? 1 : 0);
        SDL_ShowCursor(capture ? 0 : 1);
    }
}
void Platform::dimensions() {
    if (window)
        SDL_GL_GetDrawableSize(window, &width, &height);
}
bool Platform::setFullscreen(bool enabled) {
    if (offscreen)
        return false;
    if (SDL_SetWindowFullscreen(window, enabled ? vl::sdl::fullscreen : 0) < 0)
        return false;
    dimensions();
    return true;
}
bool Platform::isFullscreen() const {
    return !offscreen && (SDL_GetWindowFlags(window) & vl::sdl::fullscreen) == vl::sdl::fullscreen;
}
bool Platform::setVSync(bool enabled) {
    return !offscreen && SDL_GL_SetSwapInterval(enabled ? 1 : 0) == 0;
}
} // namespace rf
