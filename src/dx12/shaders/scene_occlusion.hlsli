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
    float radius = lerp(0.85, 1.40, smoothstep(3.0, 35.0, metres));
    float pixels = clamp(radius / max(0.001, metres * rightVector.w), 2.0, 56.0);
    // Opposed samples share a slice. Project the normal onto the view
    // slice and integrate cosine-weighted visibility between its horizons.
    uint slices = occlusionResources.x >= 3u ? 3u : 2u;
    uint steps = occlusionResources.x >= 4u ? 3u : 2u;
    float rotation = frac(dot(floor(input.position.xy), float2(.5,.75)));
    float visibility = 0.0;
    [loop] for (uint i=0; i<slices; ++i) {
        float angle = pi * (float(i)+rotation) / float(slices);
        float2 axis = float2(cos(angle),sin(angle));
        float3 across = rightVector.xyz * axis.x - upVector.xyz * axis.y;
        float3 tangent = normalizeOr(across - view * dot(view,across), rightVector.xyz);
        float ca = max(.00001,dot(normal,view)), sa = dot(normal,tangent);
        float tilt = atan2(sa,ca);
        float2 horizon = float2(-1,-1);
        [loop] for (uint j=0; j<steps; ++j) {
            float t = (float(j)+.8)/float(steps);
            float2 offset = axis * pixels * sourceSize.zw * (.056+.944*t*t);
            [unroll] for (int k=0; k<2; ++k) {
                float2 q = uv + (k==0?offset:-offset);
                if (reflectionBorder(q)<=0.0) continue;
                float z = depth.Load(int3(reflectionTexel(q),0));
                if (z<=0.0) continue;
                float3 dp = aoPosition(q,z)-world-normal*.017;
                float dist = length(dp);
                float h = dot(dp,view)/max(.001,dist);
                float baseHorizon = (k==0?-sa:sa)/length(float2(ca,sa));
                horizon[k] = max(horizon[k],lerp(h,baseHorizon,smoothstep(.45*radius,1.3*radius,dist)));
            }
        }
        float2 h = min(acos(clamp(horizon,-1.0,1.0)),1.57079633+float2(tilt,-tilt));
        h.y = -h.y;
        float2 arc = ca-length(float2(ca,sa))*cos(2.0*h-tilt)+2.0*h*sa;
        visibility += .25*(arc.x+arc.y);
    }
    float ao = 1.0 - clamp(1.18*(1.0-visibility/float(slices)),0.0,.62) *
        (1.0-smoothstep(35.0,75.0,metres));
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

float reconstructOcclusion(float2 screenUv, float metres) {
    Texture2D<float4> samples = ResourceDescriptorHeap[occlusionResources.y];
    uint w, h;
    samples.GetDimensions(w, h);
    [branch] if (shadowResources.z != 0u && metres >= 75.0) return 1.0;
    float2 pixel = screenUv * float2(w, h) - 0.5;
    float2 offset = frac(pixel);
    // Bilateral reconstruction reuses the same 2x2 neighborhood. Gather
    // order is lower left, lower right, upper right, upper left.
    if (shadowResources.z != 0u) {
        // Center the gathers on the chosen quad so subtexel rounding in the
        // sampler cannot pull in a different neighbor at odd render scales.
        float2 center = (floor(pixel) + 1.0) / float2(w, h);
        float4 visibility = samples.GatherRed(clampSampler, center);
        float4 depths = samples.GatherGreen(clampSampler, center);
        float4 spatial = float4(1.0 - offset.x, offset.x, offset.x, 1.0 - offset.x) *
            float4(offset.y, offset.y, 1.0 - offset.y, 1.0 - offset.y);
        float4 weights = spatial * exp(-abs(metres - depths) / (0.07 + 0.017 * metres));
        float value = (0.02 + dot(visibility, weights)) / (0.02 + dot(weights, float4(1,1,1,1)));
        return value;
    }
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
    return sum / total;
}

float4 compositeOcclusionPs(ScreenVertex input) : SV_Target {
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    int2 center = reflectionTexel(input.uv);
    float deviceDepth = depth.Load(int3(center, 0));
    if (deviceDepth <= 0.0) discard;
    float metres = reflectionDepthMetres(deviceDepth);
    float visibility = reconstructOcclusion(input.uv, metres);
    float3 delta = 0.0;
    [branch] if (sceneFeatures.z != noImage)
        delta = reflectionContribution(input.uv, center, metres);
    if (visibility == 1.0 && !any(delta)) discard;
    // Both RGB blend factors use source alpha. Preserve HDR alpha for
    // temporal reconstruction and compute (scene + reflection) * visibility.
    return float4(delta, visibility);
}
