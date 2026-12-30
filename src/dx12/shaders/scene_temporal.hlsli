struct TemporalVertex {
    SceneVertex surface;
    float4 oldClip : TEXCOORD6;
    float currentDepth : TEXCOORD7;
};

TemporalVertex motionVs(VertexInput input, uint instanceID : SV_InstanceID) {
    TemporalVertex result;
    result.surface = sceneVs(input, instanceID);
    Instance d = instances[result.surface.instance];
    float3 animatedOffset = result.surface.world - mul(d.model, float4(result.surface.local, 1)).xyz;
    float3 oldWorld = mul(d.previousModel, float4(result.surface.local, 1)).xyz + animatedOffset;
    result.oldClip = mul(previousViewProjection, float4(oldWorld, 1));
    result.currentDepth = result.surface.position.w;
    return result;
}

// The motion prepass only needs the two clip positions. Keep the full
// varying set for masked surfaces and the fused color+motion pipelines.
struct SolidMotionVertex {
    float4 position : SV_Position;
    float4 history : TEXCOORD0;  // previous x, y, w and current w
};

SolidMotionVertex solidMotionVs(VertexInput input, uint instanceID : SV_InstanceID) {
    TemporalVertex full = motionVs(input, instanceID);
    SolidMotionVertex result;
    result.position = full.surface.position;
    // History validity is constant across the instance. Invalid history
    // has zero previous depth at all three vertices, including after clipping.
    bool valid = instances[full.surface.instance].previousModel[3][3] != 0.0;
    result.history = float4(valid ? full.oldClip.xyw : float3(0, 0, 0), full.currentDepth);
    return result;
}

float4 motionVector(float2 position, float3 oldXYW, float currentDepth, bool valid) {
    float depth = oldXYW.z;
    float2 oldUv = oldXYW.xy / max(depth, 1e-5) * float2(0.5, -0.5) + 0.5;
    float2 currentUv = position * sourceSize.zw - temporalOptions.xy;
    bool reusable = depth > 0.0 && valid;
    // Near-zero motion survives 16-bit storage more precisely than absolute UV coordinates.
    return float4(reusable ? oldUv - currentUv : 0.0, reusable ? depth : 0.0, currentDepth);
}

float4 projectedMotion(TemporalVertex input) {
    return motionVector(input.surface.position.xy, input.oldClip.xyw, input.currentDepth,
                        instances[input.surface.instance].previousModel[3][3] != 0.0);
}

[earlydepthstencil]
float4 motionPs(SolidMotionVertex input) : SV_Target {
    return motionVector(input.position.xy, input.history.xyz, input.history.w, true);
}

float4 motionMaskPs(TemporalVertex input, bool frontFace : SV_IsFrontFace) : SV_Target {
    cameraDepthPs(input.surface, frontFace);
    return projectedMotion(input);
}

struct TemporalColorOutput {
    float4 color : SV_Target0;
    float4 motion : SV_Target1;
};

struct TemporalReflectionOutput {
    float4 color : SV_Target0;
    uint2 surface : SV_Target1;
    float4 motion : SV_Target2;
};

template<bool Cutout>
TemporalColorOutput shadeTemporalColor(TemporalVertex input, bool frontFace) {
    TemporalColorOutput result;
    uint2 unused;
    result.color = shadeScene<Cutout, false>(input.surface, frontFace, unused);
    result.motion = projectedMotion(input);
    return result;
}

template<bool Cutout>
TemporalReflectionOutput shadeTemporalReflection(TemporalVertex input, bool frontFace) {
    TemporalReflectionOutput result;
    result.color = shadeScene<Cutout, true>(input.surface, frontFace, result.surface);
    result.motion = projectedMotion(input);
    return result;
}

[earlydepthstencil]
TemporalColorOutput temporalScenePs(TemporalVertex input, bool frontFace : SV_IsFrontFace) {
    return shadeTemporalColor<false>(input, frontFace);
}

TemporalColorOutput temporalSceneMaskPs(TemporalVertex input, bool frontFace : SV_IsFrontFace) {
    return shadeTemporalColor<true>(input, frontFace);
}

[earlydepthstencil]
TemporalReflectionOutput temporalReflectionSurfacePs(TemporalVertex input, bool frontFace : SV_IsFrontFace) {
    return shadeTemporalReflection<false>(input, frontFace);
}

TemporalReflectionOutput temporalReflectionSurfaceMaskPs(TemporalVertex input, bool frontFace : SV_IsFrontFace) {
    return shadeTemporalReflection<true>(input, frontFace);
}

float3 temporalColor(float3 rgb) {
    rgb = max(0.0, rgb);
    rgb /= 1.0 + dot(rgb, float3(0.2126, 0.7152, 0.0722));
    // Keep brightness and chroma separate when bounding the history.
    return float3(dot(rgb, float3(0.25, 0.5, 0.25)), (rgb.r - rgb.b) * 0.5,
        rgb.g * 0.5 - (rgb.r + rgb.b) * 0.25);
}

float3 temporalRadiance(float3 color) {
    float3 rgb = max(0.0, color.x + float3(color.y - color.z, color.z, -color.y - color.z));
    return rgb / max(0.001, 1.0 - dot(rgb, float3(0.2126, 0.7152, 0.0722)));
}

void accumulateTemporalBounds(Texture2D<float4> image, int2 pixel, int2 size, float3 center,
                              inout float3 low, inout float3 high, inout float3 sum, inout float3 squared) {
    float4 tap = image.Load(int3(clamp(pixel, 0, size - 1), 0));
    // The alpha flag marks transparent content that shouldn't prolong older lighting.
    float3 value = tap.a >= 0.995 ? temporalColor(tap.rgb) : center;
    low = min(low, value);
    high = max(high, value);
    sum += value;
    squared += value * value;
}

float3 clipTemporalHistory(float3 history, float3 current, float3 low, float3 high) {
    float3 offset = history - current;
    float3 room = lerp(current - low, high - current, step(0.0, offset));
    float3 fraction = saturate(room / max(abs(offset), 0.00001));
    // Ignore axes with no movement so a constant channel can't block the other two.
    fraction = lerp(fraction, 1.0, 1.0 - step(0.00001, abs(offset)));
    return current + offset * min(fraction.x, min(fraction.y, fraction.z));
}

float4 temporalPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    Texture2D<float4> motionImage = ResourceDescriptorHeap[temporalResources.x];
    float2 uv = input.uv + temporalOptions.xy;
    float4 current = image.SampleLevel(clampSampler, uv, 0);
    if (upVector.w > 1.1) current.rgb = resolveHdr(image, uv, displaySize.zw);
    int2 size = int2(sourceSize.xy);
    int2 pixel = clamp(int2(floor(uv * sourceSize.xy)), 0, size - 1);
    float4 motion = motionImage.Load(int3(pixel, 0));
    bool detailed = temporalResources.w == 2u;
    float separation = 0.0;
    [branch] if (detailed && motion.w > 0.0) {
        // At a moving silhouette even nearly coplanar surfaces can have
        // different velocities. Compare only the contributing samples.
        float2 footprint = uv * sourceSize.xy - 0.5;
        int2 origin = int2(floor(footprint));
        float2 phase = frac(footprint);
        [unroll] for (int j = 0; j < 2; ++j) {
            [unroll] for (int i = 0; i < 2; ++i) {
                float4 neighbor = motionImage.Load(int3(clamp(origin + int2(i, j), 0, size - 1), 0));
                float w = (i != 0 ? phase.x : 1.0 - phase.x) * (j != 0 ? phase.y : 1.0 - phase.y);
                float2 neighborVelocity = neighbor.w > 0.0 && neighbor.z > 0.0 ? neighbor.xy : float2(0, 0);
                float2 delta = (neighborVelocity - motion.xy) * sourceSize.xy;
                float conflict = smoothstep(0.36, 9.0, dot(delta, delta));
                separation = max(separation, conflict * smoothstep(0.005, 0.2, w));
            }
        }
    }
    motion.xy += input.uv;
    // The sky stores zero depth. Project a direction to retain only rotational motion.
    if (motion.w <= 0.0) {
        float4 p = mul(inverseViewProjection, float4(uv * float2(2, -2) + float2(-1, 1), 0.1, 1));
        float3 ray = normalizeOr(p.xyz / max(p.w, 1e-5) - eyeTime.xyz, float3(0, 0, -1));
        float4 oldClip = mul(previousViewProjection, float4(ray, 0));
        motion.xy = oldClip.xy / max(oldClip.w, 1e-5) * float2(0.5, -0.5) + 0.5;
        motion.z = oldClip.w > 0.0 ? 0.0 : -1.0;
    }
    float4 result = float4(current.rgb, current.a < 0.995 ? -1.0 : motion.w);
    [branch] if (temporalResources.y == noImage || motion.z < 0.0 || (motion.w > 0.0 && motion.z <= 0.0) ||
        any(motion.xy < 0.0) || any(motion.xy > 1.0) || current.a < 0.995)
        return result;

    Texture2D<float4> previous = ResourceDescriptorHeap[temporalResources.y];
    int2 display = int2(displaySize.xy);
    float2 p = motion.xy * displaySize.xy - 0.5;
    int2 base = int2(floor(p));
    float2 f = frac(p);
    float depthLimit = max(0.055, motion.z * 0.013);
    float3 saved = 0.0;
    float confidence = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            float4 tap = previous.Load(int3(clamp(base + int2(x, y), 0, display - 1), 0));
            float agreement = motion.w <= 0.0 ? float(tap.a == 0.0) :
                float(tap.a > 0.0) * (1.0 - smoothstep(depthLimit, depthLimit * 2.0, abs(tap.a - motion.z)));
            float w = agreement * (x != 0 ? f.x : 1.0 - f.x) * (y != 0 ? f.y : 1.0 - f.y);
            // Bound each sample before filtering to limit the spatial
            // influence of a barely covered HDR lamp or illuminated sign.
            saved += (detailed ? temporalColor(tap.rgb) : tap.rgb) * w;
            confidence += w;
        }
    }
    if (confidence < 0.05) return result;

    float3 center = temporalColor(current.rgb), low = center, high = center;
    float3 sum = 0.0, squared = 0.0;
    const int2 cardinal[5] = {int2(0, 0), int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    [unroll] for (int i = 0; i < 5; ++i)
        accumulateTemporalBounds(image, pixel + cardinal[i], size, center, low, high, sum, squared);
    float count = 5.0;
    // Inspect the corners only near contrast edges, where diagonal fences, markings and
    // highlights can fall between the cardinal samples.
    [branch] if (high.x - low.x > 0.045 || any(high.yz - low.yz > 0.055)) {
        [unroll] for (int y = -1; y <= 1; y += 2) {
            [unroll] for (int x = -1; x <= 1; x += 2)
                accumulateTemporalBounds(image, pixel + int2(x, y), size, center, low, high, sum, squared);
        }
        count = 9.0;
    }
    float3 mean = sum / count;
    float3 extent = lerp(1.65, 0.96, separation) * sqrt(max(0.0, squared / count - mean * mean)) + 0.004;
    low = min(center, max(low, mean - extent));
    high = max(center, min(high, mean + extent));
    float3 oldColor = detailed ? saved / confidence : temporalColor(saved / confidence);
    float3 history = clipTemporalHistory(oldColor, center, low, high);
    float velocity = length((input.uv - motion.xy) * displaySize.xy);
    float correction = abs(oldColor.x - history.x) / max(0.045, max(center.x, history.x));
    float agreement = 1.0 - smoothstep(0.14, 0.62, correction);
    float movingEdge = smoothstep(0.72, 5.0, velocity) * smoothstep(0.09, 0.31, high.x - low.x);
    agreement *= 1.0 - 0.50 * movingEdge * smoothstep(0.08, 0.38, abs(oldColor.x - center.x));
    if (detailed) {
        float tintChange = length(oldColor.yz - history.yz);
        agreement *= (1.0 - 0.84 * separation) * (1.0 - smoothstep(0.035, 0.22, tintChange));
    }
    float weight = temporalOptions.z * sqrt(confidence) * agreement / (1.0 + 0.047 * velocity);
    result.rgb = temporalRadiance(lerp(center, history, weight));
    return result;
}
