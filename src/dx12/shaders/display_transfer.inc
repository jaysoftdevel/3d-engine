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

// Exposed scene-linear RGB. Keep a single working space for SDR and PQ.
// look = amount, residual road water, low-angle sunlight. All in [0,1].
JSD_DISPLAY_RGB daylightResponse(JSD_DISPLAY_RGB rgb, JSD_DISPLAY_RGB look) {
    if (look.x <= 0.0) return rgb;
    const JSD_DISPLAY_RGB weights = JSD_DISPLAY_RGB(0.2126, 0.7152, 0.0722);
    float y = dot(rgb, weights);
    float mid = smoothstep(0.018, 0.155, y);
    float whites = smoothstep(0.34, 1.65, y);
    // Keep an open toe, with a steeper slope around pavement and shadow
    // detail. Leave headroom for sun glints before the display shoulder.
    float gain = 0.55 + 0.51 * y / (y + 0.059) + 0.055 * mid - 0.18 * whites;
    float spread = max(rgb.r, max(rgb.g,rgb.b)) - min(rgb.r, min(rgb.g,rgb.b));
    float inv = 1.0 / max(y, 0.008);
    float neutral = 1.0 - smoothstep(0.46, 1.46, spread * inv);
    // A restrained violet toe, sandstone mids, warm sunlit whites. The
    // cool sector turns toward aqua in humid light, preserving blue paint.
    float cool = smoothstep(0.025, 0.42, (rgb.b - rgb.r) * inv) * mid;
    float warm = (0.36 + 0.64 * mid) * (1.0 - cool);
    float sun = look.z * (0.35 + 0.65 * mid);
    JSD_DISPLAY_RGB tint = JSD_DISPLAY_RGB(0.032, -0.035, 0.058) * (1.0 - mid)
        + JSD_DISPLAY_RGB(0.105, 0.008, -0.132) * warm
        + JSD_DISPLAY_RGB(0.165, -0.014, -0.17) * sun
        + JSD_DISPLAY_RGB(-0.070, 0.079, -0.145) * (cool * (0.81 + 0.76 * look.y));
    tint *= neutral * (1.0 - whites);
    // Conserve luminance across the split tone. Saturation and white
    // balance controls continue to work, including a monochrome output.
    JSD_DISPLAY_RGB shifted = rgb * tint;
    JSD_DISPLAY_RGB change = shifted - dot(shifted, weights);
    float chroma = neutral * (0.105 - 0.085 * look.y) * mid - 0.16 * whites;
    JSD_DISPLAY_RGB result = (rgb + change + (rgb - y) * chroma) * gain;
    return max(rgb + (result - rgb) * look.x, 0.0);
}

JSD_DISPLAY_RGB sceneToDisplay(JSD_DISPLAY_RGB radiance, int curve, float exposure,
                               float contrast, float saturation, float temperature, JSD_DISPLAY_RGB look) {
    const JSD_DISPLAY_RGB displayLuminance = JSD_DISPLAY_RGB(0.2126, 0.7152, 0.0722);
    JSD_DISPLAY_RGB balance = JSD_DISPLAY_RGB(1.0 + temperature * 0.11, 1.0, 1.0 - temperature * 0.11);
    JSD_DISPLAY_RGB exposed = max(radiance, 0.0) * balance * (exposure / dot(balance, displayLuminance));
    exposed = daylightResponse(exposed, look);
    float light = dot(exposed, displayLuminance);
    float tone = displayTone(light, curve);
    float gray = displayContrast(tone, contrast);
    JSD_DISPLAY_RGB chroma = (exposed - light) * (tone / max(0.00001, light) * saturation);
    float upper = max(chroma.r, max(chroma.g, chroma.b)) / max(0.00001, 1.0 - gray);
    float lower = -min(chroma.r, min(chroma.g, chroma.b)) / max(0.00001, gray);
    float pressure = max(upper, lower);
    // At low sun the red channel can reach the last SDR code over a large
    // part of the sky. Roll off highlight chroma before that happens, keeping
    // the same hue, luminance, midtone contrast and night response.
    float gamutKnee = 0.94 - 0.34 * look.x * look.z * smoothstep(0.48, 0.80, gray);
    float compression = displayShoulder(pressure, gamutKnee) / max(0.00001, pressure);
    JSD_DISPLAY_RGB display = clamp(gray + chroma * compression, 0.0, 1.0);
    JSD_DISPLAY_RGB srgb = 1.055 * pow(display, JSD_DISPLAY_RGB(1.0 / 2.4, 1.0 / 2.4, 1.0 / 2.4)) - 0.055;
    JSD_DISPLAY_RGB nonlinear = step(0.0031308, display);
    return display * 12.92 * (1.0 - nonlinear) + srgb * nonlinear;
}
)
