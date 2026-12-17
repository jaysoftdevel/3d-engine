#include "frontier/platform.hpp"
#include "jsd/filesystem.hpp"
#ifdef JSD_NATIVE_D3D11
#include "dx11/device.hpp"
#else
#include "dx12/device.hpp"
#endif
#include "dx12/windows_version.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <stdexcept>
#include <string_view>

extern "C" HWND jsdNativeWindowHandle(SDL_Window*);

namespace rf {
namespace {
#ifdef JSD_NATIVE_D3D11
constexpr auto nativePath=GraphicsPath::Direct3D11;
#else
constexpr auto nativePath=GraphicsPath::Direct3D12;
#endif
bool containsIgnoringCase(std::string_view text,std::string_view token) noexcept {
    const auto lower=[](char c) { return c>='A' && c<='Z'?char(c-'A'+'a'):c; };
    return std::search(text.begin(),text.end(),token.begin(),token.end(),
        [&](char a,char b) { return lower(a)==lower(b); })!=text.end();
}

std::string adapterVendor(std::uint32_t id) {
    switch (id) {
    case 0x10de: return "NVIDIA";
    case 0x1002:
    case 0x1022: return "AMD";
    case 0x8086: return "Intel";
    case 0x1414: return "Microsoft";
    default: return "DXGI";
    }
}
}

std::filesystem::path executableDirectory() {
    char* base=SDL_GetBasePath();
    if (!base) throw std::runtime_error(std::string("Cannot locate executable: ")+SDL_GetError());
    const std::unique_ptr<char,decltype(&SDL_free)> owner(base,SDL_free);
    return jsd::utf8_path(base);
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
    return "Unknown graphics path";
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
    return path==GraphicsPath::Direct3D12 || path==GraphicsPath::MesaDirect3D12 || renderer.starts_with("D3D12 (");
}
bool GraphicsDriver::isMesa() const noexcept {
    return path==GraphicsPath::MesaDirect3D12 || path==GraphicsPath::MesaSoftware ||
        containsIgnoringCase(version,"Mesa") || containsIgnoringCase(vendor,"Mesa") ||
        containsIgnoringCase(renderer,"Mesa");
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
                   const std::filesystem::path& direct3d12Driver,DesktopRendering)
    : offscreen(headless),graphicsPath_(nativePath),width(w),height(h) {
    if (!direct3d12Driver.empty())
        throw std::invalid_argument("Windows uses the native Direct3D system runtime");
    if (w<=0 || h<=0) throw std::invalid_argument("Invalid Direct3D output size");
    try {
        SDL_SetMainReady();
        if (headless) {
            if (SDL_Init(vl::sdl::events)<0) throw std::runtime_error(SDL_GetError());
            sdlSubsystem_=vl::sdl::events;
            nativeDevice_=std::make_unique<NativeGraphicsDevice>(nullptr,w,h,true);
            return;
        }
        SDL_SetHintWithPriority("SDL_WINDOWS_DPI_AWARENESS","permonitorv2",vl::sdl::overrideHint);
        SDL_SetHintWithPriority("SDL_WINDOWS_DPI_SCALING","0",vl::sdl::overrideHint);
        if (SDL_Init(vl::sdl::video)<0) throw std::runtime_error(SDL_GetError());
        sdlSubsystem_=vl::sdl::video;
        const auto flags=vl::sdl::highDPI | vl::sdl::hidden |
            (fullscreen?vl::sdl::fullscreen:vl::sdl::resizable);
        window=SDL_CreateWindow(title.c_str(),vl::sdl::centered,vl::sdl::centered,w,h,flags);
        if (!window) throw std::runtime_error(std::string("Could not open a Windows window: ")+SDL_GetError());
        const auto hwnd=jsdNativeWindowHandle(window);
        if (!hwnd) throw std::runtime_error(std::string("Could not identify the native Windows window: ")+SDL_GetError());
        SDL_SetWindowMinimumSize(window,960,540);
        dimensions();
        nativeDevice_=std::make_unique<NativeGraphicsDevice>(hwnd,width,height,false);
        SDL_ShowWindow(window);
    } catch (...) {
        closeWindow();
        throw;
    }
}
Platform::Platform(bool headless,int w,int h,bool fullscreen,const std::string& title,
                   const std::filesystem::path& direct3d12Driver)
    : Platform(headless,w,h,fullscreen,title,direct3d12Driver,DesktopRendering::Automatic) {}
Platform::Platform(bool headless,int w,int h,bool fullscreen,const std::string& title)
    : Platform(headless,w,h,fullscreen,title,{}) {}

Platform::~Platform() { closeWindow(); }
void Platform::closeWindow() noexcept {
    nativeDevice_.reset();
    if (window) {
        SDL_DestroyWindow(window);
        window=nullptr;
    }
    if (sdlSubsystem_) {
        SDL_QuitSubSystem(sdlSubsystem_);
        sdlSubsystem_=0;
    }
}
NativeGraphicsDevice& Platform::direct3DDevice() const {
    if (!nativeDevice_) throw std::runtime_error("No native Direct3D device");
    return *nativeDevice_;
}
GraphicsDriver Platform::graphicsDriver() const {
    const auto adapter=direct3DDevice().adapterInfo();
    const unsigned level=adapter.d3d11FeatureLevel?adapter.d3d11FeatureLevel:adapter.d3d12FeatureLevel;
    auto version=std::string(graphicsPathName(graphicsPath_))+" (feature level "+std::to_string(level>>12u)+
        '_'+std::to_string(level>>8u&15u);
    if (adapter.d3d11FeatureLevel) version+=", Shader Model 5.0";
    else if (adapter.d3d12ShaderModel)
        version+=", Shader Model "+std::to_string(adapter.d3d12ShaderModel>>4u)+
            "."+std::to_string(adapter.d3d12ShaderModel&15u);
    version+=')';
    const auto windows=gfx::dx12::windowsVersion();
    if (windows.build) {
        version+=" on Windows build "+std::to_string(windows.build);
        if (windows.revision) version+='.'+std::to_string(*windows.revision);
    }
    return {adapter.name,std::move(version),adapterVendor(adapter.vendorId),graphicsPath_};
}
void* Platform::resolve(const char*) const { return nullptr; }
void Platform::present() { direct3DDevice().present(vsync_); }
void Platform::captureMouse(bool capture) {
    if (!offscreen) {
        SDL_SetRelativeMouseMode(capture?1:0);
        SDL_ShowCursor(capture?0:1);
    }
}
void Platform::dimensions() {
    if (window && !offscreen) {
        constexpr unsigned minimized=0x40; // SDL_WINDOW_MINIMIZED
        if (SDL_GetWindowFlags(window)&minimized) width=height=0;
        else SDL_GetWindowSizeInPixels(window,&width,&height);
    }
}
bool Platform::setFullscreen(bool enabled) {
    if (offscreen || SDL_SetWindowFullscreen(window,enabled?vl::sdl::fullscreen:0)<0) return false;
    dimensions();
    return true;
}
bool Platform::isFullscreen() const {
    return !offscreen && (SDL_GetWindowFlags(window)&vl::sdl::fullscreen)==vl::sdl::fullscreen;
}
bool Platform::setVSync(bool enabled) {
    if (offscreen) return false;
    vsync_=enabled;
    return true;
}
}
