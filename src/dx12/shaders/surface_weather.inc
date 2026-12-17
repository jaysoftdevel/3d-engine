JSD_WEATHER_TEXT(
struct WaterFilm {
    float pooling;
    float darkening;
    float coat;
    float roughness;
};

// Alpha below unity on opaque road vertices stores local drainage and shelter.
float pavementRetention(float material, float collection) {
    float influence = 1.0 - smoothstep(0.975, 1.0, collection);
    float field = clamp(material*0.68 + collection*0.56 - 0.095, 0.0, 1.0);
    return JSD_WEATHER_MIX(material, field, influence);
}

WaterFilm layeredWater(JSD_WEATHER_VECTOR position, float damp, float retention, float up, float rain, float authoredCoat, float authoredRoughness) {
    WaterFilm film;
    float level = smoothstep(0.58, 0.97, up);
    float a = dot(position, JSD_WEATHER_VECTOR(0.72, 0.0, -0.37));
    float b = dot(position, JSD_WEATHER_VECTOR(0.44, 0.0, 1.26));
    float basin = 0.5 + 0.23 * sin(a + 0.77 * sin(b)) + 0.17 * sin(b + 0.64 * a)
        + 0.10 * sin(2.84 * a - 1.79 * b);
    float wash = 0.5 + 0.25 * sin(0.29*a + 0.11*b) + 0.25 * sin(0.43*b - 0.24*a);
    float retained = clamp(0.57 * retention + 0.31 * basin + 0.12 * wash, 0.0, 1.0);
    float depth = damp * (0.26 + 0.79 * retained) + 0.31 * (basin - 0.5) + 0.15 * (wash - 0.5);
    film.pooling = level * smoothstep(0.39, 0.73, depth);
    film.darkening = (0.16 + 0.08 * retained) * damp + 0.17 * film.pooling;
    film.coat = max(authoredCoat * (0.34 + 0.66 * retained), 0.26 * damp + 0.72 * film.pooling);
    float brokenSurface = min(1.0, authoredRoughness + 0.13 * damp * (1.0 - retained));
    film.roughness = clamp(JSD_WEATHER_MIX(brokenSurface, 0.068 + 0.069 * rain, film.pooling), 0.08, 1.0);
    return film;
}

JSD_WEATHER_VECTOR rainFilmSlope(JSD_WEATHER_VECTOR position, float time, float footprint, float impact) {
    float coverage = impact * (1.0 - smoothstep(0.055, 0.24, footprint));
    if (coverage <= 0.001) return JSD_WEATHER_VECTOR(0.0, 0.0, 0.0);
    float a = dot(position, JSD_WEATHER_VECTOR(13.6, 0.0, 7.7));
    float b = dot(position, JSD_WEATHER_VECTOR(-9.1, 0.0, 18.9));
    float first = sin(a + time * 12.0 + 1.76 * sin(b * 0.18));
    float second = sin(b - time * 16.3 + 1.32 * sin(a * 0.23));
    return JSD_WEATHER_VECTOR(first * 0.83 - second * 0.42, 0.0, first * 0.47 + second * 0.87) * (0.023 * coverage);
}

JSD_WEATHER_VECTOR horizonRadiance(JSD_WEATHER_VECTOR ray, JSD_WEATHER_VECTOR direction,
                                    JSD_WEATHER_VECTOR radiance) {
    if (radiance.x + radiance.y + radiance.z <= 0.0) return JSD_WEATHER_VECTOR(0.0, 0.0, 0.0);
    float bearing = dot(ray, direction);
    float spread = 0.24 + 0.76 * smoothstep(-0.49, 0.92, bearing);
    float elevation = exp(-7.3 * max(0.0, ray.y)) * smoothstep(-0.22, -0.024, ray.y);
    return radiance * spread * elevation;
}
)
