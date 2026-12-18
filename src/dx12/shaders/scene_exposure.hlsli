static const float3 exposureLuma = float3(0.2126, 0.7152, 0.0722);
static const float2 exposureTileGrid = float2(12.0, 8.0);

float4 luminanceTilesPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> hdr = ResourceDescriptorHeap[resources.z];
    float sum = 0.0, weights = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            float2 uv = input.uv + float2(x, y) * (0.32 / exposureTileGrid);
            float luminance = clamp(dot(hdr.SampleLevel(clampSampler, uv, 0).rgb, exposureLuma), 0.0075, 12.0);
            // Thin bright signs and open sky should not drive exposure for nearby surfaces.
            float weight = 1.0 - 0.76 * smoothstep(0.66, 6.0, luminance);
            if (sceneFeatures.x != noImage) {
                Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
                uint width, height;
                depth.GetDimensions(width,height);
                int2 pixel = clamp(int2(uv * float2(width,height)),0,int2(width,height)-1);
                if (depth.Load(int3(pixel,0)) <= 0.0) weight *= 0.26;
            }
            sum += weight * log2(luminance);
            weights += weight;
        }
    }
    return float4(sum / max(0.001, weights), weights / 9.0, 0.0, 1.0);
}

float4 exposureMeterPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> tiles = ResourceDescriptorHeap[exposureResources.y];
    float logLuminance = 0.0, total = 0.0;
    [unroll] for (int y = 0; y < 5; ++y) {
        [unroll] for (int x = 0; x < 7; ++x) {
            float2 uv = (float2(x, y) + 0.5) / float2(7.0, 5.0);
            float2 offset = uv - float2(0.5, 0.60);
            float weight = 0.25 + 0.75 * exp(-4.2 * dot(offset, offset));
            float2 tile = tiles.SampleLevel(clampSampler, uv, 0).rg;
            weight *= tile.g;
            logLuminance += weight * tile.r;
            total += weight;
        }
    }
    float average = logLuminance / total;
    float ev = clamp(log2(horizonDirection.w) - average, exposureControls.y, exposureControls.z);
    if (exposureResources.x != noImage) {
        Texture2D<float4> history = ResourceDescriptorHeap[exposureResources.x];
        float2 previous = history.Load(int3(0, 0, 0)).rg;
        float rate = exposureControls.x * (ev < previous.x ? 1.35 : 0.70);
        float weight = 1.0 - exp(-rate);
        ev = clamp(lerp(previous.x, ev, weight), exposureControls.y, exposureControls.z);
        average = lerp(previous.y, average, weight);
    }
    return float4(ev, average, 0.0, 1.0);
}

float effectiveExposure() {
    if ((exposureResources.z & 1u) == 0 || exposureResources.x == noImage) return outputOptions.x;
    Texture2D<float4> meter = ResourceDescriptorHeap[exposureResources.x];
    return outputOptions.x * exp2(meter.Load(int3(0, 0, 0)).r);
}

float localExposureAt(float2 uv, float3 hdr, float exposure) {
    if ((exposureResources.z & 2u) == 0 || exposureResources.x == noImage) return 1.0;
    Texture2D<float4> meter = ResourceDescriptorHeap[exposureResources.x];
    Texture2D<float4> tiles = ResourceDescriptorHeap[exposureResources.y];
    float relative = meter.Load(int3(0, 0, 0)).g - tiles.SampleLevel(clampSampler, uv, 0).r;
    float luma = dot(hdr, exposureLuma) * exposure;
    float weight = 1.0 - smoothstep(0.22, 1.65, luma);
    // Keep near-black trim black at Ultra, even beside a bright sign.
    if (effects.w >= 4.0) weight *= smoothstep(0.001, 0.016, luma);
    return exp2(clamp(relative, -0.55, 1.36) * exposureControls.w * weight);
}
