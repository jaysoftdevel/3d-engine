#define JSD_REACH_TEXT(...) __VA_ARGS__
#include "reflection_reach.inc"
#undef JSD_REACH_TEXT

float3 reflectionNormal(uint packed) {
    float2 oct = float2(packed & 4095u, (packed >> 12) & 4095u) * (2.0 / 4095.0) - 1.0;
    float3 normal = float3(oct, 1.0 - abs(oct.x) - abs(oct.y));
    normal.xy -= (step(0.0, oct) * 2.0 - 1.0) * max(0.0, -normal.z);
    return normalizeOr(normal, float3(0, 1, 0));
}

float3 reflectionResponse(uint packed) {
    return float3(packed & 1023u, (packed >> 10) & 1023u, (packed >> 20) & 1023u) / 1023.0;
}

float reflectionDepthMetres(float depth) {
    return rcp(max(0.00001, inverseViewProjection[3][2] * depth + inverseViewProjection[3][3]));
}

int2 reflectionTexel(float2 uv) {
    return clamp(int2(uv * sourceSize.xy), 0, int2(sourceSize.xy) - 1);
}

float reflectionBorder(float2 uv) {
    return min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
}

float2 projectReflection(float4 clip) {
    return clip.xy / max(0.00001, clip.w) * float2(0.5, -0.5) + 0.5;
}

float reduceReflectionDepthPs(ScreenVertex input) : SV_Target {
    Texture2D<float> depths = ResourceDescriptorHeap[reflectionDepthHierarchy.z];
    uint width, height;
    depths.GetDimensions(width, height);
    int2 base = int2(input.position.xy) * 4;
    int2 last = int2(width, height) - 1;
    float nearest = 0.0;
    [unroll] for (int y = 0; y < 4; ++y)
        [unroll] for (int x = 0; x < 4; ++x)
            nearest = max(nearest, depths.Load(int3(min(base + int2(x, y), last), 0)));
    return nearest;
}

bool clearReflectionInterval(uint descriptor, int shift, int2 a, int2 b, float farthest) {
    int2 cell = a >> shift;
    if (any(cell != (b >> shift))) return false;
    Texture2D<float> nearest = ResourceDescriptorHeap[descriptor];
    return farthest > nearest.Load(int3(cell, 0)) + 0.000001;
}

// Screen-space intersection with the opaque depth buffer. Rays are fixed to
// the receiver in world space so they remain stable when animation stops.
float4 traceScreenReflection(Texture2D<float> depth, Texture2D<uint2> material, float3 world,
                             float3 normal, float3 ray, float receiverDepth, float roughness, float reach, float film) {
    // Sample the base of vertical objects meeting smooth, wet pavement.
    // Only the near horizontal receiver gets the reduced self-hit bias.
    float closeFilm = film * (1.0 - smoothstep(8.0, 18.0, receiverDepth));
    float bias = lerp(0.039, max(0.005, receiverDepth * 0.0011), closeFilm);
    float4 origin = mul(viewProjection, float4(world + normal * bias, 1.0));
    float4 slope = mul(viewProjection, float4(ray, 0.0));
    const uint fullSteps = reflectionOptions.x >= 4 ? 44u :
        reflectionOptions.x >= 3 ? 32u : reflectionOptions.x >= 2 ? 24u : 18u;
    const uint stepCount = shadowResources.w != 0u ? min(shadowResources.w, fullSteps) : fullSteps;
    // Keep fine near intersections on the car, then let probes and ray
    // queries take over where the shortened screen-space trace leaves view.
    const float growth = shadowResources.z >= 2u ? 0.0105 : 0.0076;
    const float maxTravel = lerp(90.0, 38.0, roughness) * reach;
    const float firstStep = max(0.065, receiverDepth * 0.003);
    float travel = 0.0;
    float priorGap = -0.01;
    float priorDepth = 0.0;
    float4 bestHit = 0.0;
    uint brackets = 0;
    [loop] for (uint i = 0; i < stepCount; ++i) {
        float stepLength = firstStep + min(3.2, float(i * i) * growth);
        // The third sample returns to the original travel and ray budget.
        if (i == 0u) stepLength -= firstStep * 0.69 * closeFilm;
        if (i == 2u) stepLength += firstStep * 0.69 * closeFilm;
        float previousTravel = travel;
        travel += stepLength;
        float4 clip = origin + slope * travel;
        if (clip.w < 0.08 || travel > maxTravel) break;
        float2 uv = projectReflection(clip);
        if (reflectionBorder(uv) <= 0.001) break;
        [branch] if (i > 1u && reflectionDepthHierarchy.x != noImage && i % 3u == 0u) {
            // Perspective coordinates are monotonic within a ray interval.
            // Matching tile endpoints and the nearest reversed-Z sample
            // conservatively bound every possible blocker inside the tile.
            float fartherTravel = min(maxTravel, travel + min(7.5, stepLength * 2.45));
            float4 farther = origin + slope * fartherTravel;
            float2 fartherUv = projectReflection(farther);
            if (farther.w > 0.08 && reflectionBorder(fartherUv) > 0.001) {
                int2 a = reflectionTexel(uv), b = reflectionTexel(fartherUv);
                float farthest = min(clip.z / clip.w, farther.z / farther.w);
                if (clearReflectionInterval(reflectionDepthHierarchy.y, 4, a, b, farthest) ||
                    clearReflectionInterval(reflectionDepthHierarchy.x, 2, a, b, farthest)) {
                    travel = fartherTravel;
                    priorGap = -0.01;
                    priorDepth = 0.0;
                    i += 2u;
                    continue;
                }
            }
        }
        float sampleDepth = depth.Load(int3(reflectionTexel(uv), 0));
        if (sampleDepth <= 0.0) {
            priorGap = -0.01;
            priorDepth = 0.0;
            continue;
        }
        float surfaceDepth = reflectionDepthMetres(sampleDepth);
        float gap = clip.w - surfaceDepth;
        float thickness = 0.058 + 0.0065 * travel + receiverDepth * 0.002;
        if (i > 0 && gap > 0.0 && gap < thickness + stepLength && priorGap <= 0.0) {
            float nearStep = previousTravel;
            float farStep = travel;
            float frontDepth = priorDepth;
            // The far endpoint is always a sampled blocker. Carry its depth
            // through bisection instead of fetching the same texel again.
            float hitMetres = surfaceDepth;
            [unroll] for (uint refine = 0; refine < 4; ++refine) {
                float middle = (nearStep + farStep) * 0.5;
                float4 midpoint = origin + slope * middle;
                float deviceDepth = depth.Load(int3(reflectionTexel(projectReflection(midpoint)), 0));
                float middleDepth = deviceDepth > 0.0 ? reflectionDepthMetres(deviceDepth) : 0.0;
                if (middleDepth > 0.0 && midpoint.w > middleDepth) {
                    farStep = middle;
                    hitMetres = middleDepth;
                }
                else {
                    nearStep = middle;
                    frontDepth = middleDepth;
                }
            }
            float4 candidate = origin + slope * farStep;
            float2 hitUv = projectReflection(candidate);
            int2 hitTexel = reflectionTexel(hitUv);
            uint packedNormal = material.Load(int3(hitTexel, 0)).x;
            if (packedNormal != 0u) {
                float gapBehind = candidate.w - hitMetres;
                float hitError = abs(gapBehind);
                // A depth jump can appear to cross the ray even though the geometry never did.
                // Let the baked city and sky retain most of the reflection at these silhouettes.
                float continuity = frontDepth > 0.0 ?
                    1.0 - smoothstep(thickness * 1.5, thickness * 4.0, abs(hitMetres - frontDepth)) : 0.0;
                float3 hitNormal = reflectionNormal(packedNormal);
                float confidence = smoothstep(0.008, 0.123, reflectionBorder(hitUv)) *
                    (1.0 - smoothstep(thickness * 0.5, thickness * 1.45, hitError)) *
                    smoothstep(0.035, 0.31, dot(hitNormal, -ray)) *
                    lerp(smoothstep(0.18, 0.52, farStep), smoothstep(0.016, 0.095, farStep), closeFilm) *
                    (1.0 - smoothstep(maxTravel * 0.75, maxTravel, farStep)) * lerp(0.20, 1.0, continuity);
                if (confidence > bestHit.w) {
                    float gapAhead = frontDepth - (origin.w + slope.w * nearStep);
                    float t = reflectionRootFraction(gapBehind, gapAhead, continuity);
                    float root = lerp(farStep, nearStep, t);
                    bestHit = float4(projectReflection(origin + slope * root), root, confidence);
                }
                if (confidence >= 0.55) return bestHit;
            }
            if (++brackets >= 3) break;
        }
        priorGap = gap;
        priorDepth = surfaceDepth;
    }
    return bestHit;
}

float reflectionLuminance(float3 color) { return dot(color, float3(0.2126, 0.7152, 0.0722)); }

float3 boundedReflection(float3 color, float luminanceLimit) {
    return color * min(1.0, luminanceLimit / max(0.001, reflectionLuminance(color)));
}

float3 sampleReflectedRadiance(Texture2D<float4> scene, Texture2D<float> depth, float2 uv,
                               float travel, float roughness, float film) {
    int2 hit = reflectionTexel(uv);
    float3 color = boundedReflection(scene.Load(int3(hit, 0)).rgb, 32.0);
    float centerLuminance = reflectionLuminance(color);
    float hitDepth = reflectionDepthMetres(depth.Load(int3(hit, 0)));
    float pixelRadius = clamp(travel * roughness * roughness * (sourceSize.y * 0.077) / max(1.0, hitDepth), 0.0, 8.0);
    float2 pixel = uv * sourceSize.xy - 0.5;
    int2 base = int2(floor(pixel));
    float2 fraction = frac(pixel);
    float3 sum = 0.0;
    float divisor = 0.0;
    float reach = max(0.13, hitDepth * lerp(0.014, 0.035, roughness));
    // Keep a bilinear core at every radius. Selecting just the centre
    // texel at one pixel used to make moving point lights scintillate.
    [unroll] for (uint i = 0; i < 4; ++i) {
        int2 corner = int2(i & 1u, i >> 1u);
        float2 bilinear = lerp(1.0 - fraction, fraction, float2(corner));
        int2 texel = clamp(base + corner, 0, int2(sourceSize.xy) - 1);
        float neighbor = depth.Load(int3(texel, 0));
        float distanceGap = abs(reflectionDepthMetres(neighbor) - hitDepth);
        float weight = neighbor > 0.0 ? 1.0 - smoothstep(reach * 0.31, reach, distanceGap) : 0.0;
        weight *= bilinear.x * bilinear.y;
        float3 radiance = boundedReflection(scene.Load(int3(texel, 0)).rgb, 32.0);
        sum += radiance * weight;
        divisor += weight;
    }
    // Integrate an elliptical footprint around this core. Water stretches
    // reflections along projected world up, even as the driving camera rolls.
    // Reject samples across a building or vehicle silhouette.
    [branch] if (pixelRadius > 0.55) {
        float2 axis = mul(viewProjection, float4(0,1,0,0)).xy * float2(1,-1) * sourceSize.xy;
        axis *= rsqrt(max(1.0, dot(axis,axis)));
        float2 along = axis * pixelRadius * (1.0 + film * 0.72);
        float2 across = float2(axis.y,-axis.x) * pixelRadius * (1.0 - film * 0.40);
        float support = 0.66 * smoothstep(0.55, 1.90, pixelRadius);
        float limit = min(32.0, lerp(18.0,5.0,roughness) + 2.2 * centerLuminance);
        [unroll] for (uint j=0; j<4; ++j) {
            float2 offset = (j < 2 ? along : across) * ((j & 1u) == 0u ? -1.0 : 1.0);
            float2 at = uv + offset * sourceSize.zw;
            float neighbor = depth.Load(int3(reflectionTexel(at),0));
            float gap = abs(reflectionDepthMetres(neighbor) - hitDepth);
            float weight = neighbor > 0.0 ? support * (1.0 - smoothstep(reach*0.31,reach,gap)) : 0.0;
            float3 radiance = boundedReflection(scene.SampleLevel(clampSampler,at,0.0).rgb,limit);
            sum += weight * radiance;
            divisor += weight;
        }
    }
    return sum / max(0.25, divisor);
}

// Two prefiltered lobes and their window-emission channels are packed into a tile.
// Constants match reflection_bake in reflection_atlas.hpp. Each lobe has its own wrapped gutter.
static const int2 probeTileSize = int2(34, 73);
static const int2 probeAngularSize = int2(32, 16);
static const int probeLayerHeight = 18;

float4 sampleCityProbe(Texture2D<float4> atlas, int2 cell, float2 inverseAtlas,
                       float3 position, float3 direction, float filter, float night) {
    int2 entry = cell * probeTileSize;
    float4 metadata = atlas.Load(int3(entry + int2(0, probeTileSize.y - 1), 0));
    if (metadata.a < 0.5) return 0.0;
    float heightLow = atlas.Load(int3(entry + int2(1, probeTileSize.y - 1), 0)).r;
    float codedHeight = (round(metadata.b * 255.0) * 256.0 + round(heightLow * 255.0)) / 65535.0;
    float height = localReflectionGrid.w + codedHeight * localReflectionHeight.x;
    float2 center = localReflectionGrid.xy + (float2(cell) + metadata.rg) * localReflectionGrid.z;
    float3 relative = position - float3(center.x, height, center.y);
    float horizontal = localReflectionGrid.z * 1.39;
    float vertical = max(37.0, localReflectionGrid.z * 0.83);
    float3 extent = float3(horizontal, vertical, horizontal);
    if (any(abs(relative) >= extent)) return 0.0;

    // Redirect the ray from the receiver to its exit from the probe volume,
    // then look up that point from the static bake position.
    float3 raySign = step(0.0, direction) * 2.0 - 1.0;
    float3 exit = (extent * raySign - relative) * raySign / max(abs(direction), 0.00001);
    direction = normalizeOr(relative + direction * min(exit.x, min(exit.y, exit.z)), direction);
    float2 angular = float2(frac(atan2(direction.z, direction.x) / (2.0 * pi) + 0.5),
        0.5 - asin(clamp(direction.y, -1.0, 1.0)) / pi);
    float2 uv = (float2(entry) + 1.0 + angular * float2(probeAngularSize)) * inverseAtlas;
    float2 layer = float2(0.0, float(probeLayerHeight) * inverseAtlas.y);
    float4 surface;
    [branch] if (filter <= 0.001) surface = atlas.SampleLevel(clampSampler, uv, 0.0);
    else if (filter >= 0.999) surface = atlas.SampleLevel(clampSampler, uv + layer, 0.0);
    else surface = lerp(atlas.SampleLevel(clampSampler, uv, 0.0),
        atlas.SampleLevel(clampSampler, uv + layer, 0.0), filter);
    if (surface.a <= 0.001) return 0.0;

    float3 lighting = skyAmbient.rgb * (0.17 + skyAmbient.a * 0.68) +
        sunColorIntensity.rgb * min(sunColorIntensity.a * 0.23, 0.63);
    surface.rgb *= lighting;
    [branch] if (night > 0.01) {
        float2 glowUv = uv + layer * 2.0;
        float3 glow;
        [branch] if (filter <= 0.001) glow = atlas.SampleLevel(clampSampler, glowUv, 0.0).rgb;
        else if (filter >= 0.999) glow = atlas.SampleLevel(clampSampler, glowUv + layer, 0.0).rgb;
        else glow = lerp(atlas.SampleLevel(clampSampler, glowUv, 0.0).rgb,
            atlas.SampleLevel(clampSampler, glowUv + layer, 0.0).rgb, filter);
        surface.rgb += glow * night * 1.28;
    }
    float horizontalCoverage = 1.0 - smoothstep(horizontal * 0.85, horizontal, max(abs(relative.x), abs(relative.z)));
    float verticalCoverage = 1.0 - smoothstep(vertical * 0.63, vertical, abs(relative.y));
    return surface * (horizontalCoverage * verticalCoverage);
}

float4 cityReflection(float3 position, float3 direction, float roughness) {
    int2 size = int2(localReflectionResources.yz);
    float2 grid = (position.xz - localReflectionGrid.xy) / localReflectionGrid.z - 0.5;
    if (any(grid < -1.0) || any(grid >= float2(size))) return 0.0;
    Texture2D<float4> atlas = ResourceDescriptorHeap[localReflectionResources.x];
    float2 inverseAtlas = rcp(float2(size * probeTileSize));
    int2 first = int2(floor(grid));
    float2 blend = frac(grid);
    float filter = smoothstep(0.12, 0.46, roughness);
    float night = 1.0 - smoothstep(-0.15, 0.10, sunDirection.y);
    // Interpolate across the two triangles of a grid cell. This uses at most three
    // projections per receiver and agrees along cell edges.
    bool upper = blend.x + blend.y > 1.0;
    const int2 cells[3] = {first + (upper ? int2(1, 1) : int2(0, 0)), first + int2(1, 0), first + int2(0, 1)};
    float3 weights = upper ? float3(blend.x + blend.y - 1.0, 1.0 - blend.y, 1.0 - blend.x) :
        float3(1.0 - blend.x - blend.y, blend.x, blend.y);
    float4 total = 0.0;
    [unroll] for (int i = 0; i < 3; ++i) {
        int2 cell = cells[i];
        [branch] if (weights[i] > 0.0 && all(cell >= 0) && all(cell < size))
            total += weights[i] * sampleCityProbe(atlas, cell, inverseAtlas, position, direction, filter, night);
    }
    return total;
}

#if defined(JSD_DXR)
// Premultiplied like the probe atlas. The reflected leg uses the actual hit
// height for haze and window lighting, including geometry outside the view.
float4 traceCityReflection(float3 world, float3 normal, float3 direction, float roughness, float receiverDepth) {
    [branch] if (rayResources.x == noImage || rayResources.y == noImage || rayResources.w == 0u ||
        (rayResources.z & cityReflectionMask) == 0u || roughness >= 0.48) return 0.0;
    float3 origin = world + normal * 0.045;
    float pixelSlope = rcp(max(1.0, float(reflectionOptions.z)));
    float coneSlope = 0.14 * roughness * roughness + pixelSlope;
    float minimumWidth = max(0.012, receiverDepth * pixelSlope);
    CityRayHit hit = traceCity(origin, direction, cityReflectionMask, coneSlope, minimumWidth);
    [branch] if (hit.coverage <= 0.0) return 0.0;
    StructuredBuffer<CityRayMaterial> materials = ResourceDescriptorHeap[rayResources.y];
    CityRayMaterial surface = materials[hit.id];
    float3 position = origin + direction * hit.travel;
    float3 ambient = lerp(groundFog.rgb, skyAmbient.rgb, hit.normal.y * 0.5 + 0.5) * skyAmbient.a;
    float3 light = ambient + volumeDiffuse(position, hit.normal);
    float cosine = saturate(dot(hit.normal, sunDirection.xyz));
    [branch] if (cosine > 0.0 && sunColorIntensity.a > 0.005)
        light += sunColorIntensity.rgb * (sunColorIntensity.a * cosine *
            sunVisibility(position, hit.normal) / pi);
    float3 radiance = surface.base.rgb * light;
    float blur = minimumWidth + hit.travel * coneSlope;
    float glazing = surface.emission.a * saturate(1.0 - abs(hit.normal.y));
    float incidence = saturate(dot(hit.normal, -direction));
    float grazing = pow(1.0 - incidence, 5.0);
    float specular = glazing * lerp(0.07, 0.84, grazing) * (1.0 - saturate(surface.base.a));
    float sky = saturate(0.5 + 0.5 * reflect(direction, hit.normal).y);
    radiance = lerp(radiance, lerp(groundFog.rgb, skyAmbient.rgb, sky), specular);

    float night = 1.0 - smoothstep(-0.15, 0.10, sunDirection.y);
    [branch] if (night > 0.0) {
        // Match the atlas's floor pitch and mean output. Resolve extra window
        // divisions only while their projected spacing exceeds the ray cone.
        float centerHeight = position.y - hit.localHeight;
        float floors = cos(1.79 * hit.localHeight + 0.11 * centerHeight);
        float along = dot(position.xz, float2(hit.normal.z, -hit.normal.x));
        float bays = cos(along * 2.94);
        float strips = 0.81 + 0.36 * floors * (1.0 - smoothstep(0.19, 1.61, blur));
        strips *= 1.0 + 0.40 * bays * (1.0 - smoothstep(0.12, 0.96, blur));
        radiance += (surface.emission.rgb + float3(0.64, 0.46, 0.31) * (glazing * strips)) * (night * 1.28);
    }
    if (aerial.x > 0.0)
        radiance = lerp(aerialRayColor(direction), radiance, heightFogTransmission(origin.y, position.y, hit.travel));
    float weight = hit.coverage * (1.0 - smoothstep(0.18, 0.48, roughness));
    return float4(boundedReflection(radiance, 32.0) * weight, weight);
}
#endif

float3 stabilizeReflection(float3 current, float2 receiverUv, int2 receiver, float roughness, float hitWeight) {
    [branch] if (reflectionOptions.w == noImage) return current;
    Texture2D<float4> motionImage = ResourceDescriptorHeap[temporalResources.x];
    float4 motion = motionImage.Load(int3(receiver, 0));
    if (motion.z <= 0.0) return current;
    float2 previousUv = receiverUv - temporalOptions.xy + motion.xy + reflectionReprojection.xy;
    if (reflectionBorder(previousUv) <= 0.001) return current;

    Texture2D<float4> history = ResourceDescriptorHeap[reflectionOptions.w];
    int2 size = int2(reflectionOptions.yz);
    float2 texel = previousUv * float2(size) - 0.5;
    int2 origin = int2(floor(texel));
    float2 fraction = frac(texel);
    float depthLimit = 0.062 + motion.z * 0.009;
    float3 received = 0.0;
    float confidence = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            int2 at = clamp(origin + int2(x, y), 0, size - 1);
            float4 tap = history.Load(int3(at, 0));
            if (tap.a <= 0.0) continue;
            float agreement = 1.0 - smoothstep(depthLimit, 2.0 * depthLimit, abs(tap.a - motion.z));
            float w = agreement * (x != 0 ? fraction.x : 1.0 - fraction.x) * (y != 0 ? fraction.y : 1.0 - fraction.y);
            received += tap.rgb * w;
            confidence += w;
        }
    }
    if (confidence < 0.12) return current;

    // Clamp signed corrections around the fresh ray. A lost hit, large
    // lighting change or new highlight must remain reactive to the new frame.
    float3 previous = received / confidence;
    float3 room = 0.012 + abs(current) * lerp(0.24, 0.43, roughness);
    float change = length(previous - current) / max(0.031, length(current));
    float lighting = 1.0 - smoothstep(0.16, lerp(0.69, 0.95, roughness), change);
    float velocity = length(motion.xy * float2(size));
    // Wet pavement can average small changes in the reflected scene. Glossy
    // paint and weak screen-edge hits follow the new sample more closely.
    float trailing = smoothstep(0.22, 0.85, change) * smoothstep(0.75, 5.5, velocity);
    float screenAgreement = lerp(0.42, 1.0, smoothstep(0.17, 0.75, hitWeight)) * (1.0 - 0.76 * trailing);
    float blend = lerp(0.47, 0.83, roughness) * screenAgreement * lighting * sqrt(confidence) /
        (1.0 + velocity * lerp(0.16, 0.082, roughness));
    return lerp(current, clamp(previous, current - room, current + room), blend);
}

float4 screenReflectionPs(ScreenVertex input) : SV_Target {
    Texture2D<uint2> material = ResourceDescriptorHeap[sceneFeatures.z];
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    int2 receiver = reflectionTexel(input.uv);
    uint2 packed = material.Load(int3(receiver, 0));
    if (packed.y == 0u) return 0.0;
    float sampleDepth = depth.Load(int3(receiver, 0));
    if (sampleDepth <= 0.0) return 0.0;
    float roughness = float(packed.x >> 24) / 255.0;
    float receiverDepth = reflectionDepthMetres(sampleDepth);
    bool planar = (packed.y & 0x40000000u) != 0u;
    float fade = (1.0 - smoothstep(0.43, 0.64, roughness)) *
        (1.0 - (planar ? smoothstep(109.0, 180.0, receiverDepth) : smoothstep(84.0, 140.0, receiverDepth)));
    float3 response = reflectionResponse(packed.y);
    if (shadowResources.z != 0u) {
        // Very rough dielectrics have already been shaded with a filtered
        // environment in the material pass. Reject negligible corrections.
        float peak = max(response.r, max(response.g, response.b));
        fade *= smoothstep(0.002, 0.008, peak * fade);
    }
    [branch] if (fade <= 0.0) return 0.0;
    float2 pixelUv = (float2(receiver) + 0.5) * sourceSize.zw;
    float4 pointWorld = mul(inverseViewProjection, float4(pixelUv * float2(2, -2) + float2(-1, 1), sampleDepth, 1.0));
    float3 world = pointWorld.xyz / max(0.00001, pointWorld.w);
    float3 normal = reflectionNormal(packed.x);
    float3 incoming = normalizeOr(world - eyeTime.xyz, -normal);
    float3 ray = reflect(incoming, normal);
    if (planar) {
        fade *= smoothstep(0.002, 0.022, -incoming.y);
        if (fade <= 0.0) return 0.0;
    } else if (dot(incoming, normal) > -0.025) return 0.0;
    float border = smoothstep(0.004, 0.047, reflectionBorder(input.uv));
    float4 hit = 0.0;
    float reach = roadTraceReach(receiverDepth, normal.y, roughness);
    float film = reflectionFilmWeight(daylightGrade.y, normal.y, eyeTime.y-world.y, roughness);
    [branch] if (planar) {
        // The displaced wave height otherwise lifts and lowers entire reflected
        // buildings. Construct the central ray from a mirrored eye on the mean
        // plane. Retain the filtered slope perturbation, never trace into the bed.
        float planeY = localReflectionHeight.y;
        float3 mirrorEye = float3(eyeTime.x, 2.0 * planeY - eyeTime.y, eyeTime.z);
        float3 flatRay = normalizeOr(float3(world.x, planeY, world.z) - mirrorEye, float3(0,1,0));
        float3 ripple = ray - float3(incoming.x, -incoming.y, incoming.z);
        float3 bent = flatRay + ripple;
        bent.y = max(bent.y, 0.12 * flatRay.y);
        ray = normalizeOr(bent, flatRay);
        // Keep the true receiver depth for reconstruction. Only the ray origin
        // is raised out of the trough, protecting the nearby self-hit test.
        world.y = max(planeY, world.y);
        film = 1.0;
        reach = 1.0 - smoothstep(72.0, 150.0, receiverDepth);
    }
    float tracedShare = smoothstep(0.0, 0.30, reach);
    [branch] if (border > 0.0 && reach > 0.0)
        hit = traceScreenReflection(depth, material, world, normal, ray, receiverDepth, roughness, reach, film);
    float screenWeight = hit.w * border * tracedShare;
    float4 city = 0.0;
    [branch] if (screenWeight < 0.995) {
#if defined(JSD_DXR)
        float rayWeight = 1.0;
        if (shadowResources.z != 0u) {
            // Preserve bright, near wet-road and bodywork detail. Smooth
            // the handoff to the prefiltered atlas on broad distant lobes.
            float range = shadowResources.z == 1u ? 96.0 : shadowResources.z == 2u ? 80.0 : 64.0;
            rayWeight = (1.0 - smoothstep(0.62, 0.86, screenWeight)) *
                (1.0 - smoothstep(0.26, 0.39, roughness)) *
                (1.0 - smoothstep(range * 0.65, range, receiverDepth));
        }
        rayWeight *= tracedShare;
        [branch] if (rayWeight > 0.0)
            city = traceCityReflection(world, normal, ray, roughness, receiverDepth) * rayWeight;
#endif
        [branch] if (localReflectionResources.x != noImage && city.a < 1.0)
            city += cityReflection(world, ray, roughness) * (1.0 - city.a);
    }
    // A trace miss still represents a valid receiver. Preserve its depth so it can
    // take part in the reconstruction without borrowing a nearby hit's radiance.
    if (screenWeight <= 0.0 && city.a <= 0.0) return float4(0.0, 0.0, 0.0, receiverDepth);
    Texture2D<float4> scene = ResourceDescriptorHeap[resources.z];
    float3 environment = environmentReflection(reflectionRay(ray), roughness);
    float3 lowerLimit = -scene.Load(int3(receiver, 0)).rgb * 0.62;
    float3 delta = 0.0;
    [branch] if (screenWeight > 0.0) {
        float3 reflected = sampleReflectedRadiance(scene, depth, hit.xy, hit.z, roughness, film);
        // Narrow clearcoat and pooled water can resolve the actual sign
        // or skyline. Replace the matching probe energy only once.
        float fidelity = 1.0 - smoothstep(.10,.39,roughness);
        delta = max((reflected - environment) * response, lowerLimit) * screenWeight * lerp(.82,.96,fidelity);
    }
    // Each source replaces only its share of the environment lobe. A city
    // miss has zero coverage, leaving the global sky unchanged.
    delta += max((city.rgb - city.a * environment) * response, lowerLimit * city.a) *
        (1.0 - screenWeight) * 0.76;
    float transmission = fade * airTransmission(world, length(world - eyeTime.xyz));
    return float4(stabilizeReflection(delta * transmission, pixelUv, receiver, roughness, screenWeight), receiverDepth);
}

// A zero contribution must still allow occlusion to shade the receiver.
float3 reflectionContribution(float2 screenUv, int2 center, float receiverDepth) {
    Texture2D<uint2> material = ResourceDescriptorHeap[sceneFeatures.z];
    uint2 receiver = material.Load(int3(center, 0));
    if (receiver.y == 0u) return 0.0;
    Texture2D<float4> trace = ResourceDescriptorHeap[sceneFeatures.w];
    int2 size = int2(reflectionOptions.yz);
    float2 tracePixel = screenUv * float2(size) - 0.5;
    int2 base = int2(floor(tracePixel));
    int2 first = clamp(base, 0, size - 1);
    int2 last = clamp(base + 1, 0, size - 1);
    float4 taps[4] = {
        trace.Load(int3(first, 0)),
        trace.Load(int3(last.x, first.y, 0)),
        trace.Load(int3(first.x, last.y, 0)),
        trace.Load(int3(last, 0))
    };
    // Four misses make no additive contribution. Keep every tap in the weights for mixed hits.
    [branch] if (!any(taps[0].rgb) && !any(taps[1].rgb) && !any(taps[2].rgb) && !any(taps[3].rgb)) return 0.0;
    float3 normal = reflectionNormal(receiver.x);
    float roughness = float(receiver.x >> 24) / 255.0;
    // Project the receiver plane through the camera. A steep depth gradient along a
    // road or fender is valid; a neighbor off the plane is a disocclusion.
    float4 plane = mul(float4(normal, -dot(normal, eyeTime.xyz)), inverseViewProjection);
    float2 centerNdc = (float2(center) + 0.5) * sourceSize.zw * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float planeFacing = dot(plane.xy, centerNdc) + plane.w;
    float2 gradient = plane.xy * sourceSize.zw * float2(2.0, -2.0);
    float maxSlopeDepth = 0.22 + receiverDepth * 0.18;
    float depthWidth = 0.062 + receiverDepth * 0.014;
    float2 blend = frac(tracePixel);
    float3 total = 0.0;
    float weights = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            float4 tap = taps[y * 2 + x];
            if (tap.a <= 0.0) continue;
            int2 position = clamp(base + int2(x, y), 0, size - 1);
            float2 uv = (float2(position) + 0.5) / float2(size);
            int2 reference = reflectionTexel(uv);
            uint2 packed = material.Load(int3(reference, 0));
            // Reject mixed shoreline taps even when the pier and water are
            // coplanar inside the depth reconstruction tolerance.
            if (packed.y == 0u || ((packed.y ^ receiver.y) & 0x40000000u) != 0u) continue;
            float shift = dot(gradient, float2(reference - center));
            float referenceFacing = planeFacing + shift;
            float intersection = referenceFacing / max(0.0025, referenceFacing * referenceFacing);
            float correction = clamp(receiverDepth * shift * intersection, -maxSlopeDepth, maxSlopeDepth);
            float depthGap = abs(tap.a - receiverDepth + correction);
            float normalWeight = smoothstep(0.82, 0.99, dot(normal, reflectionNormal(packed.x)));
            float depthWeight = 1.0 - smoothstep(depthWidth * 0.3, depthWidth, depthGap);
            float roughWeight = 1.0 - smoothstep(0.045, 0.18, abs(roughness - float(packed.x >> 24) / 255.0));
            float weight = (x != 0 ? blend.x : 1.0 - blend.x) * (y != 0 ? blend.y : 1.0 - blend.y) *
                normalWeight * depthWeight * roughWeight;
            total += tap.rgb * weight;
            weights += weight;
        }
    }
    return total / max(0.33, weights);
}

float4 compositeReflectionPs(ScreenVertex input) : SV_Target {
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    int2 center = reflectionTexel(input.uv);
    float deviceDepth = depth.Load(int3(center, 0));
    if (deviceDepth <= 0.0) discard;
    float3 delta = reflectionContribution(input.uv, center, reflectionDepthMetres(deviceDepth));
    if (!any(delta)) discard;
    return float4(delta, 1.0);
}
