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

float4 projectedMotion(TemporalVertex input) {
    float depth = input.oldClip.w;
    float2 oldUv = input.oldClip.xy / max(depth, 1e-5) * float2(0.5, -0.5) + 0.5;
    float2 currentUv = input.surface.position.xy * sourceSize.zw - temporalOptions.xy;
    bool reusable = depth > 0.0 && instances[input.surface.instance].previousModel[3][3] != 0.0;
    // Near-zero motion survives 16-bit storage more precisely than absolute UV coordinates.
    return float4(reusable ? oldUv - currentUv : 0.0, reusable ? depth : 0.0, input.currentDepth);
}

float4 motionPs(TemporalVertex input) : SV_Target {
    return projectedMotion(input);
}

float4 motionMaskPs(TemporalVertex input, bool frontFace : SV_IsFrontFace) : SV_Target {
    cameraDepthPs(input.surface, frontFace);
    return projectedMotion(input);
}

float3 hdrEncode(float3 c) {
    c = max(0.0, c);
    return c / (1.0 + dot(c, float3(0.2126, 0.7152, 0.0722)));
}

float3 hdrDecode(float3 c) {
    return c / max(0.001, 1.0 - dot(c, float3(0.2126, 0.7152, 0.0722)));
}

float4 temporalPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    Texture2D<float4> motionImage = ResourceDescriptorHeap[temporalResources.x];
    float2 uv = input.uv + temporalOptions.xy;
    float4 current = image.SampleLevel(clampSampler, uv, 0);
    int2 size = int2(sourceSize.xy);
    int2 pixel = clamp(int2(floor(uv * sourceSize.xy)), 0, size - 1);
    float4 motion = motionImage.Load(int3(pixel, 0));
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
            float w = agreement * (x ? f.x : 1.0 - f.x) * (y ? f.y : 1.0 - f.y);
            saved += tap.rgb * w;
            confidence += w;
        }
    }
    if (confidence < 0.05) return result;

    float3 center = hdrEncode(current.rgb), lo = center, hi = center;
    float3 mean = 0.0, meanSquared = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            float3 tap = hdrEncode(image.SampleLevel(clampSampler, uv + float2(x, y) * sourceSize.zw, 0).rgb);
            lo = min(lo, tap);
            hi = max(hi, tap);
            mean += tap / 9.0;
            meanSquared += tap * tap / 9.0;
        }
    }
    float3 extent = 1.65 * sqrt(max(0.0, meanSquared - mean * mean)) + 0.005;
    float3 history = clamp(hdrEncode(saved / confidence), max(lo, mean - extent), min(hi, mean + extent));
    float velocity = length((input.uv - motion.xy) * displaySize.xy);
    float weight = temporalOptions.z * sqrt(confidence) / (1.0 + 0.047 * velocity);
    result.rgb = hdrDecode(lerp(center, history, weight));
    return result;
}
