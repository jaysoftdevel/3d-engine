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

// The drainage and retention channels describe where water can stand. The
// height field remains in world metres across independent street meshes.
// Remove finer banks before they become narrower than a presentation pixel.
WaterFilm detailedPavement(JSD_WEATHER_VECTOR p, float damp, float retention, float up, float rain,
                           float coat, float roughness, float footprint) {
    float a = dot(p, JSD_WEATHER_VECTOR(0.69, 0.0, -0.44));
    float b = dot(p, JSD_WEATHER_VECTOR(0.57, 0.0, 1.17));
    float wash = 0.5 + 0.24 * sin(0.29*a + 0.17*b) + 0.26 * sin(0.46*b - 0.17*a);
    float broad = 1.0 - smoothstep(0.28, 1.45, footprint);
    float close = 1.0 - smoothstep(0.052, 0.24, footprint);
    float basin = 0.23 * sin(a + 0.79 * sin(b)) + 0.17 * sin(b + 0.64*a) +
        0.10 * sin(2.84*a - 1.79*b);
    float edge = 0.034 * sin(8.7*a + 4.3*b) + 0.022 * sin(13.9*b - 3.2*a);
    float retained = clamp(0.72 * retention + 0.28 * wash, 0.0, 1.0);
    float depth = damp * (0.32 + 0.65 * retained) + 0.46 * broad * basin +
                  0.16 * (wash - 0.5) + close * edge;
    float filterWidth = 0.12 + 0.13 * (1.0 - broad) + 0.038 * (1.0 - close);
    WaterFilm film;
    film.pooling = smoothstep(0.68, 0.975, up) * smoothstep(0.14, 0.55, damp) *
        smoothstep(0.555 - filterWidth, 0.555 + filterWidth, depth);
    film.darkening = (0.17 + 0.095 * retained) * damp + 0.108 * film.pooling;
    float thin = max(coat * (0.33 + 0.67 * retained), damp * (0.19 + 0.22 * retained));
    film.coat = JSD_WEATHER_MIX(thin, 0.975, film.pooling);
    float crust = min(1.0, roughness + 0.16 * (1.0 - retained) * damp);
    float water = 0.091 + 0.061 * rain + 0.047 * (1.0 - close) + 0.044 * (1.0 - broad);
    film.roughness = JSD_WEATHER_MIX(crust, water, film.pooling);
    return film;
}

// A deterministic impact in each 31 cm cell. The two moving rings vanish
// inside the cell and at the end of the cycle, including during camera cuts.
JSD_WEATHER_VECTOR pavementSlope(JSD_WEATHER_VECTOR p, float time, float footprint, float impact) {
    float coverage = impact * (1.0 - smoothstep(0.016, 0.078, footprint));
    if (coverage <= 0.001) return JSD_WEATHER_VECTOR(0.0, 0.0, 0.0);
    float u = p.x * 2.58 + p.z * 1.93;
    float v = p.z * 2.58 - p.x * 1.93;
    float x = floor(u), z = floor(v);
    float seed = x * 0.75487766 + z * 0.56984029;
    seed = seed - floor(seed);
    float randX = seed * 31.7, randY = seed * 97.1;
    float dx = u - x - 0.39 - 0.22 * (randX - floor(randX));
    float dz = v - z - 0.39 - 0.22 * (randY - floor(randY));
    float radius = sqrt(dx*dx + dz*dz + 0.0001);
    float age = seed + time * 2.06;
    age = age - floor(age);
    float phase = radius - 0.325 * age;
    float wave = sin(phase * 52.0) * (1.0 - smoothstep(0.055, 0.175, abs(phase)));
    float envelope = (1.0 - smoothstep(0.27, 0.38, radius)) * smoothstep(0.0, 0.085, age) *
        (1.0 - smoothstep(0.45, 1.0, age));
    return JSD_WEATHER_VECTOR(0.8*dx - 0.6*dz, 0.0, 0.6*dx + 0.8*dz) *
        (0.057 * wave * envelope * coverage / radius);
}

// An elliptical GGX lobe for broken pavement. The two slope axes scale by
// reciprocal factors so elongating the reflected source preserves the NDF
// integral. The wider lobe accounts for the rough banks of shallow puddles.
float pavementSpecular(JSD_WEATHER_VECTOR n, JSD_WEATHER_VECTOR v, JSD_WEATHER_VECTOR light,
                       JSD_WEATHER_VECTOR h, float alpha, float pooling) {
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float nl = clamp(dot(n, light), 0.0, 1.0);
    float nv = clamp(dot(n, v), 0.001, 1.0);
    JSD_WEATHER_VECTOR across = cross(n, v);
    float stretch = 1.55 * (1.0 - 0.56 * pooling);
    float ratio = 1.0 + stretch * dot(across, across);
    float tx = dot(h, across), ty = dot(h, cross(across, n));
    float slope = max(0.0, 1.0 - nh * nh + stretch * (tx*tx - ty*ty / ratio));
    float narrow = max(0.043, alpha);
    float wide = min(1.0, narrow + 0.119);
    float a2 = narrow*narrow, b2 = wide*wide;
    float da = slope + nh*nh*a2, db = slope + nh*nh*b2;
    float d = JSD_WEATHER_MIX(a2/(da*da), b2/(db*db), 0.43 - 0.19 * pooling) / 3.14159265;
    float gl = sqrt(nl*nl + a2 * (1.0 - nl*nl));
    float gv = sqrt(nv*nv + a2 * (1.0 - nv*nv));
    return d * 0.5 * nl / max(0.001, nv*gl + nl*gv);
}

float pavementFresnel(float cosine, float pooling) {
    float f0 = JSD_WEATHER_MIX(0.04, 0.0204, pooling);
    float g = 1.0 - clamp(cosine, 0.0, 1.0);
    return f0 + (1.0 - f0) * g*g*g*g*g;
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
