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

    // Project the middle of the low-beam cutoff 25% farther down the road.
    // Leave the close fill alone. A broader penumbra softens the transition
    // and a little extra axial intensity offsets the longer grazing path.
    float focus = elevation * 1.25;
    float cutoff = -0.00725 + 0.0030 * smoothstep(0.04, 0.19, side);
    float top = 1.0 - smoothstep(cutoff - 0.00575, cutoff + 0.00575, focus);
    float throwGain = 1.0 + 0.58 * smoothstep(-0.066, -0.020, focus);
    float distanceLobe = (1.0 - smoothstep(0.024, 0.128, abs(side - 0.015))) *
        smoothstep(-0.095, -0.024, elevation) * throwGain;
    float shoulderLobe = (1.0 - smoothstep(0.093, 0.31, abs(side - 0.037))) *
        smoothstep(-0.21, -0.058, elevation);
    float foreground = (1.0 - smoothstep(0.102, 0.37, abs(side - 0.019))) *
        smoothstep(-0.37, -0.15, elevation) * (1.0 - smoothstep(-0.10, -0.028, elevation));
    return top * (0.66 * distanceLobe + 0.28 * shoulderLobe + 0.064 * foreground);
}
)
