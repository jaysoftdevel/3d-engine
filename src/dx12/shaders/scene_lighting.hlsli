#if defined(JSD_DXR)
#include "scene_dxr.hlsli"
#endif

#define JSD_RESPONSE_VECTOR float3
#define JSD_RESPONSE_PAIR float2
#define JSD_RESPONSE_MIX lerp
#define JSD_RESPONSE_TEXT(...) __VA_ARGS__
#include "material_response.inc"
#undef JSD_RESPONSE_TEXT
#undef JSD_RESPONSE_MIX
#undef JSD_RESPONSE_PAIR
#undef JSD_RESPONSE_VECTOR

#include "shadow_bounds.inc"

// Use four gathers for the near cascade. Follow the receiver plane at
// each texel centre, including the two sides of a sloping body panel.
float contactSun(Texture2D<float> depth, float2 texels, float z, float2 gradient, float4 filter,
                 out float blockerTexels) {
    blockerTexels = 0.0;
    float2 start = floor(texels) - 1.0;
    float2 slope = gradient * filter.x;
    float band = 0.003 * filter.z / filter.w;
    uint2 pixel = uint2(floor(texels));
    [branch] if (asyncResources.w != noImage && shadowFootprintFits(pixel.x, pixel.y)) {
        Texture2D<uint> tiles = ResourceDescriptorHeap[asyncResources.w];
        uint bounds = tiles.Load(int3(pixel >> 4u, 0));
        uint result = classifyShadowBounds(bounds, z, abs(slope.x) + abs(slope.y), band);
        // The extra penumbra taps only run at fractional visibility.
        // An exact 0 or 1 here therefore preserves both filtering stages.
        [branch] if (result != 0u) return result == 1u ? 1.0 : 0.0;
    }
    float sum = 0.0, total = 0.0;
    float depthSum = 0.0, blockers = 0.0;
    [unroll] for (int y = 0; y < 4; y += 2) {
        [unroll] for (int x = 0; x < 4; x += 2) {
            float2 origin = start + float2(x, y);
            float4 depths = depth.GatherRed(clampSampler, (origin + 1.0) * filter.x);
            float4 dx = origin.x - texels.x + float4(0, 1, 1, 0);
            float4 dy = origin.y - texels.y + float4(1, 1, 0, 0);
            float4 weights = saturate(1.0 - (dx * dx + dy * dy) / (1.65 * 1.65));
            weights *= weights;
            float4 reference = z + dx * slope.x + dy * slope.y;
            sum += dot(weights, smoothstep(-band, band, depths - reference));
            total += dot(weights, float4(1, 1, 1, 1));
            // The orthographic map is linear. Reuse these same 16 depths
            // to measure blocker distance and soften only separated edges.
            float4 gap = max(0.0, (reference - depths) / filter.z);
            float4 support = smoothstep(0.18, 0.46, gap) / (1.0 + gap * (0.18 * filter.w));
            // Fade out blockers before the 4x4 gather footprint advances.
            support *= 1.0 - smoothstep(1.0, 4.0, dx * dx + dy * dy);
            depthSum += dot(gap, support);
            blockers += dot(support, float4(1, 1, 1, 1));
        }
    }
    blockerTexels = depthSum / max(blockers, 0.18);
    return sum / total;
}

// Opposed pairs retain the contact centroid on long bridge shadows.
// Fixed light-space offsets avoid temporal shimmer at standstill.
float wideSunDisc(Texture2D<float> depth, float2 uv, float z, float2 gradient, float radius) {
    float2 axis = float2(0.92387953, 0.38268343);
    float sum = 0.0, total = 0.0;
    [unroll] for (int tap = 0; tap < 6; ++tap) {
        float t = (float(tap) + 0.5) / 6.0;
        float2 offset = axis * (radius * sqrt(t));
        float dz = dot(offset, gradient);
        float weight = 1.0 - 0.55 * t;
        sum += weight * (depth.SampleCmpLevelZero(shadowSampler, uv + offset, z + dz) +
                         depth.SampleCmpLevelZero(shadowSampler, uv - offset, z - dz));
        total += 2.0 * weight;
        axis = float2(-0.73736888 * axis.x - 0.67549029 * axis.y,
                       0.67549029 * axis.x - 0.73736888 * axis.y);
    }
    return sum / total;
}

float sampleSunShadow(float3 world, float3 normal, float grazing, float4x4 projection,
                       float4 filter, uint descriptor, uint penumbraQuality, out float weight) {
    weight = 0.0;
    if (descriptor == noImage) return 1.0;
    float3 receiver = world + normal * (filter.w * 0.38 * grazing);
    float4 q = mul(projection, float4(receiver, 1));
    float3 clipSpace = q.xyz / max(0.001, q.w);
    float2 uv = clipSpace.xy * float2(0.5, -0.5) + 0.5;
    float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
    if (edge < 2.0 * filter.x || clipSpace.z <= 0.0 || clipSpace.z >= 1.0) return 1.0;
    weight = smoothstep(2.0 * filter.x, 0.065, edge) *
        smoothstep(0.0, 0.045, min(clipSpace.z, 1.0 - clipSpace.z));
    Texture2D<float> depth = ResourceDescriptorHeap[descriptor];
    // Gather comparisons follow the plane at each texel, so they need
    // less separation than the coarse bilinear cascade.
    float bias = penumbraQuality >= 3u ? 0.23 + grazing * 0.77 : 0.65 + grazing * 1.35;
    float z = clipSpace.z - max(0.000025, filter.z * bias);
    float2 texels = uv / filter.x - 0.5;
    // At low sun angles the road itself can cross a constant comparison depth
    // within the kernel. Follow its geometric plane, including the flipped V
    // coordinate, without taking any extra depth samples.
    float2 plane = mul((float3x3)projection, normal).xy * float2(0.5, -0.5);
    float2 slope = plane * (filter.w / (filter.x * max(0.08, 1.0 - grazing)));
    float2 gradient = clamp(slope, -10.0, 10.0) * (filter.z / filter.x);
    float lit, blockerTexels = 0.0;
    [branch] if (penumbraQuality >= 3u) {
        lit = contactSun(depth, texels, z, gradient, filter, blockerTexels);
    } else {
        // Pair the weights of the 3x3 filter into four bilinear comparisons.
        float2 part = frac(texels);
        float2 weight0 = 2.0 - part, weight1 = 1.0 + part;
        float2 base = floor(texels) + 0.5;
        float2 uv0 = (base - 1.0 + rcp(weight0)) * filter.x;
        float2 uv1 = (base + 1.0 + part / weight1) * filter.x;
        float2 dz0 = (uv0 - uv) * gradient, dz1 = (uv1 - uv) * gradient;
        lit = depth.SampleCmpLevelZero(shadowSampler, uv0, z + dz0.x + dz0.y) * (weight0.x * weight0.y) +
            depth.SampleCmpLevelZero(shadowSampler, float2(uv1.x, uv0.y), z + dz1.x + dz0.y) * (weight1.x * weight0.y) +
            depth.SampleCmpLevelZero(shadowSampler, float2(uv0.x, uv1.y), z + dz0.x + dz1.y) * (weight0.x * weight1.y) +
            depth.SampleCmpLevelZero(shadowSampler, uv1, z + dz1.x + dz1.y) * (weight1.x * weight1.y);
        lit *= 1.0 / 9.0;
    }
    // A tyre touching asphalt has no optical penumbra. A distant deck
    // casts a broader one determined by its actual separation from the road.
    float width = blockerTexels * tan(sunDirection.w);
    [branch] if (penumbraQuality >= 3u && width > 0.30 && lit > 0.002 && lit < 0.998) {
        float radius = min(penumbraQuality >= 4u ? 4.0 : 3.0, sqrt(1.0 + width * width));
        float border = smoothstep(radius + 0.5, radius + 1.5, edge / filter.x);
        float coverage = smoothstep(0.002, 0.08, min(lit, 1.0 - lit));
        float blend = smoothstep(0.30, 1.78, width) * coverage * border;
        lit = lerp(lit, wideSunDisc(depth, uv, z, gradient, radius * filter.x), blend);
    }
    return lerp(1.0, lit, filter.y);
}

float sunVisibility(float3 world, float3 normal, out float nearWeight) {
    nearWeight = 0.0;
    if (resources.y == noImage && shadowResources.x == noImage) return 1.0;
    float grazing = 1.0 - saturate(dot(normal, sunDirection.xyz));
    float farWeight;
    float nearby = sampleSunShadow(world, normal, grazing, sunViewProjection, shadow, resources.y, shadowResources.y, nearWeight);
    // Sample both maps only where the near projection blends into the far one.
    [branch] if (nearWeight >= 1.0) return nearby;
    float distant = sampleSunShadow(world, normal, grazing, sunFarViewProjection, sunFarShadow,
        shadowResources.x, 0u, farWeight);
    return lerp(lerp(1.0, distant, farWeight), nearby, nearWeight);
}

float sunVisibility(float3 world, float3 normal) {
    float unused;
    return sunVisibility(world, normal, unused);
}

// Short, view-space rays against this frame's immutable reversed depth.
// Thickness and edge fades reject silhouette crossings without a temporal history.
float screenContactVisibility(float3 world, float3 normal, float3 ray, float reach, float cameraDistance) {
    if (sceneFeatures.x == noImage || sceneFeatures.y == 0 || reach < 0.08 || dot(normal, ray) < 0.035)
        return 1.0;
    float close = shadowResources.z >= 2u ? 1.0 - smoothstep(11.0, 22.0, cameraDistance) :
        1.0 - smoothstep(14.0, 28.0, cameraDistance);
    if (close == 0.0) return 1.0;
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    float3 start = world + normal * 0.022;
    // Factor the projected segment once per receiver and light. Its start
    // and direction remain invariant over all the depth samples.
    float4 origin = mul(viewProjection, float4(start, 1));
    float4 slope = mul(viewProjection, float4(ray, 0));
    uint steps = sceneFeatures.y >= 4 ? 8u : 6u;
    if (shadowResources.z != 0u) steps = shadowResources.z == 1u ? 6u : 4u;
    // Stop at the first depth crossing. A later exit from the object's
    // silhouette is not another surface facing the same light. Interpolate
    // travel inside the crossing interval instead of stamping a dark copy
    // of the silhouette at each sample distance.
    float lastT = 0.0, lastGap = 0.0;
    [loop] for (uint i = 1; i <= steps; ++i) {
        float fraction = i / float(steps);
        float t = reach * fraction * (0.65 + 0.35 * fraction);
        float4 clip = origin + slope * t;
        if (clip.w <= 0.002) break;
        float3 ndc = clip.xyz / clip.w;
        float2 uv = ndc.xy * float2(0.5, -0.5) + 0.5;
        float border = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
        if (border <= 0.0) break;
        float blockerDepth = depth.Load(int3(int2(uv * sourceSize.xy), 0));
        if (blockerDepth <= 0.0) break;
        float4 blocker = mul(inverseViewProjection, float4(ndc.xy, blockerDepth, 1));
        float gap = clip.w - rcp(max(0.00001, blocker.w));
        if (gap <= 0.021) { lastT = t; lastGap = gap; continue; }
        float thickness = 0.080 + 0.08 * t + min(0.060, 0.80 * (t - lastT));
        // A foreground depth discontinuity hides the rest of the ray.
        // Leave such occlusion to the light's shadow map.
        if (gap >= 1.75 * thickness) break;
        float crossing = lerp(lastT, t, saturate((0.021 - lastGap) / max(0.0001, gap - lastGap)));
        // The bias is already included in crossing. Ramping opacity
        // from that bias at each tap would leave bright lines between taps.
        float hit = 1.0 - smoothstep(thickness, 1.75 * thickness, gap);
        float support = 1.0 - smoothstep(0.04, 1.0, crossing / reach);
        return 1.0 - contactOpacityLimit * hit * support * smoothstep(0.002, 0.027, border) * close;
    }
    return 1.0;
}

float sunContactVisibility(float3 world, float3 normal) {
    return screenContactVisibility(world, normal, sunDirection.xyz, 0.48, length(eyeTime.xyz - world));
}

float localContactVisibility(float3 world, float3 normal, float3 direction, float distanceMetres, float reach) {
    return screenContactVisibility(world, normal, direction, min(distanceMetres * 0.75, reach), length(eyeTime.xyz - world));
}

// Find the near point of the emitter to the reflected ray. Finite width gives
// hood and glass highlights the shape of the fixture instead of a round spot.
float3 lightEmitterVector(LightParameters light, float3 offset, float3 ray) {
    float3 span = light.emitter.xyz;
    float3 crossSpan = light.emitterCross.xyz;
    float spanSquared = dot(span, span);
    if (spanSquared < 1e-6) return offset;
    float crossSquared = dot(crossSpan, crossSpan);
    if (crossSquared >= 1e-6) {
        float3 plane = cross(span, crossSpan);
        float denominator = dot(plane, ray);
        if (abs(denominator) > length(plane) * 0.02) {
            float distanceMetres = dot(plane, offset) / denominator;
            if (distanceMetres > 0) {
                float3 displacement = ray * distanceMetres - offset;
                return offset + span * clamp(dot(displacement, span) / spanSquared, -1.0, 1.0) +
                    crossSpan * clamp(dot(displacement, crossSpan) / crossSquared, -1.0, 1.0);
            }
        }
    }
    float along = dot(span, ray);
    float t = (along * max(dot(offset, ray), 0.0) - dot(span, offset)) / max(spanSquared - along * along, 1e-6);
    return offset + span * clamp(t, -1.0, 1.0);
}

float3 fresnel(float3 f0, float cosine) {
    return f0 + (1.0 - f0) * pow(1.0 - saturate(cosine), 5.0);
}

float filteredDistribution(float normalHalf, float squaredAlpha) {
    float cosineSquared = normalHalf * normalHalf;
    float denominator = (1.0 - cosineSquared) + cosineSquared * squaredAlpha;
    // Roll off unresolved peaks without reversing the response as roughness changes.
    return squaredAlpha / max(1e-12, pi * denominator * denominator + 0.021 * squaredAlpha);
}

float2 panoramaUv(float3 direction) {
    float s, c;
    sincos(panorama.x, s, c);
    direction.xz = float2(direction.x * c - direction.z * s, direction.x * s + direction.z * c);
    return float2(frac(atan2(direction.z, direction.x) / (2.0 * pi) + 0.5),
        0.5 - asin(clamp(direction.y, -1.0, 1.0)) / pi);
}

struct ReflectionRay {
    float3 direction;
    float2 uv;
};

ReflectionRay reflectionRay(float3 direction) {
    ReflectionRay ray;
    ray.direction = direction;
    ray.uv = resources.x != noImage && panorama.z > 0.0 ? panoramaUv(direction) : float2(0, 0);
    return ray;
}

float3 environmentReflection(ReflectionRay ray, float rough) {
    // The D3D path scales panorama and sky together at the receiver.
    float3 color = reflectedHemisphere(ray.direction, rough, sunDirection.xyz, sunColorIntensity.rgb,
        sunColorIntensity.a, groundFog.rgb, skyAmbient.rgb) * 1.51 +
        horizonRadiance(ray.direction, horizonDirection.xyz, horizonLight.rgb) * 0.82;
    if (resources.x != noImage && panorama.z > 0) {
        Texture2D<float4> image = ResourceDescriptorHeap[resources.x];
        float3 reflected = image.SampleLevel(panoramaSampler, ray.uv, rough * panorama.w).rgb;
        color = lerp(color, min(reflected, 48.0), panorama.z);
    }
    return color;
}

static const float minimumAirDensityLog = -12.0;
static const float maximumAirDensityLog = 1.3;

float relativeAirDensity(float logDensity) {
    return exp(clamp(logDensity, minimumAirDensityLog, maximumAirDensityLog));
}

float meanAirDensity(float startLog, float endLog, float startDensity, float endDensity) {
    float lower = min(startLog, endLog);
    float upper = max(startLog, endLog);
    float span = upper - lower;
    if (span == 0.0) return startDensity;

    // Integrate the exponential between the caps and the constant density outside them.
    float below = max(0.0, min(upper, minimumAirDensityLog) - lower);
    float above = max(0.0, upper - max(lower, maximumAirDensityLog));
    float inside = max(0.0, span - below - above);
    // The local trapezoid avoids subtracting two nearly equal exponentials.
    float exponentialIntegral = inside < 0.02 ? 0.5 * (startDensity + endDensity) * inside :
        abs(endDensity - startDensity);
    float integral = exponentialIntegral +
        below * exp(minimumAirDensityLog) + above * exp(maximumAirDensityLog);
    return integral / span;
}

float heightFogTransmission(float startHeight, float endHeight, float distanceMetres) {
    float inverseHeightScale = rcp(max(1.0, aerial.z));
    float startLog = (aerial.y - startHeight) * inverseHeightScale;
    float endLog = (aerial.y - endHeight) * inverseHeightScale;
    float density = meanAirDensity(startLog, endLog, relativeAirDensity(startLog), relativeAirDensity(endLog));
    return exp(-distanceMetres * aerial.x * density);
}

float analyticAirTransmission(float3 position, float distanceMetres) {
    [branch] if (aerial.x <= 0.0) {
        float visibility = 1.0 - 0.55 * saturate(atmosphere.y);
        float distantHaze = smoothstep(0.35, visibility, distanceMetres * aerialColor.w);
        return 1.0 - saturate(groundFog.w) * distantHaze;
    }
    return heightFogTransmission(eyeTime.y, position.y, distanceMetres);
}

float3 aerialFogColor() {
    float3 fogColor = lerp(aerialColor.rgb, skyAmbient.rgb, saturate(aerial.w));
    // At night the airlight is illuminated by the ambient sky, giving clear distance separation.
    float daylight = smoothstep(-0.14, 0.24, sunDirection.y);
    float nightLight = saturate(0.13 + dot(skyAmbient.rgb, float3(0.2126, 0.7152, 0.0722)));
    fogColor *= lerp(1.0, lerp(nightLight, 1.0, daylight), atmosphere.x);
    return fogColor;
}

float3 aerialRayColor(float3 direction) {
    float3 tint = aerialFogColor();
    [branch] if (atmosphere.x > 0.0 && aerial.x > 0.0) {
        float horizon = 1.0 - smoothstep(0.015, 0.32, abs(direction.y));
        float twilight = 1.0 - smoothstep(0.09, 0.40, sunDirection.y);
        float mu = clamp(dot(direction, sunDirection.xyz), -1.0, 1.0);
        float forwardLight = rcp(1.0 + 11.0 * (1.0 - mu));
        // The sea-level aerosol veil is warmer than the upper skyline.
        // Only direct sunlight drives the forward-scattering shoulder.
        tint *= lerp(float3(0.68, 0.80, 0.97), float3(0.97, 0.97, 1.00), horizon);
        float solarScatter = 0.055 + forwardLight * (0.37 + 0.24 * horizon + 0.13 * twilight);
        tint += sunColorIntensity.rgb * solarScatter * min(0.53, sunColorIntensity.a * 0.107);
    }
    return tint;
}

float4 sampleIntegratedFog(float3 position, float distanceMetres) {
    float4 clipPosition = mul(viewProjection, float4(position, 1));
    float2 uv = clipPosition.xy * float2(0.5, -0.5) / max(0.0001, clipPosition.w) + 0.5 - temporalOptions.xy;
    float scaledDistance = min(distanceMetres, froxelOptions.x) / froxelOptions.y;
    float slice = saturate(log2(1.0 + scaledDistance) / log2(1.0 + froxelOptions.x / froxelOptions.y));
    float z = (slice * (froxelGrid.z - 1) + 0.5) / froxelGrid.z;
    Texture3D<float4> integrated = ResourceDescriptorHeap[froxelGrid.w];
    return integrated.SampleLevel(clampSampler, float3(uv, z), 0);
}

float beyondFroxelTransmission(float3 position, float distanceMetres) {
    if (distanceMetres <= froxelOptions.x) return 1.0;
    float3 end = lerp(eyeTime.xyz, position, froxelOptions.x / distanceMetres);
    if (aerial.x > 0.0)
        return heightFogTransmission(end.y, position.y, distanceMetres - froxelOptions.x);
    return saturate(analyticAirTransmission(position, distanceMetres) /
        max(0.0001, analyticAirTransmission(end, froxelOptions.x)));
}

float airTransmission(float3 position, float distanceMetres) {
    if (froxelGrid.x == 0) return analyticAirTransmission(position, distanceMetres);
    return sampleIntegratedFog(position, distanceMetres).a * beyondFroxelTransmission(position, distanceMetres);
}

float3 applyFog(float3 color, float3 position, float distanceMetres) {
    float3 direction = (position - eyeTime.xyz) / max(0.001, distanceMetres);
    if (froxelGrid.x == 0)
        return lerp(aerialRayColor(direction), color, analyticAirTransmission(position, distanceMetres));
    float4 integrated = sampleIntegratedFog(position, distanceMetres);
    float3 farFog = lerp(aerialRayColor(direction), color, beyondFroxelTransmission(position, distanceMetres));
    return integrated.rgb + farFog * integrated.a;
}

