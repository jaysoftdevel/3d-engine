/* The bundled SDL source tree excludes its optional Direct3D renderers.
 * Keep their public device-query functions available for SDL's dynamic API;
 * native graphics devices are owned by the engine. */
#include "../third_party/SDL2/src/SDL_internal.h"
#include "SDL_system.h"
#if defined(__WIN32__)
#if !SDL_VIDEO_RENDER_D3D
IDirect3DDevice9 *SDLCALL SDL_RenderGetD3D9Device(SDL_Renderer *renderer)
{
    (void)renderer;
    SDL_SetError("The SDL Direct3D 9 renderer is disabled");
    return NULL;
}
#endif
#if !SDL_VIDEO_RENDER_D3D11
ID3D11Device *SDLCALL SDL_RenderGetD3D11Device(SDL_Renderer *renderer)
{
    (void)renderer;
    SDL_SetError("The SDL Direct3D 11 renderer is disabled");
    return NULL;
}
#endif
#if !SDL_VIDEO_RENDER_D3D12
ID3D12Device *SDLCALL SDL_RenderGetD3D12Device(SDL_Renderer *renderer)
{
    (void)renderer;
    SDL_SetError("The engine owns its Direct3D 12 device");
    return NULL;
}
#endif
#endif
