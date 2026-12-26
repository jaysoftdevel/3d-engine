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
    threshold *= 1.0 - 0.24 * selective;
    // Let dimmer, antialiased LED edges enter the halo gradually. Scale
    // the whole knee down to zero with the threshold, so dark pixels can
    // never emit more light than they contain at the minimum setting.
    float knee = (0.26 + 0.18 * selective) * threshold;
    float soft = clamp(meter - threshold + knee, 0.0, 2.0 * knee);
    float excess = max(meter - threshold, soft * soft / max(0.00001, 4.0 * knee));
    float gain = excess / max(0.00001, meter);
    // Compress isolated white glints more than coloured emitters. One
    // common gain for RGB keeps the scattered light on the source hue.
    float shoulder = max(0.85, threshold * (1.82 + 6.75 * selective));
    return value * (gain / (1.0 + peak * gain / shoulder));
}
)
