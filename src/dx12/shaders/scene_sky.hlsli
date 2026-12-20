struct ScreenVertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
ScreenVertex fullscreenVs(uint vertex : SV_VertexID) {
    ScreenVertex output;
    output.uv = float2((vertex << 1) & 2, vertex & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

#define JSD_CELESTIAL_TEXT(...) __VA_ARGS__
#include "celestial_model.inc"
#undef JSD_CELESTIAL_TEXT

[earlydepthstencil]
float4 skyPs(ScreenVertex input) : SV_Target {
    if (effects.y < 0.5) return float4(skyAmbient.rgb, 1.0);
    float4 world = mul(inverseViewProjection, float4(input.uv * float2(2, -2) + float2(-1, 1), 0.03, 1));
    float3 ray = normalizeOr(world.xyz / max(0.0001, world.w) - eyeTime.xyz, float3(0, 1, 0));
    float pixelAngle = max(0.00001, 0.5 * (length(ddx(ray)) + length(ddy(ray))));
    float3 color;
    if (atmosphere.x > 0.5)
        color = skyScattering(ray, sunDirection.xyz, skyAmbient.rgb, starBasisX.w, atmosphere.z);
    else if (celestialOptions.y > 0.5)
        color = skyAmbient.rgb * lerp(0.077, 0.4, smoothstep(-0.2, 0.12, sunDirection.y));
    else {
        float3 zenith = skyAmbient.rgb * float3(0.64, 0.83, 1.19);
        color = lerp(skyAmbient.rgb * 1.45, zenith, pow(saturate(ray.y), 0.52));
        color = lerp(groundFog.rgb, color, smoothstep(-0.15, 0.02, ray.y));
    }
    if (resources.x != noImage && panorama.y > 0) {
        Texture2D<float4> image = ResourceDescriptorHeap[resources.x];
        float2 uv = panoramaUv(ray);
        float2 dx = ddx(uv), dy = ddy(uv);
        dx.x -= round(dx.x);
        dy.x -= round(dy.x);
        float3 imageColor = min(image.SampleGrad(panoramaSampler, uv, dx, dy).rgb, 48.0);
        if (celestialOptions.y > 0.5)
            imageColor /= 1.0 + max(0.0, dot(imageColor, float3(0.2126, 0.7152, 0.0722)) - 0.92);
        color = lerp(color, imageColor, panorama.y);
    }
    float3 glow = horizonRadiance(ray, horizonDirection.xyz, horizonLight.rgb);
    color += glow + solarRadiance(ray, sunDirection.xyz, sunColorIntensity.rgb * sunColorIntensity.a,
        max(0.00025, sunDirection.w), pixelAngle, atmosphere.z);
    if (atmosphere.w > 0.0) {
        float3 starRay = normalizeOr(float3(dot(ray, starBasisX.xyz), dot(ray, starBasisY.xyz),
            dot(ray, starBasisZ.xyz)), ray);
        color += stellarRadiance(starRay, pixelAngle, uint(celestialOptions.z))
            * atmosphere.w * smoothstep(0.035, 0.31, ray.y);
    }
    color = lunarRadiance(color, ray, sunDirection.xyz, moonDirectionRadius.xyz,
        moonDirectionRadius.w, celestialOptions.x, pixelAngle);
    if (atmosphere.x > 0.5)
        color = skyClouds(color, ray, sunDirection.xyz, sunColorIntensity.rgb, glow, moonDirectionRadius.xyz,
            celestialOptions.x, eyeTime, cloudLayer, atmosphere.z, celestialOptions.w, starBasisY.w, pixelAngle);
    if (froxelGrid.x != 0 || (aerial.x > 0.0 && aerial.w > 0.0)) {
        float distanceMetres = rcp(max(aerialColor.w, 0.0001));
        float3 position = eyeTime.xyz + ray * distanceMetres;
        // The sky already includes a long optical path. Match the OpenGL
        // aerial extension while keeping the integrated near mist intact.
        float transmission = froxelGrid.x != 0 ? beyondFroxelTransmission(position, distanceMetres)
                                                : analyticAirTransmission(position, distanceMetres);
        color = lerp(color, aerialRayColor(ray), (1.0 - transmission) * saturate(aerial.w));
        if (froxelGrid.x != 0) {
            float4 nearFog = sampleIntegratedFog(position, distanceMetres);
            color = nearFog.rgb + color * nearFog.a;
        }
    }
    return float4(max(color, 0), 1.0);
}

