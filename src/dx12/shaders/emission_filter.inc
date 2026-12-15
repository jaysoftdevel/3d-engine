JSD_EMISSION_TEXT(
float distantEmissionScale(float distanceSquared) {
    // Filter subpixel panes and room detail before tonemapping and temporal resolve.
    return 1.0 + 1.4 * smoothstep(115.0 * 115.0, 380.0 * 380.0, distanceSquared) +
        3.6 * smoothstep(270.0 * 270.0, 1200.0 * 1200.0, distanceSquared);
}
)
