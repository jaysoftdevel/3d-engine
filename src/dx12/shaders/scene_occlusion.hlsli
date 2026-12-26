// A depth load describes the centre of its source texel. The AO grid
// need not divide the source evenly, particularly at adaptive resolutions.
float3 aoPosition(int2 pixel, float depth) {
    float2 uv = (float2(pixel) + 0.5) * sourceSize.zw;
    float4 p = mul(inverseViewProjection, float4(uv * float2(2.0, -2.0) + float2(-1, 1), depth, 1));
    return p.xyz / max(0.00001, p.w);
}

float4 occlusionSample(float2 uv, float2 position) {
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    int2 pixel = reflectionTexel(uv);
    float deviceDepth = depth.Load(int3(pixel, 0));
    if (deviceDepth <= 0.0) return float4(1, 0, 0, 1);
    float metres = reflectionDepthMetres(deviceDepth);
    if (metres > 75.0) return float4(1, metres, 0, 1);
    float3 world = aoPosition(pixel, deviceDepth);
    float2 centerUv = (float2(pixel) + 0.5) * sourceSize.zw;
    // Out-of-bounds loads return zero, the reversed-Z background.
    int2 h = int2(2, 0), v = int2(0, 2);
    float dl = depth.Load(int3(pixel - h, 0));
    float dr = depth.Load(int3(pixel + h, 0));
    float da = depth.Load(int3(pixel - v, 0));
    float db = depth.Load(int3(pixel + v, 0));
    float3 dx = abs(dl - deviceDepth) < abs(dr - deviceDepth) ?
        world - aoPosition(pixel - h, dl) : aoPosition(pixel + h, dr) - world;
    float3 dy = abs(da - deviceDepth) < abs(db - deviceDepth) ?
        world - aoPosition(pixel - v, da) : aoPosition(pixel + v, db) - world;
    float3 view = normalizeOr(eyeTime.xyz - world, float3(0, 1, 0));
    float3 normal = normalizeOr(cross(dx, dy), view);
    normal *= dot(normal, view) < 0.0 ? -1.0 : 1.0;
    float radius = lerp(0.85, 1.40, smoothstep(3.0, 35.0, metres));
    float pixels = clamp(radius / max(0.001, metres * rightVector.w), 2.0, 56.0);
    // A fixed world offset floats contacts up close and self-occludes
    // distant sloping surfaces. Follow the projected depth texel instead.
    float aoBias = clamp(0.006 + 0.42 * metres * rightVector.w, 0.008, 0.032);
    // Opposed samples share a slice. Project the normal onto the view
    // slice and integrate cosine-weighted visibility between its horizons.
    uint slices = occlusionResources.x >= 3u ? 3u : 2u;
    uint steps = occlusionResources.x >= 4u ? 3u : 2u;
    // Keep four strata per quad but rotate them independently between
    // quads. This breaks up the old repeating 4x4 mask without time noise.
    uint2 at = uint2(position);
    uint seed = (at.x >> 1u) * 0x9e3779b9u ^ (at.y >> 1u) * 0x85ebca6bu;
    seed = (seed ^ (seed >> 16u)) * 0x7feb352du;
    uint2 cell = at & 1u;
    float2 phases = frac(float2(cell + 2u * cell.yx) * 0.25 +
                         (float2(seed & 65535u, seed >> 16u) + 0.5) / 65536.0);
    float obscurity = 0.0;
    [loop] for (uint i=0; i<slices; ++i) {
        float angle = pi * (float(i)+phases.x) / float(slices);
        float2 axis = float2(cos(angle),sin(angle));
        float3 across = rightVector.xyz * axis.x - upVector.xyz * axis.y;
        float3 tangent = normalizeOr(across - view * dot(view,across), rightVector.xyz);
        float ca = max(.00001,dot(normal,view)), sa = dot(normal,tangent);
        float2 horizon = float2(-1,-1);
        float phase = frac(phases.y + float(i) * .618034);
        float2 stratum = .08 + .84 * float2(phase,1.0-phase);
        float2 stride = axis * pixels * sourceSize.zw;
        [loop] for (uint j=0; j<steps; ++j) {
            float2 t = (float(j)+stratum)/float(steps);
            float2 distanceUv = .026+.974*t*t;
            [unroll] for (int k=0; k<2; ++k) {
                float2 q = centerUv + stride * (k==0?distanceUv.x:-distanceUv.y);
                if (reflectionBorder(q)<=0.0) continue;
                int2 tap = reflectionTexel(q);
                float z = depth.Load(int3(tap,0));
                if (z<=0.0) continue;
                float3 dp = aoPosition(tap,z)-world-normal*aoBias;
                if (dot(dp,normal) <= 0.0) continue;
                float dist = length(dp);
                float h = dot(dp,view)/max(.001,dist);
                float baseHorizon = (k==0?-sa:sa)/length(float2(ca,sa));
                horizon[k] = max(horizon[k],lerp(h,baseHorizon,smoothstep(.23*radius,radius,dist)));
            }
        }
        if (all(horizon <= -1.0)) continue;
        float tilt = atan2(sa,ca);
        float2 h = min(acos(clamp(horizon,-1.0,1.0)),1.57079633+float2(tilt,-tilt));
        h.y = -h.y;
        float2 arc = ca-length(float2(ca,sa))*cos(2.0*h-tilt)+2.0*h*sa;
        // An open slice integrates to ca + sa*tilt. Only the missing arc
        // represents a real blocker at grazing angles.
        obscurity += max(0.0, ca + sa*tilt - .25*(arc.x+arc.y));
    }
    float ao = 1.0 - min(1.18*obscurity/float(slices),.62) *
        (1.0-smoothstep(35.0,75.0,metres));
    if (occlusionResources.z != noImage && temporalResources.x != noImage) {
        Texture2D<float4> velocity = ResourceDescriptorHeap[temporalResources.x];
        float4 motion = velocity.Load(int3(pixel, 0));
        float2 previousUv = uv - temporalOptions.xy + motion.xy + occlusionReprojection.xy;
        if (motion.z > 0.0 && reflectionBorder(previousUv) > 0.0) {
            Texture2D<float4> samples = ResourceDescriptorHeap[occlusionResources.z];
            float2 prior = samples.SampleLevel(clampSampler, previousUv, 0).rg;
            // Moving silhouettes have poor depth history even when a nearby
            // lane or wall passes the depth check. Fade trust in pixel units.
            float moving = smoothstep(1.5, 18.0, length(motion.xy * sourceSize.xy));
            float limit = (0.045 + 0.018 * motion.z) * lerp(1.0, 0.62, moving);
            float trust = 1.0 - smoothstep(limit * 0.58, limit, abs(prior.y - motion.z));
            float clipped = clamp(prior.x, ao - 0.075, ao + 0.075);
            ao = lerp(ao, clipped, lerp(0.76, 0.42, moving) * trust);
        }
    }
    return float4(ao, metres, 0, 1);
}

float4 ambientOcclusionPs(ScreenVertex input) : SV_Target {
    return occlusionSample(input.uv, input.position.xy);
}

[numthreads(8, 8, 1)]
void ambientOcclusionCs(uint3 id : SV_DispatchThreadID) {
    RWTexture2D<float4> output = ResourceDescriptorHeap[firstInstance];
    uint w, h;
    output.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    float2 position = float2(id.xy) + 0.5;
    output[id.xy] = occlusionSample(position / float2(w, h), position);
}

float reconstructOcclusion(float2 screenUv, float metres) {
    Texture2D<float4> samples = ResourceDescriptorHeap[occlusionResources.y];
    uint w, h;
    samples.GetDimensions(w, h);
    [branch] if (shadowResources.z != 0u && metres >= 75.0) return 1.0;
    float2 pixel = screenUv * float2(w, h) - 0.5;
    float2 offset = frac(pixel);
    // Keep the single 2x2 gather pair outside the near field. On nearby
    // surfaces reconstruct a full phase cycle. Smoothly taper its boundary
    // as it moves so a half-resolution cell never steps across the paint.
    float nearWeight = occlusionResources.x >= 2u ? 1.0 - smoothstep(9.0, 15.0, metres) : 0.0;
    float2 size = float2(w, h);
    float tolerance = max(0.035, metres * 0.012);
    float sum = 0.0, total = 0.0;
    uint groups = nearWeight > 0.0 ? 4u : 1u;
    [loop] for (uint group = 0; group < groups; ++group) {
        float2 shift = groups == 1u ? float2(0, 0) : float2(group & 1u, group >> 1u) * 2.0 - 1.0;
        float2 center = (floor(pixel) + 1.0 + shift) / size;
        // Gather order is lower left, lower right, upper right, upper left.
        float4 visibility = samples.GatherRed(clampSampler, center);
        float4 depths = samples.GatherGreen(clampSampler, center);
        float4 dx = abs(shift.x + float4(0, 1, 1, 0) - offset.x);
        float4 dy = abs(shift.y + float4(1, 1, 0, 0) - offset.y);
        float4 spatial = saturate(1.0 - dx) * saturate(1.0 - dy);
        float4 support = 1.0 - smoothstep(1.5, 2.0, max(dx, dy));
        float4 weights = lerp(spatial, support / 16.0, nearWeight);
        weights *= 1.0 - smoothstep(tolerance, 3.0 * tolerance, abs(depths - metres));
        sum += dot(visibility, weights);
        total += dot(weights, float4(1, 1, 1, 1));
    }
    return (0.01 + sum) / (0.01 + total);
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
