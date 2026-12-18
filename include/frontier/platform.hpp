#pragma once
#include "sdl.hpp"
#include <cstdint>
#include <filesystem>
#ifdef _WIN32
#include <memory>
#endif
#include <string>
#include <vector>

namespace rf {
#ifdef _WIN32
namespace gfx::dx12 { class Device; }
namespace gfx::dx11 { class Device; }
#ifdef JSD_NATIVE_D3D11
using NativeGraphicsDevice=gfx::dx11::Device;
#else
using NativeGraphicsDevice=gfx::dx12::Device;
#endif
#endif
inline constexpr int desktopOpenGLMajor=4,desktopOpenGLMinor=6;
std::filesystem::path executableDirectory();
enum class GraphicsPath { System, MesaDirect3D12, MesaSoftware, OffscreenEgl, Direct3D12, Direct3D11 };
const char* graphicsPathName(GraphicsPath) noexcept;
struct GraphicsDriver {
    std::string renderer;
    std::string version;
    std::string vendor{};
    GraphicsPath path=GraphicsPath::System;
    bool supportsDesktopOpenGL46() const noexcept;
    bool isDirect3D12() const noexcept;
    bool isMesa() const noexcept;
    bool isSoftware() const noexcept;
};

struct GraphicsAdapter {
    std::string name;
    uint32_t vendorId{}, deviceId{};
    uint64_t dedicatedBytes{};
    bool software{}, current{}, supportsD3D12{}; // Hardware meets the requirements of the native renderer.
    // Windows DXGI LUID, packed high word then low word. Zero means unavailable.
    std::uint64_t nativeId{};
    unsigned d3d12FeatureLevel{}; // D3D feature level encoding, for example 0xc100 for 12_1.
    unsigned d3d12ShaderModel{}; // Runtime value encoded as major/minor nibbles.
    unsigned d3d12ResourceBindingTier{};
    bool d3d12EnhancedBarriers{};
    unsigned d3d11FeatureLevel{};
    // Driver capabilities. Zero latency means the swap chain uses normal presentation.
    unsigned d3d12RayTracingTier{}, d3d12MaximumFrameLatency{};
    bool d3d12HardwareRayTracing{}, d3d12MeshShaders{}, d3d12WaveOps{}, d3d12NativeFloat16{};
    bool d3d12ShaderExecutionReordering{}, d3d12UnifiedMemory{};
    std::uint64_t localVideoMemoryBudgetBytes{};
};

enum class DesktopRendering { Automatic, RequireHardware, PreferNative };

class Platform {
#ifdef _WIN32
    std::unique_ptr<NativeGraphicsDevice> nativeDevice_;
    bool vsync_=true;
    std::uint32_t sdlSubsystem_{};
#else
    void *sdlContext = nullptr;
    void *eglLib = nullptr;
    void *glLib = nullptr;
    void *display = nullptr;
    void *surface = nullptr;
    void *context = nullptr;
#endif

  public:
    SDL_Window *window = nullptr;
    bool offscreen = false;
  private:
#ifndef _WIN32
    bool videoInitialized = false;
#endif
    std::string graphicsAttempts_;
    GraphicsPath graphicsPath_=GraphicsPath::System;
  public:
    int width = 1280, height = 720;
    Platform(bool headless = false, int w = 1280, int h = 720, bool fullscreen = false,
             const std::string& title = "JSD Game Engine");
    Platform(bool headless, int w, int h, bool fullscreen, const std::string& title,
             const std::filesystem::path& direct3d12Driver);
    // Kept for existing callers. Graphics use the platform runtime and direct3d12Driver must be empty.
    Platform(bool headless, int w, int h, bool fullscreen, const std::string& title,
             const std::filesystem::path& direct3d12Driver, DesktopRendering rendering);
    ~Platform();
    Platform(const Platform &) = delete;
    Platform &operator=(const Platform &) = delete;
    void *resolve(const char *name) const;
#ifdef _WIN32
    NativeGraphicsDevice& direct3DDevice() const;
#endif
    GraphicsDriver graphicsDriver() const;
    // Enumerate adapters even when context creation failed. A context can identify the active adapter.
    static std::vector<GraphicsAdapter> graphicsAdapters(const Platform* current=nullptr);
    const std::string& graphicsAttempts() const noexcept { return graphicsAttempts_; }
    void present();
    void captureMouse(bool capture);
    void dimensions();
    // Borderless desktop fullscreen; existing constructors retain windowed behavior.
    bool setFullscreen(bool enabled);
    bool isFullscreen() const;
    bool setVSync(bool enabled);

  private:
    void closeWindow() noexcept;
#ifndef _WIN32
    void closeOffscreen() noexcept;
#endif
};
} // namespace rf
