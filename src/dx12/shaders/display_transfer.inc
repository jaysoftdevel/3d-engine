// Shared by the HLSL resolve and the generated GLSL tone-map source.
JSD_DISPLAY_TEXT(
float displayShoulder(float value, float knee) {
    float width = 1.0 - knee;
    float above = max(0.0, value - knee);
    return min(value, knee) + width * above / (above + width);
}

float displayFilmic(float value) {
    return ((value * (0.15 * value + 0.05) + 0.004) /
            (value * (0.15 * value + 0.50) + 0.06)) - 0.02 / 0.30;
}

float displayTone(float value, int curve) {
    if (curve == 1) return value / (1.0 + value);
    if (curve == 2) {
        float offset = value < 0.08 ? value - 6.25 * value * value : 0.04;
        return displayShoulder(value - offset, 0.76);
    }
    bool filmic = curve == 3;
    float kneeInput = filmic ? 3.50 : 1.35;
    float kneeOutput = filmic ? 0.8818764 : 0.8601723;
    float slope = filmic ? 0.0793899 : 0.1222528;
    float above = max(0.0, value - kneeInput) * slope;
    if (above > 0.0) {
        float width = 1.0 - kneeOutput;
        return kneeOutput + width * above / (above + width);
    }
    float fitted = filmic ? displayFilmic(2.0 * value) / displayFilmic(11.2) :
        value * (2.51 * value + 0.03) / (value * (2.43 * value + 0.59) + 0.14);
    return max(0.0, fitted);
}

float displayContrast(float value, float contrast) {
    const float pivot = 0.18;
    float tone = clamp(value, 0.0, 1.0);
    // Both branches meet at middle gray with the requested slope. The
    // toe and shoulder preserve gamut room for colored lights at either end.
    if (tone <= pivot) return tone / (1.0 + (contrast - 1.0) * (1.0 - tone / pivot));
    float distance = (tone - pivot) / (1.0 - pivot);
    return pivot + (1.0 - pivot) * contrast * distance / (1.0 + (contrast - 1.0) * distance);
}

JSD_DISPLAY_RGB sceneToDisplay(JSD_DISPLAY_RGB radiance, int curve, float exposure,
                               float contrast, float saturation, float temperature) {
    const JSD_DISPLAY_RGB displayLuminance = JSD_DISPLAY_RGB(0.2126, 0.7152, 0.0722);
    JSD_DISPLAY_RGB balance = JSD_DISPLAY_RGB(1.0 + temperature * 0.11, 1.0, 1.0 - temperature * 0.11);
    JSD_DISPLAY_RGB exposed = max(radiance, 0.0) * balance * (exposure / dot(balance, displayLuminance));
    float light = dot(exposed, displayLuminance);
    float tone = displayTone(light, curve);
    float gray = displayContrast(tone, contrast);
    JSD_DISPLAY_RGB chroma = (exposed - light) * (tone / max(0.00001, light) * saturation);
    float upper = max(chroma.r, max(chroma.g, chroma.b)) / max(0.00001, 1.0 - gray);
    float lower = -min(chroma.r, min(chroma.g, chroma.b)) / max(0.00001, gray);
    float pressure = max(upper, lower);
    float compression = displayShoulder(pressure, 0.94) / max(0.00001, pressure);
    JSD_DISPLAY_RGB display = clamp(gray + chroma * compression, 0.0, 1.0);
    JSD_DISPLAY_RGB srgb = 1.055 * pow(display, JSD_DISPLAY_RGB(1.0 / 2.4, 1.0 / 2.4, 1.0 / 2.4)) - 0.055;
    JSD_DISPLAY_RGB nonlinear = step(0.0031308, display);
    return display * 12.92 * (1.0 - nonlinear) + srgb * nonlinear;
}
)
