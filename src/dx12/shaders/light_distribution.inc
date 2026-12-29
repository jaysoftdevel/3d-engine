// Used by surface lighting and volumetric scattering on both backends.
JSD_LIGHT_TEXT(
// KHR_lights_punctual. Radius zero is an omitted range. Directional
// lights deliver lux at the receiver regardless of the node translation.
JSD_LIGHT_VECTOR receiverToLight(int shape,JSD_LIGHT_VECTOR difference,JSD_LIGHT_VECTOR axis) {
    return (shape & 64) != 0 ? -axis : difference;
}
float punctualAttenuation(int shape, float distance2, float radiusMetres) {
    if ((shape & 64) != 0) return 1.0;
    float q = radiusMetres > 0.0 ? distance2 / (radiusMetres * radiusMetres) : 0.0;
    return max(0.0, 1.0 - q*q) / max(distance2, 1.e-10);
}

float lightAngularWeight(int shape, JSD_LIGHT_VECTOR ray, JSD_LIGHT_VECTOR forward, float inner, float outer) {
    if ((shape & 1) == 0) return 1.0;
    float alignment = dot(ray, forward);
    if (alignment <= outer) return 0.0;
    if ((shape & 32) != 0) {
        float t = clamp((alignment-outer) / max(inner-outer,1.e-7),0.0,1.0);
        return t*t;
    }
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
    // Keep two resolvable footprints in the first few car lengths.
    // Farther out, widen both cores towards the cutoff so the driver
    // retains continuous illumination between them on a straight road.
    float foreground = 1.0 - smoothstep(-0.049, -0.010, focus);
    float coreX = (side - 0.003) * (18.0 + 16.0 * foreground);
    float coreY = (focus + 0.029) * 22.0;
    float shoulderX = (side - 0.008) * (7.5 + 6.5 * foreground);
    float shoulderY = (elevation + 0.063) * 11.0;
    float nearX = side * 8.3;
    float nearY = (elevation + 0.143) * 12.0;
    float core = exp2(-coreX * coreX - coreY * coreY);
    float shoulder = exp2(-shoulderX * shoulderX - shoulderY * shoulderY);
    float fill = exp2(-nearX * nearX - nearY * nearY);
    float fringe = smoothstep(outer, outer + 0.042, alignment);
    return top * fringe * (1.16 * core + 0.38 * shoulder + 0.090 * fill);
}
)
