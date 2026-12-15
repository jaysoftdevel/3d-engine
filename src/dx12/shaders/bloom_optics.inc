// Shared linear-HDR highlight extraction and sensor bloom footprint.
JSD_BLOOM_TEXT(
JSD_BLOOM_RGB bloomHighlight(JSD_BLOOM_RGB value, float exposure, float threshold) {
    value = max(value, 0.0);
    float peak = max(value.r, max(value.g, value.b)) * exposure;
    float meter = max(dot(value, JSD_BLOOM_RGB(0.2126, 0.7152, 0.0722)) * exposure, 0.70 * peak);
    float knee = max(0.04, 0.18 * threshold);
    float soft = clamp(meter - threshold + knee, 0.0, 2.0 * knee);
    float gain = max(meter - threshold, soft * soft / (4.0 * knee)) / max(0.0001, meter);
    float shoulder = max(0.85, threshold * 2.2);
    return value * (gain / (1.0 + peak * gain / shoulder));
}
)

JSD_BLOOM_SCATTER_TEXT(
JSD_BLOOM_RGB bloomQuads(JSD_BLOOM_ARGUMENT JSD_BLOOM_UV uv, JSD_BLOOM_UV offset) {
    JSD_BLOOM_UV crossOffset = JSD_BLOOM_UV(offset.x, -offset.y);
    return JSD_BLOOM_SAMPLE(uv + offset) + JSD_BLOOM_SAMPLE(uv - offset) +
           JSD_BLOOM_SAMPLE(uv + crossOffset) + JSD_BLOOM_SAMPLE(uv - crossOffset);
}

JSD_BLOOM_RGB bloomScatter(JSD_BLOOM_ARGUMENT JSD_BLOOM_UV uv, JSD_BLOOM_UV pixel, float quality) {
    JSD_BLOOM_RGB center = JSD_BLOOM_SAMPLE(uv);
    JSD_BLOOM_RGB core = bloomQuads(JSD_BLOOM_PARAMETER uv, pixel * (0.90 + quality * 0.18));
    // Both footprints preserve flat-field radiance. The outer lobe adds soft veiling glare.
    if (quality < 2.0) return center * 0.36 + core * 0.16;
    JSD_BLOOM_UV wide = pixel * (2.35 + quality * 0.42);
    JSD_BLOOM_RGB tail = bloomQuads(JSD_BLOOM_PARAMETER uv, wide * 0.68) +
        JSD_BLOOM_SAMPLE(uv + JSD_BLOOM_UV(wide.x, 0.0)) + JSD_BLOOM_SAMPLE(uv - JSD_BLOOM_UV(wide.x, 0.0)) +
        JSD_BLOOM_SAMPLE(uv + JSD_BLOOM_UV(0.0, wide.y)) + JSD_BLOOM_SAMPLE(uv - JSD_BLOOM_UV(0.0, wide.y));
    return center * 0.28 + core * 0.135 + tail * 0.0225;
}
)
