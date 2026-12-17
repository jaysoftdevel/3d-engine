JSD_EMISSION_TEXT(
float distantEmissionScale(float distanceSquared) {
    // Filter subpixel panes and room detail before tonemapping and temporal resolve.
    return 1.0 + 1.65 * smoothstep(77.0 * 77.0, 330.0 * 330.0, distanceSquared) +
        3.8 * smoothstep(270.0 * 270.0, 1150.0 * 1150.0, distanceSquared);
}
)
