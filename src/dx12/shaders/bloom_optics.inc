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
    // Redistribute a small part of the halo into longer optical wings. The
    // weights still sum to one, including for large saturated signs.
    JSD_BLOOM_UV nearGlare = pixel * JSD_BLOOM_UV(4.5 + 0.78 * quality, 1.15);
    JSD_BLOOM_UV farGlare = pixel * JSD_BLOOM_UV(8.7 + 1.73 * quality, -1.65);
    JSD_BLOOM_RGB wings = (JSD_BLOOM_SAMPLE(uv + nearGlare) + JSD_BLOOM_SAMPLE(uv - nearGlare)) * 0.029;
    wings += (JSD_BLOOM_SAMPLE(uv + farGlare) + JSD_BLOOM_SAMPLE(uv - farGlare)) * 0.011;
    return center * 0.26 + core * 0.125 + tail * 0.02 + wings;
}
)
