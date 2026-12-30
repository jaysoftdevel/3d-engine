static const float pi = 3.14159265359;
static const uint noImage = 0xffffffffu;

struct Instance {
    column_major float4x4 model;
    column_major float4x4 normalModel;
    float4 albedo, emission;
    float4 surface;             // roughness, metallic, occlusion strength, alpha cutoff
    float4 coating;             // clearcoat, clearcoat roughness, wetness, normal scale
    float4 mapping;             // texture scale, macro variation, diffuse wrap, indirect specular
    float4 movement;            // wind strength, wave strength, water motion, depth bias
    float4 glass;               // IOR, coated reflectance, grazing opacity, interior depth
    float4 detail;              // cells per metre, colour, relief, roughness
    float4 tire;                // radius, compression, dust, puddle mask weight
    float4 optics;              // parallax depth, BRDF anisotropy, thin transmission, scatter radius
    float4 transmission;        // thin material scattering tint
    float4 refinish;             // pigment key, target, substrate and coating
    uint4 images;               // albedo, normal, ORM, emission
    uint4 modes;                // alpha, texture projection, surface kind, bit flags
    uint4 damage;               // first mark, mark count, brittle, surface seed
    column_major float4x4 previousModel;
};
struct LightParameters {
    // shape = inner cosine, packed type, source metric, emitter radius.
    // Metric is the padded near-field distance squared for KHR strips,
    // the squared core radius for inverse-square lights, or -1 for legacy.
    float4 positionRadius, colorIntensity, directionCone, shape;
    float4 emitter;             // emitter half-span, contact shadow reach
    float4 emitterCross;        // perpendicular half-span, fog-scattering fraction
};
struct Mark {
    float4 centerRadius, offsetAbrasion, travel;
};
struct Sprite {
    float4 positionSize, velocityRotation, color, shape;
};
struct FogRegion {
    float4 centerDensity, halfExtentNoise, albedo, emission, velocity;
};
StructuredBuffer<Instance> instances : register(t0);
StructuredBuffer<LightParameters> sceneLights : register(t1);
StructuredBuffer<Mark> marks : register(t2);
StructuredBuffer<Sprite> spriteInstances : register(t3);
StructuredBuffer<uint2> tileRanges : register(t4);
StructuredBuffer<uint> tileLights : register(t5);
StructuredBuffer<FogRegion> fogRegions : register(t6);

cbuffer Frame : register(b0) {
    column_major float4x4 viewProjection;
    column_major float4x4 inverseViewProjection;
    column_major float4x4 sunViewProjection;
    float4 eyeTime;
    float4 skyAmbient;
    float4 groundFog;           // ground color, legacy distance haze
    float4 sunDirection;        // direction, angular radius
    float4 sunColorIntensity;
    float4 atmosphere;          // enabled, storm, cloud coverage, star intensity
    float4 panorama;            // rotation, background mix, lighting mix, panorama max mip
    float4 aerial;              // extinction, reference height, scale height, sky influence
    float4 aerialColor;         // scattering color, inverse view distance
    float4 shadow;              // shadow UV texel, strength, depth per texel, world metres per texel
    float4 rightVector;
    float4 upVector;            // camera up, source pixels per presentation pixel
    float4 outputOptions;       // exposure multiplier, contrast, saturation, temperature
    float4 bloomOptions;        // threshold, strength, vignette, sharpening
    float4 sourceSize;          // width, height, reciprocal width, reciprocal height
    float4 speedOptions;        // radial blur, streaks, stretch, phase
    float4 speedSubject;        // center and radii, top-left display coordinates
    float4 effects;             // speed vignette, ambience enabled, preview mode, bloom quality
    float4 displaySize;         // width, height, reciprocal width, reciprocal height
    float4 windshieldOptions;  // coverage, flow phase, crosswind, air speed
    float4 windshieldUpper, windshieldLower;
    float4 windshieldWiper;    // oscillation phase in cycles, negative when parked
    uint4 resources;            // panorama, shadow map, scene HDR, filtered bloom
    uint4 displayModes;         // tone mapper, FXAA, spatial upscale, sharpening
    uint4 lightGrid;            // columns, rows, pixels per tile, depth slice count
    uint4 sceneFeatures;        // readable depth SRV, contact quality, reflection surface and trace SRVs
    column_major float4x4 previousViewProjection;
    float4 temporalOptions;    // current jitter UV, history weight, camera near plane
    uint4 temporalResources;
    uint4 froxelGrid;           // XY columns, depth slices, integration SRV
    float4 froxelOptions;       // range, logarithmic near scale, region count, urban scattering strength
    uint4 reflectionOptions;   // ray quality, trace width, trace height, previous trace SRV
    float4 reflectionReprojection; // previous jitter UV
    float4 postLens;           // focus depth, circle scale, maximum blur radius, near / far
    float4 postLensRange;      // near depth, tap limit, physical lens flag, reserved
    float4 postMotion;        // shutter fraction, radius in 1080p pixels, tap limit, travel
    column_major float4x4 sunFarViewProjection;
    float4 sunFarShadow;
    uint4 shadowResources;     // far sun SRV, near penumbra, driving budget tier, maximum SSR steps
    uint4 localReflectionResources; // atlas SRV and grid dimensions
    float4 localReflectionGrid;    // world XZ origin, spacing and minimum probe height
    float4 localReflectionHeight;  // encoded height range, horizontal mirror height, mirror enabled
    float4 moonDirectionRadius;
    float4 celestialOptions;      // moon intensity, authored solar disc, star seed
    float4 starBasisX, starBasisY, starBasisZ;
    float4 irradianceOrigin, irradianceInvSpacing;
    uint4 irradianceResources; // atlas SRV, X size, number of planes, Z size
    float4 exposureControls;
    uint4 exposureResources, occlusionResources;
    // exposureResources.w carries InspectionStage (1 wireframe ... 9 full).
    float4 occlusionReprojection;
    uint4 reflectionDepthHierarchy;
    float4 horizonLight, horizonDirection;
    float4 cloudLayer;
    uint4 rayResources; // city TLAS, instance materials, enabled ray masks, range in metres
    float4 daylightGrade;
    uint4 asyncResources; // particle axes SRV, sprite count, axes UAV, shadow bounds SRV
};
cbuffer DrawIndex : register(b1) { uint firstInstance; }; // Bloom blur uses this DWORD for its prefilter SRV.

uint2 lightClusterRange(float2 pixel, float viewDepth) {
    if (lightGrid.w == 0) return 0;
    uint2 tile = min(uint2(max(0.0, pixel)) / lightGrid.z, lightGrid.xy - 1u);
    // Keep this logarithmic slice mapping in sync with lightDepthSlice on the CPU.
    uint slice = min(uint(log2(max(1.0, viewDepth))), lightGrid.w - 1u);
    return tileRanges[(slice * lightGrid.y + tile.y) * lightGrid.x + tile.x];
}

SamplerState materialSampler : register(s0);
SamplerState clampSampler : register(s1);
SamplerComparisonState shadowSampler : register(s2);
SamplerState panoramaSampler : register(s3);
SamplerState linearMaterialSampler : register(s4);
SamplerState aniso2Sampler : register(s5);
SamplerState aniso4Sampler : register(s6);
SamplerState aniso8Sampler : register(s7);

#include "irradiance_atlas.hlsli"

float3 volumeDiffuse(float3 world, float3 normal) {
    if (irradianceResources.x == noImage) return 0.0;
    Texture2D<float4> grid = ResourceDescriptorHeap[irradianceResources.x];
    float3 cell = (world + normal * 2.0 - irradianceOrigin.xyz) * irradianceInvSpacing.xyz;
    float orientation = 0.74 + 0.26 * saturate(1.0 - normal.y);
    return sampleIrradianceAtlas(grid, clampSampler, cell, irradianceResources.yzw, irradianceInvSpacing.w) *
        (irradianceOrigin.w * orientation);
}

float3 normalizeOr(float3 input, float3 fallback) {
    float squareLength = dot(input, input);
    return squareLength > 1e-10 ? input * rsqrt(squareLength) : fallback;
}

float noiseHash(float3 p) {
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.x + p.y) * p.z);
}
float valueNoise(float3 p) {
    float3 cell = floor(p);
    float3 u = frac(p);
    u = u * u * (3.0 - 2.0 * u);
    return lerp(
        lerp(lerp(noiseHash(cell), noiseHash(cell + float3(1, 0, 0)), u.x),
             lerp(noiseHash(cell + float3(0, 1, 0)), noiseHash(cell + float3(1, 1, 0)), u.x), u.y),
        lerp(lerp(noiseHash(cell + float3(0, 0, 1)), noiseHash(cell + float3(1, 0, 1)), u.x),
             lerp(noiseHash(cell + float3(0, 1, 1)), noiseHash(cell + float3(1, 1, 1)), u.x), u.y), u.z);
}

