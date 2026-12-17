JSD_EMISSION_TEXT(
float distantEmissionScale(float distanceSquared, float metresPerPixel, float presentationScale) {
    // Broaden the footprint before tone mapping. Raking angles and lower
    // output resolution enlarge the projected pane or room footprint.
    float distanceFilter = 1.65 * smoothstep(77.0 * 77.0, 330.0 * 330.0, distanceSquared) +
        3.8 * smoothstep(270.0 * 270.0, 1150.0 * 1150.0, distanceSquared);
    float distant = smoothstep(55.0 * 55.0, 150.0 * 150.0, distanceSquared);
    float projectedFilter = 1.5 * distant * smoothstep(0.13, 0.84, metresPerPixel * presentationScale);
    float scale = 1.0 + distant * (presentationScale - 1.0);
    return scale * (1.0 + max(distanceFilter, projectedFilter));
}
)
