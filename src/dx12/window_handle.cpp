#include <SDL_syswm.h>

extern "C" HWND jsdNativeWindowHandle(SDL_Window* window) {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window,&info) || info.subsystem!=SDL_SYSWM_WINDOWS)
        return nullptr;
    return info.info.win.window;
}
