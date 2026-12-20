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
        // Move energy into the outer wings without brightening broad surfaces.
        // Flat-field energy: 0.15 + 0.44 + 0.20 + 0.112 + 0.098.
        return center * 0.15 + core * 0.11 + tail * 0.025 + corona * 0.014 + flare * 1.225;
    }
    // Redistribute a small part of the halo into longer optical wings. The
    // weights still sum to one, including for large saturated signs.
    JSD_BLOOM_UV nearGlare = pixel * JSD_BLOOM_UV(4.5 + 0.78 * quality, 1.15);
    JSD_BLOOM_UV farGlare = pixel * JSD_BLOOM_UV(8.7 + 1.73 * quality, -1.65);
    JSD_BLOOM_RGB wings = (JSD_BLOOM_SAMPLE(uv + nearGlare) + JSD_BLOOM_SAMPLE(uv - nearGlare)) * 0.029;
    wings += (JSD_BLOOM_SAMPLE(uv + farGlare) + JSD_BLOOM_SAMPLE(uv - farGlare)) * 0.011;
    return center * 0.26 + core * 0.125 + tail * 0.02 + wings;
}

// Evaluate just once, in the first alpha texel of the half-size prefilter.
// Compare the four depth taps BEFORE filtering them. This integrates the open
// fraction of the disc across silhouettes without ever averaging distant depth
// with a foreground bridge. Resolved HDR light also tracks cloud transmission.
float solarVisibility(JSD_BLOOM_ARGUMENT JSD_BLOOM_DEPTH depthMap, JSD_BLOOM_UV depthSize,
                      JSD_BLOOM_UV jitter, JSD_BLOOM_VEC4 aperture, float aspect, float exposure) {
    JSD_BLOOM_UV edges = min(aperture.xy, 1.0 - aperture.xy);
    float fade = smoothstep(0.0, 0.045, min(edges.x, edges.y)) * aperture.w;
    if (fade <= 0.0) return 0.0;
    float light = 0.0;
    JSD_BLOOM_UV extent = JSD_BLOOM_UV(1.0 / aspect, 1.0) * (aperture.z * 0.42);
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            if (x*x + y*y > 5) continue;
            JSD_BLOOM_UV uv = aperture.xy + JSD_BLOOM_UV(float(x), float(y)) * extent;
            JSD_BLOOM_UV f = (uv + jitter) * depthSize - 0.5;
            f -= floor(f);
            JSD_BLOOM_VEC4 weights = JSD_BLOOM_VEC4(1.0-f.x, f.x, f.x, 1.0-f.x) *
                                      JSD_BLOOM_VEC4(f.y, f.y, 1.0-f.y, 1.0-f.y);
            float visible = dot(JSD_BLOOM_SKY(uv + jitter), weights);
            JSD_BLOOM_RGB radiance = JSD_BLOOM_SAMPLE(uv);
            float peak = max(radiance.r, max(radiance.g, radiance.b));
            light += visible * smoothstep(1.4, 7.5, peak);
        }
    }
    return fade * smoothstep(0.0, 0.86, light / 21.0) / (0.50 + 0.50 * exposure);
}

// The projected light and its reflections stay on the unjittered optical axis.
// All distances use viewport height so the lens retains its shape on ultrawide.
JSD_BLOOM_RGB solarFlare(JSD_BLOOM_UV uv, JSD_BLOOM_UV sunUV, JSD_BLOOM_RGB tint, float aspect) {
    JSD_BLOOM_UV scale = JSD_BLOOM_UV(aspect, 1.0);
    JSD_BLOOM_UV axis = (sunUV - 0.5) * scale;
    JSD_BLOOM_UV p = (uv - 0.5) * scale;
    JSD_BLOOM_UV d = p - axis;
    float r2 = dot(d, d);
    float veil = 3.8 / (1.0 + 2250.0 * r2) + 0.58 / (1.0 + 84.0 * r2);
    // Six diffraction rays with a softer horizontal streak.
    float diagonal = abs(0.8660254 * abs(d.x) - 0.5 * abs(d.y));
    float blade = min(abs(d.y), diagonal);
    float rays = 2.45 / ((1.0 + 96000.0 * blade * blade) * (1.0 + 205.0 * r2));
    float streak = 0.78 / (1.0 + 25.0 * d.x * d.x + 26000.0 * d.y * d.y);
    JSD_BLOOM_RGB glare = tint * (veil + rays + streak);
    // Internal reflections pick up a faint coating tint. Suppress overlapping
    // ghosts near the principal point, where they would obscure the road.
    JSD_BLOOM_UV a = p + axis * 0.57;
    JSD_BLOOM_UV b = p + axis * 1.18;
    JSD_BLOOM_UV c = p - axis * 0.31;
    float disc = 1.0 - smoothstep(0.00009, 0.00055, dot(a, a));
    float outer = dot(b, b);
    float rim = 1.0 - smoothstep(0.00015, 0.0024, abs(outer - 0.0040));
    float wash = 1.0 / (1.0 + 540.0 * dot(c, c));
    JSD_BLOOM_RGB ghosts = JSD_BLOOM_RGB(0.085, 0.26, 0.24) * disc +
                           JSD_BLOOM_RGB(0.046, 0.094, 0.13) * rim +
                           JSD_BLOOM_RGB(0.24, 0.145, 0.076) * wash;
    return glare + ghosts * tint * smoothstep(0.004, 0.061, dot(axis, axis));
}
)
