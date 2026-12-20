JSD_EMISSION_TEXT(
float distantEmissionScale(float distanceSquared, float metresPerPixel, float presentationScale) {
    // Gradient sampling already integrates the projected footprint. A second
    // distance-driven mip ramp was averaging multiple floors together even
    // when the camera could still resolve the individual panes.
    float distant = smoothstep(55.0 * 55.0, 150.0 * 150.0, distanceSquared);
    float scale = 1.0 + distant * (presentationScale - 1.0);
    float unresolved = smoothstep(0.48, 2.8, metresPerPixel * scale);
    return scale * (1.0 + distant * (0.12 + 0.40 * unresolved));
}
)
