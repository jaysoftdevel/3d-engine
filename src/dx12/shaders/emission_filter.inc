JSD_EMISSION_TEXT(
float distantEmissionScale(float distanceSquared) {
    // Filter subpixel panes and room detail before tonemapping and temporal resolve.
    return 1.0 + 1.7 * smoothstep(130.0 * 130.0, 510.0 * 510.0, distanceSquared) +
        4.2 * smoothstep(365.0 * 365.0, 1520.0 * 1520.0, distanceSquared);
}
)
