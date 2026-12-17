#pragma once

namespace rf::gfx::shader {
#define JSD_WEATHER_VECTOR vec3
#define JSD_WEATHER_MIX mix
#define JSD_STRINGIFY_WEATHER(...) #__VA_ARGS__
#define JSD_WEATHER_TEXT(...) JSD_STRINGIFY_WEATHER(__VA_ARGS__)
inline constexpr char surfaceWeather[] =
#include "dx12/shaders/surface_weather.inc"
;
#undef JSD_WEATHER_TEXT
#undef JSD_STRINGIFY_WEATHER
#undef JSD_WEATHER_MIX
#undef JSD_WEATHER_VECTOR
} // namespace rf::gfx::shader
