#pragma once

namespace rf::gfx::lighting {

#define JSD_LIGHT_VECTOR vec3
#define JSD_STRINGIFY_LIGHT(...) #__VA_ARGS__
#define JSD_LIGHT_TEXT(...) JSD_STRINGIFY_LIGHT(__VA_ARGS__)
inline constexpr char lightDistribution[]=
#include "dx12/shaders/light_distribution.inc"
;
#undef JSD_LIGHT_TEXT
#undef JSD_STRINGIFY_LIGHT
#undef JSD_LIGHT_VECTOR

} // namespace rf::gfx::lighting
