// NGX needs current-to-previous motion in pixels, excluding camera jitter.
// Keep this separate from the engine's RGBA motion and depth history.
float2 dlssMotionPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> vectors = ResourceDescriptorHeap[temporalResources.x];
    float4 motion = vectors.Load(int3(int2(input.position.xy), 0));
    float2 delta = motion.xy;
    if (motion.w <= 0.0) {
        // The background is infinitely distant, so drop camera translation.
        float4 p = mul(inverseViewProjection, float4(input.uv * float2(2, -2) + float2(-1, 1), 0.1, 1));
        float3 ray = normalizeOr(p.xyz / max(p.w, 1e-5) - eyeTime.xyz, float3(0, 0, -1));
        float4 oldClip = mul(previousViewProjection, float4(ray, 0));
        if (oldClip.w <= 1e-5) return 0.0;
        float2 oldUv = oldClip.xy / oldClip.w * float2(0.5, -0.5) + 0.5;
        delta = oldUv - (input.uv - temporalOptions.xy);
    }
    // A point crossing behind the camera can overflow the half-float target.
    return all(isfinite(delta)) ? clamp(delta * sourceSize.xy, -65504.0, 65504.0) : 0.0;
}

float4 dlssPublishPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> resolved = ResourceDescriptorHeap[temporalResources.z];
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    Texture2D<float4> vectors = ResourceDescriptorHeap[temporalResources.x];
    float3 color = resolved.Load(int3(int2(input.position.xy), 0)).rgb;
    float2 uv = input.uv + temporalOptions.xy;
    int2 pixel = clamp(int2(uv * sourceSize.xy), 0, int2(sourceSize.xy) - 1);
    float4 motion = vectors.Load(int3(pixel, 0));
    float4 current = image.SampleLevel(clampSampler, uv, 0);
    // Keep reactive particles and newly visible instances from inheriting
    // trails. Restore the history depth convention for post effects and TAA.
    bool reactive = current.a < 0.995;
    bool newlyVisible = temporalResources.y != noImage && motion.w > 0.0 && motion.z <= 0.0;
    if (reactive || newlyVisible || !all(isfinite(color)))
        color = current.rgb;
    return float4(clamp(color, 0.0, 65504.0), reactive ? -1.0 : motion.w);
}
