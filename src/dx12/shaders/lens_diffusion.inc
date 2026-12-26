// Integrate a second, wider optical footprint over the prefiltered halo.
// Diametrically opposed pairs have a fixed centroid as the camera moves.
// Offset the two rings to avoid aliasing with thin horizontal strip lights.
JSD_DIFFUSION_TEXT(
JSD_LENS_COLOR lensDiffusion(JSD_LENS_SOURCE JSD_LENS_UV uv, JSD_LENS_UV stepSize, float quality) {
    JSD_LENS_COLOR center = JSD_LENS_TAP(uv);
    if (quality < 3.0) return center;
    JSD_LENS_UV v = JSD_LENS_UV(0.92387953, 0.38268343);
    JSD_LENS_COLOR inner = center * 0.0;
    for (int i = 0; i < 4; ++i) {
        // Interleave the footprints to fill in the gap between the core
        // and the wider veil. Opposite taps remain paired at each radius.
        float reach = (i == 0 || i == 2) ? 3.2 : 4.9;
        JSD_LENS_UV offset = v * (stepSize * reach);
        inner += JSD_LENS_TAP(uv + offset) + JSD_LENS_TAP(uv - offset);
        v = JSD_LENS_UV(v.x - v.y, v.x + v.y) * 0.70710678;
    }
    inner *= 0.125;
    if (quality < 4.0) return center * 0.76 + inner * 0.24;
    // The antireflection coating and sensor stack scatter slightly more
    // red over long distances. Preserve a uniform field in every channel.
    JSD_LENS_COLOR outer = center * 0.0;
    v = JSD_LENS_UV(1.0, 0.0);
    for (int j = 0; j < 9; ++j) {
        // Three overlapping, progressively dimmer hexagons suppress
        // detached rings around tiny lamps without additional samples.
        int band = j % 3;
        float reach = band == 0 ? 6.4 : (band == 1 ? 9.0 : 11.8);
        float weight = band == 0 ? 1.4 : (band == 1 ? 1.0 : 0.6);
        JSD_LENS_UV offset = v * stepSize * reach;
        outer += (JSD_LENS_TAP(uv + offset) + JSD_LENS_TAP(uv - offset)) * weight;
        v = v * 0.93969262 + JSD_LENS_UV(-v.y, v.x) * 0.34202014;
    }
    outer *= 1.0 / 18.0;
    JSD_LENS_COLOR farEnergy = JSD_LENS_COLOR(0.146, 0.116, 0.121);
    return center + (inner - center) * 0.298 + (outer - center) * farEnergy;
}
)
