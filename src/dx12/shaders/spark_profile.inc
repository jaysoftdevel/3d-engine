JSD_SPARK_TEXT(
// Along runs from the cooling tail (-1) to the leading tip (+1). Derive
// the aspect ratio from pixel derivatives so a foreshortened streak
// resolves continuously into a small, round incandescent particle.
float sparkProfile(float along, float across, float axialPixel, float radialPixel) {
    float wake = clamp(1.0 - axialPixel / max(0.0001, radialPixel), 0.0, 1.0);
    float radius = 0.66 + wake * (0.17 * along - 0.18);
    float width = max(radius, min(0.77, radialPixel * 0.85));
    float transverse = across / width;
    float core = max(0.0, 1.0 - transverse * transverse);
    float fringe = max(0.0, 1.0 - across * across);
    float filament = core * core * (radius / width) + 0.13 * fringe * fringe;
    float streak = smoothstep(-1.0, 0.66, along) * (1.0 - smoothstep(0.71, 1.0, along));
    float tip = (along - 0.68) * 4.8;
    float glint = max(0.0, 1.0 - tip * tip);
    float trail = filament * streak * (0.64 + 0.32 * glint * glint);
    float disc = max(0.0, 1.0 - along * along - across * across);
    return min(1.0, disc * disc * (1.0 - wake) + trail * wake);
}
)
