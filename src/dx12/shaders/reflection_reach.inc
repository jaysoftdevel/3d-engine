JSD_REACH_TEXT(
// Screen-space rays on a road rapidly lose support near the horizon.
// Shrink the reflected leg continuously, then leave the lobe to the
// prefiltered environment. Never shorten a wall or a nearby receiver.
float roadTraceReach(float depthMetres, float normalY, float roughness) {
    float road = smoothstep(0.72f, 0.96f, normalY);
    float broad = smoothstep(0.16f, 0.48f, roughness);
    float farLimit = 96.0f - 52.0f * broad;
    float distant = smoothstep(farLimit * 0.50f, farLimit, depthMetres);
    float leg = 1.0f - 0.65f * broad * smoothstep(14.0f, 30.0f, depthMetres);
    return 1.0f - road * (1.0f - (1.0f - distant) * leg);
}
// After the binary walk, interpolate the zero of the depth difference.
// Weight by surface continuity. At a silhouette a secant can cross into
// another object, so retain the verified far sample instead.
float reflectionRootFraction(float behind, float ahead, float continuity) {
    float width = behind + ahead;
    return width > 0.00001f && ahead > 0.0f && behind > 0.0f ?
        continuity * behind / width : 0.0f;
}
float reflectionFilmWeight(float wet, float normalY, float height, float roughness) {
    return smoothstep(0.08f,0.76f,wet) * smoothstep(0.74f,0.97f,normalY) *
        smoothstep(0.38f,0.95f,height) * (1.0f-smoothstep(0.29f,0.50f,roughness));
}
)
