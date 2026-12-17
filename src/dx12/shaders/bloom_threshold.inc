// Extract highlights in exposure-relative units and retain their hue.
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
