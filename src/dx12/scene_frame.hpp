#pragma once

#include "renderer_internal.hpp"

#include <array>

namespace rf::gfx::dx12 {

inline constexpr DXGI_FORMAT hdrFormat=DXGI_FORMAT_R16G16B16A16_FLOAT;
inline constexpr DXGI_FORMAT depthFormat=DXGI_FORMAT_D32_FLOAT;
inline constexpr DXGI_FORMAT reflectionSurfaceFormat=DXGI_FORMAT_R32G32_UINT;
inline constexpr unsigned noIndex=~0u;

using Float4=std::array<float,4>;
using Uint4=std::array<unsigned,4>;

// Layouts shared with scene.hlsl. Mat4 stores its columns consecutively.
struct Instance {
    Mat4 model, normalModel;
    Float4 albedo, emission, surface, coating, mapping, movement, glass, detail, tire;
    Float4 optics, transmission, refinish;
    Uint4 images, modes;
    Uint4 damage;
    Mat4 previousModel;
};
struct SceneLight { Float4 positionRadius,colorIntensity,directionCone,shape,emitter,emitterCross; };
struct Mark { Float4 centerRadius,offsetAbrasion,travel; };
struct Sprite { Float4 positionSize,velocityRotation,color,shape; };
static_assert(sizeof(Sprite)==64);
struct FogRegion { Float4 centerDensity,halfExtentNoise,albedo,emission,velocity; };
struct Frame {
    Mat4 viewProjection,inverseViewProjection,sunViewProjection;
    Float4 eyeTime,skyAmbient,groundFog,sunDirection,sunColorIntensity,atmosphere,panorama,aerial,aerialColor,
        shadow,rightVector,upVector,outputOptions,bloomOptions,sourceSize,speedOptions,speedSubject,effects,displaySize;
    Float4 windshieldOptions,windshieldUpper,windshieldLower,windshieldWiper;
    Uint4 resources,displayModes,lightGrid;
    Uint4 sceneFeatures{noIndex,0u,noIndex,noIndex}; // readable depth, contact quality, reflection surface and trace SRVs
    Mat4 previousViewProjection;
    Float4 temporalOptions; // current jitter UV, history weight, camera near plane
    Uint4 temporalResources{noIndex,noIndex,noIndex,0u}; // motion, previous history, sharp HDR SRVs and TAA flag
    Uint4 froxelGrid;
    Float4 froxelOptions;
    Uint4 reflectionOptions{0u,0u,0u,noIndex}; // ray quality, trace width, trace height, previous trace SRV
    Float4 reflectionReprojection; // previous jitter UV
    Float4 postLens; // focus depth, circle scale in pixels, maximum blur radius, near / far
    Float4 postLensRange; // near depth, tap limit, physical lens flag, reserved
    Float4 postMotion; // shutter fraction, radius in 1080p pixels, tap limit, reserved
    Mat4 sunFarViewProjection;
    Float4 sunFarShadow;
    Uint4 shadowResources{noIndex,0u,0u,0u}; // far sun depth SRV, near penumbra quality
    Uint4 localReflectionResources{noIndex,0u,0u,0u}; // atlas SRV and grid dimensions
    Float4 localReflectionGrid; // world XZ origin, spacing and minimum probe height
    Float4 localReflectionHeight; // encoded height range
    Float4 moonDirectionRadius;
    Float4 celestialOptions; // moon intensity, authored solar disc, star seed, cloud density
    Float4 starBasisX,starBasisY,starBasisZ; // xyz orientation rows, X.w turbidity, Y.w cloud quality
    Float4 irradianceOrigin,irradianceInvSpacing;
    Uint4 irradianceResources{noIndex,0u,0u,0u};
    Float4 exposureControls; // adaptation per frame, minimum EV, maximum EV, local strength
    Uint4 exposureResources{noIndex,noIndex,0u,0u}; // meter history, tile luminance, flags, InspectionStage
    Uint4 occlusionResources{0u,noIndex,noIndex,0u}; // quality, current and previous AO
    Float4 occlusionReprojection;
    Uint4 reflectionDepthHierarchy{noIndex,noIndex,0u,0u}; // 4x4 and 16x16 nearest depth
    Float4 horizonLight, horizonDirection; // radiance and rain, direction and exposure key
    Float4 cloudLayer; // base, thickness and horizontal wind
    Uint4 rayResources{noIndex,noIndex,0u,0u}; // TLAS, materials, query mask, range in metres
    Float4 daylightGrade;
    Uint4 asyncResources{noIndex,0u,noIndex,noIndex}; // particle axes SRV, sprite count, axes UAV, shadow bounds SRV
};
static_assert(sizeof(Instance)==432 && sizeof(Frame)==1280);
static_assert(sizeof(SceneLight)==96);

inline Float4 vector4(V3 v,float w=0.f) { return {v.x,v.y,v.z,w}; }
inline Float4 color4(Color c) { return {c.r,c.g,c.b,c.a}; }
inline Float4 color4(Color c,float a) { return {c.r,c.g,c.b,a}; }
inline V3 matrixRow(const Mat4& m,int n) { return {m.m[n],m.m[n+4],m.m[n+8]}; }
inline V3 matrixColumn(const Mat4& m,int n) { return {m.m[n*4],m.m[n*4+1],m.m[n*4+2]}; }

} // namespace rf::gfx::dx12
