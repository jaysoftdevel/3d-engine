// Used by surface lighting and volumetric scattering on both backends.
JSD_LIGHT_TEXT(
float lightAngularWeight(int shape, JSD_LIGHT_VECTOR ray, JSD_LIGHT_VECTOR forward, float inner, float outer) {
    if ((shape & 1) == 0) return 1.0;
    float alignment = dot(ray, forward);
    if (alignment <= outer) return 0.0;
    int pattern = (shape >> 2) & 3;
    if (pattern == 0) return smoothstep(outer, inner, alignment);

    JSD_LIGHT_VECTOR right = normalize(JSD_LIGHT_VECTOR(forward.z, 0.0, -forward.x));
    float side = dot(ray, right) / alignment;
    float elevation = dot(ray, cross(forward, right)) / alignment;
    if (pattern == 3) {
        // The elongated pool follows the road. Stronger off-axis output covers
        // the gaps between masts with a single optic per carriageway.
        float along = abs(side);
        float pool = (1.0 - smoothstep(3.0, 12.5, along)) *
            (1.0 - smoothstep(0.35, 1.32, abs(elevation)));
        return pool * (0.44 + 2.02 * smoothstep(0.48, 3.65, along));
    }
    if (pattern == 2) {
        float width = 1.0 - smoothstep(0.048, 0.26, abs(side - 0.024));
        float top = 1.0 - smoothstep(-0.014, -0.0025, elevation);
        float reach = smoothstep(-0.25, -0.025, elevation);
        return width * top * reach;
    }

    // Each low-beam projector has a long hot core, broad shoulder and
    // diffuse foreground. Elliptical iso-intensity curves avoid hard corners.
    float focus = elevation * 1.25;
    float cutoff = -0.00725 + 0.0030 * smoothstep(0.04, 0.19, side) - 0.065 * side * side;
    float top = 1.0 - smoothstep(cutoff - 0.0075, cutoff + 0.006, focus);
    float coreX = (side - 0.015) * 13.2;
    float coreY = (focus + 0.026) * 22.0;
    float shoulderX = (side - 0.031) * 5.85;
    float shoulderY = (elevation + 0.065) * 10.1;
    float nearX = (side - 0.013) * 4.65;
    float nearY = (elevation + 0.156) * 11.0;
    float core = exp2(-coreX * coreX - coreY * coreY);
    float shoulder = exp2(-shoulderX * shoulderX - shoulderY * shoulderY);
    float fill = exp2(-nearX * nearX - nearY * nearY);
    float fringe = smoothstep(outer, outer + 0.042, alignment);
    return top * fringe * (1.055 * core + 0.285 * shoulder + 0.064 * fill);
}
)
