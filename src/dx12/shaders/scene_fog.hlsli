float scatterPhase(float lightViewCosine, float g) {
    float inverseRoot = rsqrt(max(0.015, 1.0 + g * g - 2.0 * g * lightViewCosine));
    return (1.0 - g * g) * inverseRoot * inverseRoot * inverseRoot;
}

float3 fogLocalLights(uint2 range, float3 world, float3 ray, float directional) {
    float3 result = 0.0;
    [loop] for (uint j = 0; j < range.y; ++j) {
        LightParameters light = sceneLights[tileLights[range.x + j]];
        float power = light.colorIntensity.a * max(0.0, light.emitterCross.w);
        int shape = int(light.shape.y);
        float3 delta = receiverToLight(shape,light.positionRadius.xyz - world,light.directionCone.xyz);
        if (power <= 0.0) continue;
        float correction = 1.0;
        float squared = dot(delta, delta);
        [branch] if (isRibbonLight(shape) && squared < light.shape.z) {
            delta = ribbonReceiverVector(shape, delta, light.directionCone.xyz, light.emitter.xyz, light.emitterCross.xyz, correction);
            squared = dot(delta, delta);
        }
        float radiusSquared = light.positionRadius.w * light.positionRadius.w;
        if ((radiusSquared > 0.0 && squared >= radiusSquared) || squared <= 0.0) continue;
        float3 direction = delta * rsqrt(squared);
        float coneWeight = lightAngularWeight(int(light.shape.y), -direction, light.directionCone.xyz,
            light.shape.x, light.directionCone.w, squared, light.positionRadius.w);
        if (coneWeight <= 0.0) continue;
        float attenuation;
        if ((shape & 32) != 0) attenuation = coneWeight * correction * punctualAttenuation(shape,squared,light.positionRadius.w);
        else {
            float radial = saturate(1.0 - (squared * squared) / (radiusSquared * radiusSquared));
            attenuation = (coneWeight * radial * radial) /
                (light.shape.z >= 0.0 ? max(squared, max(0.075, light.shape.w * light.shape.w)) : 1.0 + squared);
        }
        float phase = scatterPhase(dot(ray, direction), directional);
        result += light.colorIntensity.rgb * min(18.0, attenuation * power) * phase;
    }
    return result;
}

float sampleFogSunShadow(float3 world, float4x4 projection, float4 filter, uint descriptor, out float weight) {
    weight = 0.0;
    if (descriptor == noImage) return 1.0;
    float4 projected = mul(projection, float4(world, 1));
    float3 reconstructed = projected.xyz / max(0.001, projected.w);
    float2 uv = reconstructed.xy * float2(0.5, -0.5) + 0.5;
    float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
    if (edge < filter.x || reconstructed.z <= 0.0 || reconstructed.z >= 1.0) return 1.0;
    weight = smoothstep(filter.x, 0.06, edge) *
        smoothstep(0.0, 0.045, min(reconstructed.z, 1.0 - reconstructed.z));
    Texture2D<float> depth = ResourceDescriptorHeap[descriptor];
    float z = reconstructed.z - max(0.00005, filter.z);
    return lerp(1.0, depth.SampleCmpLevelZero(shadowSampler, uv, z), filter.y);
}

float fogSunVisibility(float3 world) {
    // Keep nearby occluders in fog and smoke with the same cascade choice as solid geometry.
    // Hardware bilinear comparison replaces four manual depth loads per cascade.
    float nearWeight;
    float nearby = sampleFogSunShadow(world, sunViewProjection, shadow, resources.y, nearWeight);
    [branch] if (nearWeight >= 1.0 || shadowResources.x == noImage)
        return lerp(1.0, nearby, nearWeight);
    float farWeight;
    float distant = sampleFogSunShadow(world, sunFarViewProjection, sunFarShadow, shadowResources.x, farWeight);
    return lerp(lerp(1.0, distant, farWeight), nearby, nearWeight);
}

[numthreads(8, 8, 1)]
void integrateFogCs(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= froxelGrid.xy)) return;
    RWTexture3D<float4> output = ResourceDescriptorHeap[firstInstance];
    float2 uv = (float2(id.xy) + 0.5) / froxelGrid.xy;
    // The light tiles and fog texture are indexed in unjittered screen space.
    float2 jitteredUv = uv + temporalOptions.xy;
    float4 reconstructed = mul(inverseViewProjection, float4(jitteredUv * float2(2, -2) + float2(-1, 1), 0.03, 1));
    float3 ray = normalizeOr(reconstructed.xyz / max(reconstructed.w, 0.0001) - eyeTime.xyz, float3(0, 0, 1));
    float logarithmicStep = log2(1.0 + froxelOptions.x / froxelOptions.y) / (froxelGrid.z - 1);
    float3 scatter = 0.0;
    float transmission = 1.0;
    float previous = 0.0;
    float inverseHeightScale = rcp(max(1.0, aerial.z));
    float eyeDensityLog = (aerial.y - eyeTime.y) * inverseHeightScale;
    float rayDensityLogSlope = -ray.y * inverseHeightScale;
    float previousDensityLog = eyeDensityLog;
    float previousAirDensity = relativeAirDensity(previousDensityLog);
    output[uint3(id.xy, 0)] = float4(0, 0, 0, 1);
    float2 lightPixel = uv * sourceSize.xy;
    float viewDepthPerMetre = mul(viewProjection, float4(ray, 0.0)).w;

    float3 skyTint = aerialRayColor(ray);
    // Sample city bounce at two depths per ray and interpolate for the froxels.
    float3 nearbyGlow = 0.0, farGlow = 0.0;
    [branch] if (froxelOptions.w > 0.0) {
        float3 ambientNormal = float3(0, -1, 0);
        nearbyGlow = volumeDiffuse(eyeTime.xyz + ray * 22.0, ambientNormal);
        farGlow = volumeDiffuse(eyeTime.xyz + ray * (froxelOptions.x * 0.68), ambientNormal);
    }
    // Small aerosol forward lobe, evaluated once per ray. The existing
    // sun map clips the high-intensity shafts behind roofs and overpasses.
    float solarCosine = dot(ray, sunDirection.xyz);
    float aerosol = 0.20 + 0.11 * (1.0 - smoothstep(0.035, 0.46, sunDirection.y));
    float sunPhase = lerp(scatterPhase(solarCosine, 0.35), scatterPhase(solarCosine, 0.76), aerosol);
    float3 sunScatter = sunColorIntensity.rgb * sunColorIntensity.a * (0.055 * sunPhase);
    float3 inverseRay = lerp(-1.0, 1.0, step(0, ray)) / max(abs(ray), 0.000001);
    float2 intervals[8];
    [loop] for (uint volume = 0; volume < uint(froxelOptions.z); ++volume) {
        FogRegion fog = fogRegions[volume];
        float3 delta = fog.centerDensity.xyz - eyeTime.xyz;
        float3 first = (delta - fog.halfExtentNoise.xyz) * inverseRay;
        float3 last = (delta + fog.halfExtentNoise.xyz) * inverseRay;
        float3 entry = min(first, last), leave = max(first, last);
        intervals[volume] = float2(max(entry.x, max(entry.y, entry.z)), min(leave.x, min(leave.y, leave.z)));
    }

    [loop] for (uint slice = 1; slice < froxelGrid.z; ++slice) {
        if (transmission <= 0.002) {
            float4 result = float4(min(scatter, 60000.0), transmission);
            [loop] for (uint remaining = slice; remaining < froxelGrid.z; ++remaining)
                output[uint3(id.xy, remaining)] = result;
            break;
        }
        float distanceMetres = froxelOptions.y * (exp2(logarithmicStep * slice) - 1.0);
        float lengthMetres = distanceMetres - previous;
        float sampleDistance = 0.5 * (previous + distanceMetres);
        float3 world = eyeTime.xyz + ray * sampleDistance;
        float densityLog = eyeDensityLog + rayDensityLogSlope * distanceMetres;
        float airDensity = relativeAirDensity(densityLog);
        float extinction = aerial.x * meanAirDensity(previousDensityLog, densityLog, previousAirDensity, airDensity);
        float cityWeight = smoothstep(22.0, froxelOptions.x * 0.68, sampleDistance);
        float3 cityGlow = min(0.24, lerp(nearbyGlow, farGlow, cityWeight)) * froxelOptions.w;
        cityGlow *= (1.0 - smoothstep(20.0, 108.0, world.y - aerial.y)) *
            (1.0 - smoothstep(froxelOptions.x * 0.70, froxelOptions.x, sampleDistance));
        float3 fogColor = (skyTint + cityGlow) * extinction;
        float3 scatteredColor = aerialColor.rgb * extinction;
        float3 glow = 0.0;
        float weightedPhase = extinction * 0.38;
        float weightedDistance = extinction * sampleDistance;
        [loop] for (uint volume = 0; volume < uint(froxelOptions.z); ++volume) {
            float entry = max(intervals[volume].x, previous);
            float leave = min(intervals[volume].y, distanceMetres);
            if (leave <= entry) continue;
            FogRegion fog = fogRegions[volume];
            float regionDistance = 0.5 * (entry + leave);
            float3 midpoint = eyeTime.xyz + ray * regionDistance;
            float3 offset = abs(midpoint - fog.centerDensity.xyz) / fog.halfExtentNoise.xyz;
            float edge = min(1.0 - offset.x, min(1.0 - offset.y, 1.0 - offset.z));
            float3 q = (midpoint - fog.velocity.xyz * eyeTime.w) * fog.halfExtentNoise.w;
            float density = fog.centerDensity.w * smoothstep(0.0, 0.25, edge) * (0.48 + 0.82 * valueNoise(q));
            density *= (leave - entry) / lengthMetres;
            extinction += density;
            weightedDistance += density * regionDistance;
            fogColor += fog.albedo.rgb * skyTint * density;
            scatteredColor += fog.albedo.rgb * density;
            glow += fog.emission.rgb * density;
            weightedPhase += fog.albedo.w * density;
        }
        if (extinction > 0.000001) {
            // A thin local plume may cover only one end of a long froxel.
            // Sample its light cluster and shadow at the extinction centroid.
            sampleDistance = clamp(weightedDistance / extinction, previous, distanceMetres);
            world = eyeTime.xyz + ray * sampleDistance;
            float optical = min(20.0, extinction * lengthMetres);
            float opacity = optical < 0.01 ? optical * (1.0 - optical * (0.5 - optical / 6.0)) :
                1.0 - exp(-optical);
            float g = clamp(weightedPhase / extinction, -0.6, 0.6);
            uint2 lights = lightClusterRange(lightPixel, sampleDistance * viewDepthPerMetre);
            float3 local = fogLocalLights(lights, world, ray, g);
            // Compress overlapping emitters while preserving their hue and beam shape.
            local /= 1.0 + dot(local, float3(0.2126, 0.7152, 0.0722)) * 0.15;
            float3 incident = sunScatter * fogSunVisibility(world) + 0.18 * local;
            scatter += transmission * opacity *
                ((fogColor + scatteredColor * incident + glow) / extinction);
            transmission *= 1.0 - opacity;
        }
        output[uint3(id.xy, slice)] = float4(min(scatter, 60000.0), transmission);
        previous = distanceMetres;
        previousDensityLog = densityLog;
        previousAirDensity = airDensity;
    }
}
