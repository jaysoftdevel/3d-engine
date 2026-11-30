#pragma once
#include "sdl.hpp"
#include <string>
#include <filesystem>

namespace rf {
std::filesystem::path executableDirectory();
struct GraphicsDriver {
    std::string renderer;
    std::string version;
    bool isDirect3D12() const noexcept { return renderer.starts_with("D3D12 ("); }
};

class Platform {
    void *sdlContext = nullptr;
    void *eglLib = nullptr;
    void *glLib = nullptr;
    void *display = nullptr;
    void *surface = nullptr;
    void *context = nullptr;

  public:
    SDL_Window *window = nullptr;
    bool offscreen = false;
  private:
    bool explicitOpenGl = false;
  public:
    int width = 1280, height = 720;
    Platform(bool headless = false, int w = 1280, int h = 720, bool fullscreen = false,
             const std::string& title = "JSD Game Engine");
    Platform(bool headless, int w, int h, bool fullscreen, const std::string& title,
             const std::filesystem::path& direct3d12Driver);
    ~Platform();
    Platform(const Platform &) = delete;
    Platform &operator=(const Platform &) = delete;
    void *resolve(const char *name) const;
    GraphicsDriver graphicsDriver() const;
    void present();
    void captureMouse(bool capture);
    void dimensions();
    // Borderless desktop fullscreen; existing constructors retain windowed behavior.
    bool setFullscreen(bool enabled);
    bool isFullscreen() const;
    bool setVSync(bool enabled);

  private:
    void closeWindow() noexcept;
};
} // namespace rf
