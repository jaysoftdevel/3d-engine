#include "shaders/hdr10.hlsli"
#include "shaders/scene_inputs.hlsli"
#define JSD_LIGHT_VECTOR float3
#define JSD_LIGHT_TEXT(...) __VA_ARGS__
#include "shaders/light_distribution.inc"
#undef JSD_LIGHT_TEXT
#undef JSD_LIGHT_VECTOR
#define JSD_EMISSION_TEXT(...) __VA_ARGS__
#include "shaders/emission_filter.inc"
#undef JSD_EMISSION_TEXT
#define JSD_WEATHER_VECTOR float3
#define JSD_WEATHER_MIX lerp
#define JSD_WEATHER_TEXT(...) __VA_ARGS__
#include "shaders/surface_weather.inc"
#undef JSD_WEATHER_TEXT
#undef JSD_WEATHER_MIX
#undef JSD_WEATHER_VECTOR
#include "shaders/scene_vertices.hlsli"
#include "shaders/scene_materials.hlsli"
#include "shaders/scene_lighting.hlsli"
#include "shaders/scene_fog.hlsli"
#include "shaders/scene_surface.hlsli"
#include "shaders/scene_sky.hlsli"
#include "shaders/scene_reflections.hlsli"
#include "shaders/scene_occlusion.hlsli"
#include "shaders/scene_exposure.hlsli"
#include "shaders/scene_post.hlsli"
#include "shaders/scene_particles.hlsli"
#include "shaders/scene_temporal.hlsli"

#include "dlss.hlsli"
#if defined(JSD_HIZ)
#include "shaders/scene_hiz.hlsli"
#endif
