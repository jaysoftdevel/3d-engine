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

// Area bit + KHR photometry, excluding directional sources. Zero spans
// remain exact KHR point/spot lights. Spans are world-space half vectors.
bool isRibbonLight(int shape) { return (shape & (64 | 32 | 2)) == (32 | 2); }

// One BRDF per strip. Project along the optical axis on raked lenses, so
// even a narrow spot illuminates the full length of the guide up close.
// Beyond eight aperture diagonals use the exact authored cone and power.
JSD_LIGHT_VECTOR ribbonReceiverVector(int shape, JSD_LIGHT_VECTOR centerRay, JSD_LIGHT_VECTOR axis,
    JSD_LIGHT_VECTOR span, JSD_LIGHT_VECTOR crossSpan, out float correction) {
    float a = dot(span, span);
    float b = dot(crossSpan, crossSpan);
    float center2 = dot(centerRay, centerRay);
    float far2 = 256.0 * (a + b);
    correction = 1.0;
    if (center2 >= far2) return centerRay;
    JSD_LIGHT_VECTOR onPlane = centerRay;
    if ((shape & 1) != 0) {
        JSD_LIGHT_VECTOR plane = cross(span, crossSpan);
        float denom = dot(plane, axis);
        if (denom * denom > 0.0004 * dot(plane, plane))
            onPlane -= axis * (dot(plane, centerRay) / denom);
    }
    JSD_LIGHT_VECTOR shift = span * clamp(dot(onPlane, span) / a, -1.0, 1.0) +
        crossSpan * clamp(dot(onPlane, crossSpan) / max(b, 1.e-10), -1.0, 1.0);
    float nearWeight = 1.0 - smoothstep(0.0, far2, center2);
    JSD_LIGHT_VECTOR result = centerRay - shift * nearWeight;
    // Replace the point singularity by the geometric mean of the two
    // spreading terms. Use the same fade for angular and distance response.
    float d2 = dot(result, result);
    float spread = d2 / max(sqrt((d2 + a) * (d2 + b)), 1.e-10);
    correction = 1.0 + nearWeight * (spread - 1.0);
    return result;
}

// Specular response uses the full aperture, independently of the diffuse
// vector. Closest point to a reflected ray on a rectangle or a segment.
JSD_LIGHT_VECTOR emitterHighlight(JSD_LIGHT_VECTOR offset, JSD_LIGHT_VECTOR ray,
    JSD_LIGHT_VECTOR span, JSD_LIGHT_VECTOR crossSpan) {
    float spanSquared = dot(span, span);
    float crossSquared = dot(crossSpan, crossSpan);
    if (crossSquared >= 1.e-6) {
        JSD_LIGHT_VECTOR plane = cross(span, crossSpan);
        float denominator = dot(plane, ray);
        if (abs(denominator) > length(plane) * 0.02) {
            float distanceMetres = dot(plane, offset) / denominator;
            if (distanceMetres > 0.0) {
                JSD_LIGHT_VECTOR displacement = ray * distanceMetres - offset;
                return offset + span * clamp(dot(displacement, span) / spanSquared, -1.0, 1.0) +
                    crossSpan * clamp(dot(displacement, crossSpan) / crossSquared, -1.0, 1.0);
            }
        }
    }
    float along = dot(span, ray);
    float t = (along * max(dot(offset, ray), 0.0) - dot(span, offset)) / max(spanSquared - along * along, 1.e-6);
    return offset + span * clamp(t, -1.0, 1.0);
}

// Applied only to dipped vehicle lights, after the common distance law.
float lowBeamRangeWeight(float distance2, float radiusMetres) {
    float roll = 1.0 / (1.0 + distance2 / (55.0 * 55.0));
    if (radiusMetres <= 0.0) return roll;
    float q = distance2 / (radiusMetres * radiusMetres);
    return roll * (1.0 - smoothstep(0.0625, 1.0, q));
}

float lightAngularWeight(int shape, JSD_LIGHT_VECTOR ray, JSD_LIGHT_VECTOR forward, float inner, float outer,
    float distance2, float radiusMetres) {
    if ((shape & 1) == 0) return 1.0;
    float alignment = dot(ray, forward);
    if (alignment <= outer) return 0.0;
    int pattern = (shape >> 2) & 3;
    if (pattern == 0) {
        if ((shape & 32) == 0) return smoothstep(outer, inner, alignment);
        float t = clamp((alignment-outer) / max(inner-outer,1.e-7),0.0,1.0);
        return t*t;
    }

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
    // The projected lateral coordinate gives a broad band on the road
    // independent of the shallow upper cutoff. Only feather the last few
    // degrees against the conservative cone. Mirror in frontier/punctual.hpp.
    float flank = side * side;
    float rim2 = outer * outer;
    float lateral2 = flank * rim2 / max(0.0001, 1.0 - rim2);
    float shoulder = (1.0 - smoothstep(0.0, 1.0, lateral2)) / (1.0 + 4.5 * flank);
    float edge = smoothstep(outer, outer + 0.025, alignment);
    float cutoff = -0.005 + 0.003 * smoothstep(0.04, 0.19, side) - 0.007 * flank;
    float top = 1.0 - smoothstep(cutoff - 0.012, cutoff + 0.008, elevation);
    float slope = (elevation + 0.011) * 29.0;
    float vertical = 1.0 / (1.0 + slope * slope);
    // Smooth foreground spill, bounded even close to the housing.
    float apron = 0.038 / (1.0 + 25.0 * elevation * elevation);
    return top * edge * shoulder * vertical * (0.962 * vertical + apron) *
        lowBeamRangeWeight(distance2, radiusMetres);
}
)
