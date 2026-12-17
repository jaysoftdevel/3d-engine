float3 aoPosition(float2 uv, float depth) {
    float4 p = mul(inverseViewProjection, float4(uv * float2(2.0, -2.0) + float2(-1, 1), depth, 1));
    return p.xyz / max(0.00001, p.w);
}

float4 ambientOcclusionPs(ScreenVertex input) : SV_Target {
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    float2 uv = input.uv;
    int2 pixel = reflectionTexel(uv);
    float deviceDepth = depth.Load(int3(pixel, 0));
    if (deviceDepth <= 0.0) return float4(1, 0, 0, 1);
    float metres = reflectionDepthMetres(deviceDepth);
    if (metres > 75.0) return float4(1, metres, 0, 1);
    float3 world = aoPosition(uv, deviceDepth);
    float2 stepUv = sourceSize.zw * 2.0;
    float2 h = float2(stepUv.x, 0), v = float2(0, stepUv.y);
    float dl = depth.Load(int3(reflectionTexel(uv - h), 0));
    float dr = depth.Load(int3(reflectionTexel(uv + h), 0));
    float da = depth.Load(int3(reflectionTexel(uv - v), 0));
    float db = depth.Load(int3(reflectionTexel(uv + v), 0));
    float3 dx = abs(dl - deviceDepth) < abs(dr - deviceDepth) ?
        world - aoPosition(uv - h, dl) : aoPosition(uv + h, dr) - world;
    float3 dy = abs(da - deviceDepth) < abs(db - deviceDepth) ?
        world - aoPosition(uv - v, da) : aoPosition(uv + v, db) - world;
    float3 view = normalizeOr(eyeTime.xyz - world, float3(0, 1, 0));
    float3 normal = normalizeOr(cross(dx, dy), view);
    normal *= dot(normal, view) < 0.0 ? -1.0 : 1.0;
    float radius = lerp(0.52, 1.40, smoothstep(3.0, 35.0, metres));
    float pixels = clamp(radius / max(0.001, metres * rightVector.w), 2.0, 56.0);
    uint count = 4u + occlusionResources.x * 2u;
    float amount = 0.0;
    float2 direction = float2(0.87, 0.493);
    [loop] for (uint j = 0; j < count; ++j) {
        float ring = sqrt((float(j) + 0.75) / float(count));
        float2 q = uv + direction * pixels * sourceSize.zw * ring;
        direction = float2(-0.73737 * direction.x - 0.67549 * direction.y,
                            0.67549 * direction.x - 0.73737 * direction.y);
        if (reflectionBorder(q) <= 0.0) continue;
        float d = depth.Load(int3(reflectionTexel(q), 0));
        if (d <= 0.0) continue;
        float3 delta = aoPosition(q, d) - world;
        float distanceMetres = length(delta);
        float facing = dot(normal, delta) / max(0.04, distanceMetres);
        amount += smoothstep(0.08, 0.63, facing) * smoothstep(0.055, 0.15, distanceMetres) *
            (1.0 - smoothstep(radius * 0.30, radius, distanceMetres));
    }
    float ao = 1.0 - min(0.35, amount * 1.19 / float(count)) * (1.0 - smoothstep(35.0, 75.0, metres));
    if (occlusionResources.z != noImage && temporalResources.x != noImage) {
        Texture2D<float4> velocity = ResourceDescriptorHeap[temporalResources.x];
        float4 motion = velocity.Load(int3(pixel, 0));
        float2 previousUv = uv - temporalOptions.xy + motion.xy + occlusionReprojection.xy;
        if (motion.z > 0.0 && reflectionBorder(previousUv) > 0.0) {
            Texture2D<float4> samples = ResourceDescriptorHeap[occlusionResources.z];
            float2 prior = samples.SampleLevel(clampSampler, previousUv, 0).rg;
            float limit = 0.10 + 0.025 * motion.z;
            float trust = 1.0 - smoothstep(limit * 0.58, limit, abs(prior.y - motion.z));
            float clipped = clamp(prior.x, ao - 0.075, ao + 0.075);
            ao = lerp(ao, clipped, 0.76 * trust);
        }
    }
    return float4(ao, metres, 0, 1);
}

float4 compositeOcclusionPs(ScreenVertex input) : SV_Target {
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    Texture2D<float4> samples = ResourceDescriptorHeap[occlusionResources.y];
    float deviceDepth = depth.Load(int3(reflectionTexel(input.uv), 0));
    if (deviceDepth <= 0.0) return 1.0;
    uint w, h;
    samples.GetDimensions(w, h);
    float metres = reflectionDepthMetres(deviceDepth);
    float2 pixel = input.uv * float2(w, h) - 0.5;
    float2 offset = frac(pixel);
    int2 first = int2(floor(pixel));
    float sum = 0.02, total = 0.02;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            int2 cell = clamp(first + int2(x, y), 0, int2(w, h) - 1);
            float2 tap = samples.Load(int3(cell, 0)).rg;
            float spatial = (1.0 - abs(float(x) - offset.x)) * (1.0 - abs(float(y) - offset.y));
            float weight = spatial * exp(-abs(metres - tap.y) / (0.07 + 0.017 * metres));
            total += weight;
            sum += tap.x * weight;
        }
    }
    return float4(sum / total, sum / total, sum / total, 1.0);
}
