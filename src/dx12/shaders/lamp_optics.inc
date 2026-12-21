// Shared by the GL and DX12 particle passes. The footprint is in metres.
// Integrate the visible chord of a finite cone. The end caps are soft, the
// side fades with the squared radius and the apex is a finite diffuser.
JSD_LAMP_TEXT(
float lampScattering(JSD_LAMP_V3 ray, float sceneDistance, JSD_LAMP_V3 source,
                     JSD_LAMP_V3 beam, float startRadius, float endRadius) {
    float reach = max(0.001, length(beam));
    JSD_LAMP_V3 axis = beam / reach;
    float slope = (endRadius - startRadius) / reach;
    // Shift to the point on the ray nearest the emitter. This avoids
    // subtracting two city-scale squared distances on grazing rays.
    float origin = dot(ray, source);
    JSD_LAMP_V3 localRay = ray * origin - source;
    float height = dot(localRay, axis);
    float along = dot(ray, axis);
    float inverse = (along < 0.0 ? -1.0 : 1.0) / max(0.00001, abs(along));
    float capA = -height * inverse, capB = (reach - height) * inverse;
    float lo = max(-origin, min(capA, capB));
    float hi = min(sceneDistance - origin, max(capA, capB));
    if (hi <= lo) return 0.0;

    JSD_LAMP_V3 radial = localRay - height * axis;
    JSD_LAMP_V3 across = ray - along * axis;
    float width = startRadius + slope * height, growth = slope * along;
    float a = dot(across, across) - growth * growth;
    float b = dot(radial, across) - width * growth;
    float c = dot(radial, radial) - width * width;
    float det = b * b - a * c;
    if (det <= 0.0) return 0.0;
    // Stable roots of the cone wall, including rays parallel to a generator.
    float q = -b - (b < 0.0 ? -sqrt(det) : sqrt(det));
    float first = q / ((a < 0.0 ? -1.0 : 1.0) * max(0.0000001, abs(a)));
    float second = c / q;
    float smaller = min(first, second), larger = max(first, second);
    if (a >= 0.0) {
        lo = max(lo, smaller);
        hi = min(hi, larger);
    } else if (along > 0.0) lo = max(lo, larger);
    else hi = min(hi, smaller);
    if (hi <= lo) return 0.0;
    float mid = 0.5 * (hi + lo);
    float axial = height + mid * along;
    float radius = max(0.001, startRadius + slope * axial);
    JSD_LAMP_V3 r = (radial + across * mid) / radius;
    float profile = max(0.0, 1.0 - dot(r, r));
    float taper = 1.0 - smoothstep(0.28, 1.0, axial / reach);
    float opticalLength = min(1.7, (hi - lo) / (radius + 0.35));
    return opticalLength * profile * profile * taper / (1.0 + axial * 0.82);
}

// Circular diffraction halo with fine aperture rays. The whole response
// vanishes before the sprite edge, even with a very bright HDR lamp.
float lampDiffraction(JSD_LAMP_V2 uv, float pixelWidth) {
    float r2 = dot(uv, uv);
    float cutoff = 1.0 - smoothstep(0.52, 1.0, r2);
    float rayWidth = max(0.009, pixelWidth * 0.53);
    float horizontal = exp(-abs(uv.y) / rayWidth - abs(uv.x) * 3.1);
    float diagonal = exp(-abs(abs(uv.y) - abs(uv.x) * 1.732) / (2.0 * rayWidth) - r2 * 15.0);
    float ring = abs(r2 - 0.065);
    return cutoff * (0.32 * exp(-12.0 * r2) + 0.05 * exp(-ring * 90.0) +
        (horizontal + 0.31 * diagonal) * min(1.0, 0.012 / rayWidth));
}
)
