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

// Screen-space intersection with the opaque depth buffer. Rays are fixed to
// the receiver in world space so they remain stable when animation stops.
float4 traceScreenReflection(Texture2D<float> depth, Texture2D<uint2> material, float3 world,
                             float3 normal, float3 ray, float receiverDepth, float roughness) {
    float4 origin = mul(viewProjection, float4(world + normal * 0.039, 1.0));
    float4 slope = mul(viewProjection, float4(ray, 0.0));
    const uint stepCount = reflectionOptions.x >= 4 ? 44u :
        reflectionOptions.x >= 3 ? 32u : reflectionOptions.x >= 2 ? 24u : 18u;
    const float maxTravel = lerp(90.0, 38.0, roughness);
    const float firstStep = max(0.065, receiverDepth * 0.003);
    float travel = 0.0;
    float priorGap = -0.01;
    [loop] for (uint i = 0; i < stepCount; ++i) {
        float stepLength = firstStep + min(3.2, float(i * i) * 0.0076);
        float previousTravel = travel;
        travel += stepLength;
        float4 clip = origin + slope * travel;
        if (clip.w < 0.08 || travel > maxTravel) break;
        float2 uv = projectReflection(clip);
        if (reflectionBorder(uv) <= 0.001) break;
        float sampleDepth = depth.Load(int3(reflectionTexel(uv), 0));
        if (sampleDepth <= 0.0) {
            priorGap = -0.01;
            continue;
        }
        float gap = clip.w - reflectionDepthMetres(sampleDepth);
        float thickness = 0.058 + 0.0065 * travel + receiverDepth * 0.002;
        if (i > 0 && gap > 0.0 && gap < thickness + stepLength && priorGap <= 0.0) {
            float nearStep = previousTravel;
            float farStep = travel;
            [unroll] for (uint refine = 0; refine < 4; ++refine) {
                float middle = (nearStep + farStep) * 0.5;
                float4 midpoint = origin + slope * middle;
                float middleDepth = depth.Load(int3(reflectionTexel(projectReflection(midpoint)), 0));
                if (middleDepth > 0.0 && midpoint.w > reflectionDepthMetres(middleDepth)) farStep = middle;
                else nearStep = middle;
            }
            float4 candidate = origin + slope * farStep;
            float2 hitUv = projectReflection(candidate);
            int2 hitTexel = reflectionTexel(hitUv);
            float hitDepth = depth.Load(int3(hitTexel, 0));
            uint packedNormal = material.Load(int3(hitTexel, 0)).x;
            if (hitDepth > 0.0 && packedNormal != 0u) {
                float hitError = abs(candidate.w - reflectionDepthMetres(hitDepth));
                float3 hitNormal = reflectionNormal(packedNormal);
                float confidence = smoothstep(0.003, 0.080, reflectionBorder(hitUv)) *
                    (1.0 - smoothstep(thickness * 0.5, thickness * 1.45, hitError)) *
                    smoothstep(0.035, 0.31, dot(hitNormal, -ray)) *
                    smoothstep(0.18, 0.52, farStep) *
                    (1.0 - smoothstep(maxTravel * 0.75, maxTravel, farStep));
                if (confidence > 0.008) return float4(hitUv, farStep, confidence);
            }
        }
        priorGap = gap;
    }
    return 0.0;
}

float3 sampleReflectedRadiance(Texture2D<float4> scene, Texture2D<float> depth, float2 uv,
                               float travel, float roughness) {
    int2 hit = reflectionTexel(uv);
    float3 color = min(scene.Load(int3(hit, 0)).rgb, 48.0);
    float hitDepth = reflectionDepthMetres(depth.Load(int3(hit, 0)));
    float pixelRadius = clamp(travel * roughness * roughness * (sourceSize.y * 0.077) / max(1.0, hitDepth), 0.0, 8.0);
    if (pixelRadius < 1.0) return color;
    float2 size = pixelRadius * sourceSize.zw;
    float divisor = 1.0;
    [unroll] for (uint i = 0; i < 4; ++i) {
        float2 signAxis = float2((i & 1u) != 0u ? 1.0 : -1.0, (i & 2u) != 0u ? 1.0 : -1.0);
        int2 texel = reflectionTexel(uv + signAxis * size);
        float neighbor = depth.Load(int3(texel, 0));
        float distanceGap = abs(reflectionDepthMetres(neighbor) - hitDepth);
        float weight = neighbor > 0.0 ? 1.0 - smoothstep(0.08, max(0.20, hitDepth * 0.03), distanceGap) : 0.0;
        color += min(scene.Load(int3(texel, 0)).rgb, 48.0) * weight;
        divisor += weight;
    }
    return color / divisor;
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
    float fade = (1.0 - smoothstep(0.43, 0.64, roughness)) *
        (1.0 - smoothstep(84.0, 140.0, receiverDepth)) *
        smoothstep(0.004, 0.047, reflectionBorder(input.uv));
    if (fade <= 0.0) return 0.0;
    float2 pixelUv = (float2(receiver) + 0.5) * sourceSize.zw;
    float4 pointWorld = mul(inverseViewProjection, float4(pixelUv * float2(2, -2) + float2(-1, 1), sampleDepth, 1.0));
    float3 world = pointWorld.xyz / max(0.00001, pointWorld.w);
    float3 normal = reflectionNormal(packed.x);
    float3 incoming = normalizeOr(world - eyeTime.xyz, -normal);
    float3 ray = reflect(incoming, normal);
    if (dot(incoming, normal) > -0.025) return 0.0;
    float4 hit = traceScreenReflection(depth, material, world, normal, ray, receiverDepth, roughness);
    if (hit.w <= 0.0) return 0.0;
    Texture2D<float4> scene = ResourceDescriptorHeap[resources.z];
    float3 reflected = sampleReflectedRadiance(scene, depth, hit.xy, hit.z, roughness);
    float3 environment = environmentReflection(reflectionRay(ray), roughness);
    // Replace part of the existing environment lobe. Misses leave the opaque
    // HDR lighting unchanged, while rough and border samples merge gently.
    float3 response = reflectionResponse(packed.y);
    float confidence = hit.w * fade * 0.82 * airTransmission(world, length(world - eyeTime.xyz));
    float3 delta = (reflected - environment) * response;
    delta = max(delta, -scene.Load(int3(receiver, 0)).rgb * 0.62);
    return float4(delta * confidence, confidence);
}

float4 compositeReflectionPs(ScreenVertex input) : SV_Target {
    Texture2D<uint2> material = ResourceDescriptorHeap[sceneFeatures.z];
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    int2 center = reflectionTexel(input.uv);
    uint2 receiver = material.Load(int3(center, 0));
    if (receiver.y == 0u) discard;
    Texture2D<float4> trace = ResourceDescriptorHeap[sceneFeatures.w];
    int2 size = int2(reflectionOptions.yz);
    float2 tracePixel = input.uv * float2(size) - 0.5;
    int2 base = int2(floor(tracePixel));
    int2 first = clamp(base, 0, size - 1);
    int2 last = clamp(base + 1, 0, size - 1);
    float3 radiance[4] = {
        trace.Load(int3(first, 0)).rgb,
        trace.Load(int3(last.x, first.y, 0)).rgb,
        trace.Load(int3(first.x, last.y, 0)).rgb,
        trace.Load(int3(last, 0)).rgb
    };
    // Four misses make no additive contribution. Keep every tap in the weights for mixed hits.
    [branch] if (!any(radiance[0]) && !any(radiance[1]) && !any(radiance[2]) && !any(radiance[3])) discard;
    float receiverDepth = reflectionDepthMetres(depth.Load(int3(center, 0)));
    float3 normal = reflectionNormal(receiver.x);
    float roughness = float(receiver.x >> 24) / 255.0;
    float2 blend = frac(tracePixel);
    float3 total = 0.0;
    float weights = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            int2 position = clamp(base + int2(x, y), 0, size - 1);
            float2 uv = (float2(position) + 0.5) / float2(size);
            int2 reference = reflectionTexel(uv);
            uint2 packed = material.Load(int3(reference, 0));
            if (packed.y == 0u) continue;
            float referenceDepth = reflectionDepthMetres(depth.Load(int3(reference, 0)));
            float depthWidth = max(0.095, receiverDepth * 0.028);
            float normalWeight = smoothstep(0.82, 0.99, dot(normal, reflectionNormal(packed.x)));
            float depthWeight = 1.0 - smoothstep(depthWidth * 0.3, depthWidth, abs(referenceDepth - receiverDepth));
            float roughWeight = 1.0 - smoothstep(0.045, 0.18, abs(roughness - float(packed.x >> 24) / 255.0));
            float weight = (x ? blend.x : 1.0 - blend.x) * (y ? blend.y : 1.0 - blend.y) *
                normalWeight * depthWeight * roughWeight;
            total += radiance[y * 2 + x] * weight;
            weights += weight;
        }
    }
    return float4(total / max(0.33, weights), 1.0);
}
