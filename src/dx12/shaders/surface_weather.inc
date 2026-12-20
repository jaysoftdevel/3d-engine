JSD_WEATHER_TEXT(
// Fixed in metres, independent of mesh topology, mip residency and frame time.
// Each lattice point supplies three independent channels in a single hash.
JSD_WEATHER_VECTOR pavementKnot(float x, float z) {
    uint key = uint(int(x)) * 0x9e3779b1u + uint(int(z)) * 0x85ebca77u;
    key = (key ^ (key >> 16u)) * 0x7feb352du;
    key = (key ^ (key >> 15u)) * 0x846ca68bu;
    key ^= key >> 16u;
    return JSD_WEATHER_VECTOR(float(key & 1023u), float((key >> 10u) & 1023u),
        float((key >> 20u) & 1023u)) * (1.0 / 1023.0) - 0.5;
}
JSD_WEATHER_VECTOR pavementNoise(float x, float z) {
    float a = floor(x), b = floor(z);
    float u = smoothstep(0.0, 1.0, x - a), v = smoothstep(0.0, 1.0, z - b);
    return JSD_WEATHER_MIX(
        JSD_WEATHER_MIX(pavementKnot(a,b), pavementKnot(a+1.0,b), u),
        JSD_WEATHER_MIX(pavementKnot(a,b+1.0), pavementKnot(a+1.0,b+1.0), u), v);
}
struct PavingField {
    float u, v, tone, retention;
};

// Only the small mineral grains reuse a source map. The larger patches and
// offsets have no tile boundary. Smooth derivatives also keep the normal
// basis and the mip footprint continuous across independently streamed roads.
PavingField pavingField(JSD_WEATHER_VECTOR p, float u, float v, bool asphalt) {
    float x = 0.917 * p.x + 0.399 * p.z;
    float z = 0.917 * p.z - 0.399 * p.x;
    float height = asphalt ? 0.0 : p.y;
    JSD_WEATHER_VECTOR bed = pavementNoise(x*0.109 + z*0.028 + height*0.051,
                                          z*0.142 - x*0.041 + height*0.183);
    x += bed.x * 1.38;
    z += bed.y * 1.28;
    JSD_WEATHER_VECTOR fine = pavementNoise(0.52*x - 0.243*z + height*0.119,
                                            0.291*x + 0.62*z - height*0.324);
    float fresh = smoothstep(0.18, 0.35, bed.z + 0.31*fine.z + 0.12*fine.y);
    PavingField field;
    // Keep fitted concrete joints and paint coordinates on their authored paths.
    field.u = asphalt ? x + 0.24*fine.x : u;
    field.v = asphalt ? z + 0.22*fine.y : v;
    // Independent metre-scale repair and wear fields reuse the two hashes.
    // Wear is strongest in older asphalt and muted across a fresh patch.
    float wear = asphalt ? (1.0 - fresh) * (0.18*bed.y + 0.21*fine.z + 0.12*fine.x) : 0.0;
    field.tone = 1.0 + 0.23*bed.y + 0.137*fine.z - 0.148*fresh + wear;
    field.retention = 0.28*bed.x + 0.23*fine.y - 0.11*fresh;
    return field;
}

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
    film.darkening = (0.24 + 0.10 * retained) * damp + 0.19 * film.pooling;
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
                           float coat, float roughness, float footprint, float solarHeight) {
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
    float filterWidth = 0.085 + 0.155 * (1.0 - broad) + 0.048 * (1.0 - close);
    // Bright diffuse sky makes a thin coat look like one broad mirror.
    // Expose the high points between basins. Keep deep water reflective
    // and integrate the banks into the existing footprint at distance.
    float day = smoothstep(0.00, 0.32, solarHeight);
    float bank = 0.623 + day * (0.069 + 0.052 * (0.74 - retention));
    WaterFilm film;
    film.pooling = smoothstep(0.68, 0.975, up) * smoothstep(0.14, 0.55, damp) *
        smoothstep(bank - filterWidth, bank + filterWidth, depth);
    // Absorb diffuse light in saturated aggregate. Keep the dielectric
    // reflection above it separate so a wet street still mirrors signs.
    film.darkening = (0.31 + 0.13 * retained) * damp + 0.20 * film.pooling;
    float thin = max(coat * (0.22 + 0.62 * retained), damp * (0.12 + 0.17 * retained));
    film.coat = JSD_WEATHER_MIX(thin * (1.0 - 0.31 * day), 0.975, film.pooling);
    float crust = min(1.0, roughness + (0.24 + 0.34 * day) * (1.0 - retained) * damp);
    float water = 0.079 + 0.078 * rain + 0.036 * (1.0 - close) + 0.037 * (1.0 - broad);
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
    // A grazing emitter leaves a longer streak in standing water. Keep
    // normal-incidence highlights circular and the lobe area unchanged.
    float grazing = 1.0 - nv;
    float stretch = 1.32 + grazing * grazing * (0.66 + 1.28 * pooling);
    float ratio = 1.0 + stretch * dot(across, across);
    float tx = dot(h, across), ty = dot(h, cross(across, n));
    float slope = max(0.0, 1.0 - nh * nh + stretch * (tx*tx - ty*ty / ratio));
    // Keep an antialiased core over a wider bank of wet aggregate.
    float narrow = max(0.047 - 0.010 * pooling, alpha);
    float wide = min(1.0, narrow + 0.119);
    float a2 = narrow*narrow, b2 = wide*wide;
    float da = slope + nh*nh*a2, db = slope + nh*nh*b2;
    float bank = 0.47 - 0.23 * pooling;
    float d = JSD_WEATHER_MIX(a2/(da*da), b2/(db*db), bank) / 3.14159265;
    float gl = sqrt(nl*nl + a2 * (1.0 - nl*nl));
    float gv = sqrt(nv*nv + a2 * (1.0 - nv*nv));
    return d * 0.5 * nl / max(0.001, nv*gl + nl*gv);
}

float pavementFresnel(float cosine, float pooling) {
    float f0 = JSD_WEATHER_MIX(0.04, 0.0204, pooling);
    float g = 1.0 - clamp(cosine, 0.0, 1.0);
    return f0 + (1.0 - f0) * g*g*g*g*g;
}

// Circumsolar sky reflected around the direct microfacet highlight. This
// contribution belongs to the shadowed sun, never to the unoccluded probe.
// Both roughness inputs already include the sub-pixel normal footprint.
float solarGlint(JSD_WEATHER_VECTOR n, JSD_WEATHER_VECTOR top, JSD_WEATHER_VECTOR v,
                 JSD_WEATHER_VECTOR l, float alpha, float metal, float coat, float topAlpha,
                 float pane, float radius) {
    float baseGloss = (1.0 - smoothstep(0.022, 0.235, alpha)) *
        clamp(0.24 + 0.67 * metal + 2.8 * pane, 0.0, 1.0);
    float topGloss = coat * (1.0 - smoothstep(0.026, 0.19, topAlpha));
    float gloss = max(baseGloss, topGloss);
    if (gloss <= 0.0 || radius >= 0.045) return 0.0;
    // Keep the dominant interface. Interpolation of two independent mirror
    // directions creates a false secondary glint on wet, normal-mapped roads.
    bool useTop = topGloss > baseGloss;
    JSD_WEATHER_VECTOR m = useTop ? top : n;
    float alignment = clamp(dot(reflect(-v, m), l), 0.0, 1.0);
    float width = 0.0026 + 0.15 * (useTop ? topAlpha : alpha) + 0.22 * radius;
    float halo = width / (width + (1.0 - alignment));
    float nv = clamp(dot(m, v), 0.0, 1.0);
    float facing = smoothstep(0.0, 0.10, min(nv, dot(m, l)));
    float reflectance = 0.18 + 0.29 * (1.0 - nv) * (1.0 - nv);
    return gloss * facing * reflectance * (0.0040 / width) * halo * halo *
        (1.0 - smoothstep(0.009, 0.045, radius));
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
