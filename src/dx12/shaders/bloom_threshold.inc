// Extract highlights in exposure-relative units and retain their hue.
JSD_BLOOM_TEXT(
JSD_BLOOM_RGB bloomHighlight(JSD_BLOOM_RGB value, float exposure, float threshold) {
    value = max(value, 0.0);
    float peak = max(value.r, max(value.g, value.b)) * exposure;
    // Narrow-band lamps can be bright in just one channel. Admit those
    // sources earlier while keeping the knee for neutral diffuse surfaces.
    float floorLight = min(value.r, min(value.g, value.b)) * exposure;
    float chroma = (peak - floorLight) / max(peak, 0.0001);
    float luminance = dot(value, JSD_BLOOM_RGB(0.2126, 0.7152, 0.0722)) * exposure;
    float meter = max(luminance, (0.72 + 0.26 * chroma) * peak);
    // A neon tube or LED may occupy only a fraction of a downsample
    // footprint. Lower its onset without admitting pale walls or cloud.
    float selective = smoothstep(0.24, 0.85, chroma);
    threshold *= 1.0 - 0.21 * selective;
    float knee = max(0.04, (0.24 + 0.15 * chroma) * threshold);
    float soft = clamp(meter - threshold + knee, 0.0, 2.0 * knee);
    float gain = max(meter - threshold, soft * soft / (4.0 * knee)) / max(0.0001, meter);
    float shoulder = max(0.85, threshold * (1.96 + 5.84 * selective));
    return value * (gain / (1.0 + peak * gain / shoulder));
}
)
