// Shared linear-light response for the GL forward/composite and DX12 scene paths.
JSD_RESPONSE_TEXT(
float pow5Unit(float x) {
    float x2 = x * x;
    return x2 * x2 * x;
}

// Karis' analytic split-sum approximation for GGX with Schlick Fresnel.
// A local probe or an analytic sky still needs angular integration even
// when no panoramic image (and hence no precomputed DFG table) is bound.
JSD_RESPONSE_PAIR integratedGGX(float nv, float rough) {
    float width = 1.0 - rough;
    float grazing = min(width * width, exp2(-9.28 * nv)) * width + (0.0425 - 0.0275 * rough);
    float scale = 1.04 - 0.572 * rough - 1.04 * grazing;
    float bias = 1.04 * grazing + 0.022 * rough - 0.04;
    return JSD_RESPONSE_PAIR(clamp(scale, 0.0, 1.0), clamp(bias, 0.0, 1.0));
}

JSD_RESPONSE_VECTOR reflectedEnergy(JSD_RESPONSE_VECTOR f0, JSD_RESPONSE_PAIR dfg) {
    // Restore energy lost to repeated microfacet scattering. The cosine
    // weighted average of Schlick's fifth power over a hemisphere is 1/21.
    float missing = clamp(1.0 - dfg.x - dfg.y, 0.0, 1.0);
    JSD_RESPONSE_VECTOR singleBounce = f0 * dfg.x + dfg.y;
    JSD_RESPONSE_VECTOR average = f0 + (1.0 - f0) * (1.0 / 21.0);
    return min(singleBounce / max(1.0 - missing * average, JSD_RESPONSE_VECTOR(0.001, 0.001, 0.001)),
               JSD_RESPONSE_VECTOR(1.0, 1.0, 1.0));
}

// Height-correlated Smith masking times the projected source area.
float smithProjected(float nv, float nl, float alpha2) {
    float gl = sqrt(max(1.e-7, (1.0 - alpha2) * nl * nl + alpha2));
    float gv = sqrt(max(1.e-7, (1.0 - alpha2) * nv * nv + alpha2));
    return 0.5 * nl / max(nv * gl + nl * gv, 0.001);
}

// Account for the entry and exit interfaces independently. Looking
// along the clear coat should reveal the skyline, not a second full
// strength paint lobe behind the reflected image.
float coatTransmission(float amount, float nv, float nl) {
    float outF = amount * (0.04 + 0.96 * pow5Unit(1.0 - nv));
    float inF = amount * (0.04 + 0.96 * pow5Unit(1.0 - nl));
    return (1.0 - outF) * (1.0 - inF);
}

float roughDiffuse(float nv, float nl, float vh, float rough) {
    float retro = 2.0 * rough * vh * vh - 0.5;
    float view = 1.0 + retro * pow5Unit(1.0 - nv);
    float illumination = 1.0 + retro * pow5Unit(1.0 - nl);
    return 0.55 + 0.45 * view * illumination;
}

JSD_RESPONSE_VECTOR hemisphereLight(JSD_RESPONSE_VECTOR n, JSD_RESPONSE_VECTOR sunRay,
        JSD_RESPONSE_VECTOR beam, float power, JSD_RESPONSE_VECTOR ground, JSD_RESPONSE_VECTOR sky) {
    // Integrate an upper sky and a lower Lambertian reflector. Only the
    // projected solar irradiance falling on the ground can bounce back.
    float side = dot(n.xz, sunRay.xz) * clamp(power, 0.0, 1.0);
    float projected = clamp(sunRay.y * power, 0.0, 5.0);
    float facingSky = clamp(0.5 + 0.5 * n.y + 0.123 * side, 0.0, 1.0);
    JSD_RESPONSE_VECTOR bounce = ground * beam * (0.258 * projected);
    return JSD_RESPONSE_MIX(ground + bounce, sky, facingSky);
}

// Broad atmosphere only. The solar disc and its tight glints are
// evaluated once with direct visibility, never baked into the sky lobe.
JSD_RESPONSE_VECTOR reflectedHemisphere(JSD_RESPONSE_VECTOR ray, float rough,
        JSD_RESPONSE_VECTOR sunRay, JSD_RESPONSE_VECTOR beam, float power,
        JSD_RESPONSE_VECTOR ground, JSD_RESPONSE_VECTOR sky) {
    float day = clamp(power, 0.0, 1.0) * smoothstep(0.0, 0.19, sunRay.y);
    float width = 0.068 + 0.43 * rough * rough;
    float upper = smoothstep(-width, width, ray.y);
    float horizon = 1.0 - smoothstep(0.0, 0.52 + 0.29 * rough, abs(ray.y));
    float towards = clamp(dot(ray, sunRay), 0.0, 1.0);
    float forward = towards * towards * towards;
    JSD_RESPONSE_VECTOR tint = ground * (0.21 + 0.12 * horizon + 0.08 * day);
    JSD_RESPONSE_VECTOR dome = sky * (0.59 + 0.23 * horizon);
    dome += sky * beam * (day * forward * (0.41 - 0.23 * rough));
    return JSD_RESPONSE_MIX(tint, dome, upper);
}

// Coated panes transmit less of the room at oblique angles than bare
// panes. Preserve pane tint and filtered coverage at glancing angles.
float glazingTransmission(float extraF0, float facing) {
    float oblique = pow5Unit(1.0 - facing);
    return (1.0 - extraF0) * (1.0 - min(1.0, 4.0 * extraF0) * (0.16 + 0.44 * oblique));
}
)
