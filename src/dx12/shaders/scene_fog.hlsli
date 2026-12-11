uint2 fogTileRange(float2 pixel) {
    if (lightGrid.w == 0) return 0;
    uint2 tile = min(uint2(max(0.0, pixel)) / lightGrid.z, lightGrid.xy - 1u);
    return tileRanges[tile.y * lightGrid.x + tile.x];
}

float scatterPhase(float lightViewCosine, float g) {
    return (1.0 - g * g) / pow(max(0.015, 1.0 + g * g - 2.0 * g * lightViewCosine), 1.5);
}

float3 fogLocalLights(uint2 range, float3 world, float3 ray, float directional) {
    float3 result = 0.0;
    [loop] for (uint j = 0; j < range.y; ++j) {
        LightParameters light = sceneLights[tileLights[range.x + j]];
        float power = light.colorIntensity.a * max(0.0, light.emitterCross.w);
        float3 delta = light.positionRadius.xyz - world;
        float squared = dot(delta, delta);
        float radiusSquared = light.positionRadius.w * light.positionRadius.w;
        if (squared >= radiusSquared || power <= 0.001) continue;
        float3 direction = delta * rsqrt(max(squared, 0.001));
        float radial = saturate(1.0 - (squared * squared) / (radiusSquared * radiusSquared));
        float attenuation = (radial * radial) /
            (light.shape.z > 0.5 ? max(squared, max(0.075, light.shape.w * light.shape.w)) : 1.0 + squared);
        if (light.shape.y > 0.5)
            attenuation *= smoothstep(light.directionCone.w, light.shape.x, dot(-direction, light.directionCone.xyz));
        float phase = scatterPhase(dot(ray, direction), directional);
        result += light.colorIntensity.rgb * min(18.0, attenuation * power) * phase;
    }
    return result;
}

float fogSunVisibility(float3 world) {
    if (resources.y == noImage) return 1.0;
    float4 projected = mul(sunViewProjection, float4(world, 1));
    float3 reconstructed = projected.xyz / max(0.001, projected.w);
    float2 uv = reconstructed.xy * float2(0.5, -0.5) + 0.5;
    float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
    if (edge < shadow.x || reconstructed.z <= 0.0 || reconstructed.z >= 1.0) return 1.0;
    Texture2D<float> depth = ResourceDescriptorHeap[resources.y];
    float2 texels = uv / shadow.x - 0.5;
    int2 cell = int2(floor(texels));
    float2 fraction = frac(texels);
    float z = reconstructed.z - max(0.00005, shadow.z);
    float a = depth.Load(int3(cell, 0)) >= z;
    float b = depth.Load(int3(cell + int2(1, 0), 0)) >= z;
    float c = depth.Load(int3(cell + int2(0, 1), 0)) >= z;
    float d = depth.Load(int3(cell + int2(1, 1), 0)) >= z;
    float visibility = lerp(lerp(a, b, fraction.x), lerp(c, d, fraction.x), fraction.y);
    return lerp(1.0, visibility, shadow.y * smoothstep(0.0, 0.06, edge));
}

[numthreads(8, 8, 1)]
void integrateFogCs(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= froxelGrid.xy)) return;
    RWTexture3D<float4> output = ResourceDescriptorHeap[firstInstance];
    float2 uv = (float2(id.xy) + 0.5) / froxelGrid.xy;
    float4 reconstructed = mul(inverseViewProjection, float4(uv * float2(2, -2) + float2(-1, 1), 1, 1));
    float3 ray = normalizeOr(reconstructed.xyz / max(reconstructed.w, 0.0001) - eyeTime.xyz, float3(0, 0, 1));
    float logarithmicStep = log2(1.0 + froxelOptions.x / froxelOptions.y) / (froxelGrid.z - 1);
    float3 scatter = 0.0;
    float transmission = 1.0;
    float previous = 0.0;
    output[uint3(id.xy, 0)] = float4(0, 0, 0, 1);
    uint2 lights = fogTileRange(uv * sourceSize.xy);

    float3 skyTint = aerialFogColor();
    float sunPhase = scatterPhase(dot(ray, sunDirection.xyz), 0.35);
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
        float distanceMetres = froxelOptions.y * (exp2(logarithmicStep * slice) - 1.0);
        float lengthMetres = distanceMetres - previous;
        float3 world = eyeTime.xyz + ray * (0.5 * (previous + distanceMetres));
        float relativeHeight = (aerial.y - world.y) / max(1.0, aerial.z);
        float extinction = aerial.x * exp(clamp(relativeHeight, -12.0, 1.3));
        float3 fogColor = skyTint * extinction;
        float3 scatteredColor = aerialColor.rgb * extinction;
        float3 glow = 0.0;
        float weightedPhase = extinction * 0.38;
        [loop] for (uint volume = 0; volume < uint(froxelOptions.z); ++volume) {
            float entry = max(intervals[volume].x, previous);
            float leave = min(intervals[volume].y, distanceMetres);
            if (leave <= entry) continue;
            FogRegion fog = fogRegions[volume];
            float3 midpoint = eyeTime.xyz + ray * (0.5 * (entry + leave));
            float3 offset = abs(midpoint - fog.centerDensity.xyz) / fog.halfExtentNoise.xyz;
            float edge = min(1.0 - offset.x, min(1.0 - offset.y, 1.0 - offset.z));
            float3 q = (midpoint - fog.velocity.xyz * eyeTime.w) * fog.halfExtentNoise.w;
            float density = fog.centerDensity.w * saturate(edge * 5.0) * (0.48 + 0.82 * valueNoise(q));
            density *= (leave - entry) / lengthMetres;
            extinction += density;
            fogColor += fog.albedo.rgb * skyTint * density;
            scatteredColor += fog.albedo.rgb * density;
            glow += fog.emission.rgb * density;
            weightedPhase += fog.albedo.w * density;
        }
        if (extinction > 0.000001 && transmission > 0.002) {
            float cellTransmission = exp(-extinction * lengthMetres);
            float g = clamp(weightedPhase / extinction, -0.6, 0.6);
            float3 incident = sunScatter * fogSunVisibility(world) + 0.18 * fogLocalLights(lights, world, ray, g);
            scatter += transmission * (1.0 - cellTransmission) *
                ((fogColor + scatteredColor * incident + glow) / extinction);
            transmission *= cellTransmission;
        }
        output[uint3(id.xy, slice)] = float4(min(scatter, 60000.0), transmission);
        previous = distanceMetres;
    }
}
