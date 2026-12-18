// Quarter-resolution lens scatter after HDR highlight extraction.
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
    if (quality < 3.0) return center * 0.28 + core * 0.135 + tail * 0.0225;
    if (quality >= 4.0) {
        // Eight off-axis samples close the gaps between cardinal and
        // diagonal rays. Spread the horizontal flare over a continuous
        // series of bilinear footprints instead of two displaced ghosts.
        JSD_BLOOM_RGB corona = bloomQuads(JSD_BLOOM_PARAMETER uv, pixel * JSD_BLOOM_UV(5.45, 2.26)) +
                              bloomQuads(JSD_BLOOM_PARAMETER uv, pixel * JSD_BLOOM_UV(2.26, 5.45));
        JSD_BLOOM_UV a = pixel * JSD_BLOOM_UV(5.5, 0.30);
        JSD_BLOOM_UV b = pixel * JSD_BLOOM_UV(7.5, -0.25);
        JSD_BLOOM_UV c = pixel * JSD_BLOOM_UV(9.5, 0.15);
        JSD_BLOOM_UV d = pixel * JSD_BLOOM_UV(11.5, -0.10);
        JSD_BLOOM_RGB flare = (JSD_BLOOM_SAMPLE(uv + a) + JSD_BLOOM_SAMPLE(uv - a)) * 0.016;
        flare += (JSD_BLOOM_SAMPLE(uv + b) + JSD_BLOOM_SAMPLE(uv - b)) * 0.012;
        flare += (JSD_BLOOM_SAMPLE(uv + c) + JSD_BLOOM_SAMPLE(uv - c)) * 0.008;
        flare += (JSD_BLOOM_SAMPLE(uv + d) + JSD_BLOOM_SAMPLE(uv - d)) * 0.004;
        // Flat-field energy: 0.18 + 0.48 + 0.18 + 0.08 + 0.08.
        return center * 0.18 + core * 0.12 + tail * 0.0225 + corona * 0.01 + flare;
    }
    // Redistribute a small part of the halo into longer optical wings. The
    // weights still sum to one, including for large saturated signs.
    JSD_BLOOM_UV nearGlare = pixel * JSD_BLOOM_UV(4.5 + 0.78 * quality, 1.15);
    JSD_BLOOM_UV farGlare = pixel * JSD_BLOOM_UV(8.7 + 1.73 * quality, -1.65);
    JSD_BLOOM_RGB wings = (JSD_BLOOM_SAMPLE(uv + nearGlare) + JSD_BLOOM_SAMPLE(uv - nearGlare)) * 0.029;
    wings += (JSD_BLOOM_SAMPLE(uv + farGlare) + JSD_BLOOM_SAMPLE(uv - farGlare)) * 0.011;
    return center * 0.26 + core * 0.125 + tail * 0.02 + wings;
}
)
