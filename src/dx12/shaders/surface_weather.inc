JSD_WEATHER_TEXT(
// Metallic pigment under clear resin has a bright face and deeper colour at
// grazing angles. Change the substrate only, leaving reflected lights neutral.
// Use authored coating to exclude rain films on bare concrete and asphalt.
JSD_WEATHER_VECTOR layeredPigment(JSD_WEATHER_VECTOR pigment, float metal, float resin,
                                   float rough, float facing) {
    float weight = clamp(metal * resin, 0.0, 1.0) * (1.0 - smoothstep(0.30, 0.63, rough));
    float face = clamp(facing, 0.0, 1.0);
    float path = (1.0 - face) * (1.0 - face);
    JSD_WEATHER_VECTOR loss = (1.0 - min(pigment, JSD_WEATHER_VECTOR(1.0, 1.0, 1.0))) * 0.32;
    return pigment * (1.0 + weight * (0.13 * face * face - path * (0.24 + loss)));
}

// Apply the new pigment before water, grit and damage. Never change normals,
// geometric coverage, ambient occlusion, emission or the underlying UVs.
JSD_WEATHER_VECTOR unpackCoating(float bits) {
    uint packedRGB = uint(bits);
    return JSD_WEATHER_VECTOR(float(packedRGB >> 16u), float((packedRGB >> 8u) & 255u),
                              float(packedRGB & 255u)) * (1.0 / 255.0);
}
void refinishSurface(JSD_WEATHER_VECTOR dataRGB, float dataFlags, float normalView, float eligibility,
                     inout JSD_WEATHER_VECTOR base, inout float rough, inout float metal,
                     inout float resin, inout float resinRough) {
    uint mode = uint(dataFlags) >> 8u;
    JSD_WEATHER_VECTOR keyRGB = unpackCoating(dataRGB.x);
    JSD_WEATHER_VECTOR texRGB = sqrt(max(base, JSD_WEATHER_VECTOR(0.0,0.0,0.0)));
    float peak = max(keyRGB.x, max(keyRGB.y,keyRGB.z));
    float brightness = max(texRGB.x, max(texRGB.y,texRGB.z));
    float ratio = (brightness + 0.008) / (peak + 0.008);
    float mask = 1.0;
    if ((mode & 4u) != 0u) {
        // Compare chromaticity and intensity independently. Smooth the edge
        // through filtered texels, especially along dark window seals.
        JSD_WEATHER_VECTOR sourceHue = keyRGB / max(0.015,peak);
        JSD_WEATHER_VECTOR sampleHue = texRGB / max(0.015,brightness);
        float hue = length(sampleHue-sourceHue);
        float neutral = smoothstep(0.14,0.42,1.0 - min(keyRGB.x,min(keyRGB.y,keyRGB.z))/max(peak,0.015));
        float tolerance = 0.16 + 0.13*neutral;
        mask = (1.0-smoothstep(tolerance*0.62,tolerance*1.35,hue))
             * smoothstep(0.59-0.28*neutral,0.82-0.23*neutral,ratio)
             * (1.0-smoothstep(1.21+0.38*neutral,1.55+0.62*neutral,ratio));
        // Coarse mips mix the pigment with neutral trim. Project the remaining
        // chroma onto the original hue, never extending into neutral glass.
        if (neutral > 0.0 && mask < 1.0) {
            JSD_WEATHER_VECTOR axis = sourceHue - (sourceHue.x+sourceHue.y+sourceHue.z)/3.0;
            JSD_WEATHER_VECTOR chroma = sampleHue - (sampleHue.x+sampleHue.y+sampleHue.z)/3.0;
            float coverage = clamp(dot(axis,chroma)/max(dot(axis,axis),0.001),0.0,1.0);
            float aligned = 1.0-smoothstep(0.085,0.235,length(chroma-coverage*axis));
            float border = neutral*aligned*smoothstep(0.13,0.61,coverage)
                         * smoothstep(0.19,0.47,ratio)*(1.0-smoothstep(1.35,1.76,ratio));
            mask = max(mask,border);
        }
        mask *= smoothstep(0.055,0.65,eligibility);
    }
    JSD_WEATHER_VECTOR rgb = unpackCoating(dataRGB.y);
    // Retain small value differences in the old paint without multiplying
    // its hue into the new finish. Factory colour can be recoated in place.
    rgb = (mode & 8u) != 0u ? base : rgb*rgb*clamp(0.36+0.64*ratio,0.44,1.26);
    float edge = 1.0 - clamp(abs(normalView),0.0,1.0);
    uint effect = mode & 3u;
    if (effect == 2u) {
        float veil = smoothstep(0.05,0.92,edge);
        JSD_WEATHER_VECTOR pearl = JSD_WEATHER_MIX(JSD_WEATHER_VECTOR(1.0,0.72,0.40),
            JSD_WEATHER_VECTOR(0.24,0.65,1.0), veil);
        rgb = rgb*(1.0-0.17*veil) + pearl*(0.012+0.19*veil);
    } else if (effect == 3u) {
        float sweep = smoothstep(0.04,0.74,edge);
        JSD_WEATHER_VECTOR flip = JSD_WEATHER_MIX(rgb.gbr,rgb.brg,smoothstep(0.64,0.99,edge));
        JSD_WEATHER_VECTOR sheen = JSD_WEATHER_MIX(JSD_WEATHER_VECTOR(0.045,0.14,0.22),
            JSD_WEATHER_VECTOR(0.21,0.028,0.14),smoothstep(0.35,0.97,edge));
        float vivid = max(rgb.x,max(rgb.y,rgb.z)) - min(rgb.x,min(rgb.y,rgb.z));
        rgb = JSD_WEATHER_MIX(rgb,flip*(0.49+0.33*smoothstep(0.06,0.40,vivid)) + sheen,sweep);
    }
    JSD_WEATHER_VECTOR opticsRGB = unpackCoating(dataRGB.z);
    base = JSD_WEATHER_MIX(base,rgb,mask);
    rough = JSD_WEATHER_MIX(rough,opticsRGB.x,mask);
    metal = JSD_WEATHER_MIX(metal,opticsRGB.y,mask);
    resin = JSD_WEATHER_MIX(resin,opticsRGB.z,mask);
    resinRough = JSD_WEATHER_MIX(resinRough,float(uint(dataFlags)&255u)*(1.0/255.0),mask);
}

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
    float u, v, tone, retention, depression;
};

// Only the small mineral grains reuse a source map. The larger patches and
// offsets have no tile boundary. Smooth derivatives also keep the normal
// basis and the mip footprint continuous across independently streamed roads.
PavingField pavingField(JSD_WEATHER_VECTOR p, float u, float v, bool asphalt, float footprint) {
    // Integrate unresolved spatial bands toward their zero mean. Filtering
    // starts before a full lattice cell fits inside a pixel, also under motion.
    float x = 0.917 * p.x + 0.399 * p.z;
    float z = 0.917 * p.z - 0.399 * p.x;
    float height = asphalt ? 0.0 : p.y;
    JSD_WEATHER_VECTOR bed = JSD_WEATHER_VECTOR(0.0,0.0,0.0);
    if (footprint < 6.0)
        bed = (1.0 - smoothstep(1.9, 6.0, footprint)) *
            pavementNoise(x*0.109 + z*0.028 + height*0.051,
                                          z*0.142 - x*0.041 + height*0.183);
    x += bed.x * 1.38;
    z += bed.y * 1.28;
    JSD_WEATHER_VECTOR fine = JSD_WEATHER_VECTOR(0.0,0.0,0.0);
    if (footprint < 1.42)
        fine = (1.0 - smoothstep(0.37, 1.42, footprint)) *
            pavementNoise(0.52*x - 0.243*z + height*0.119,
                                            0.291*x + 0.62*z - height*0.324);
    float fresh = smoothstep(0.18, 0.35, bed.z + 0.31*fine.z + 0.12*fine.y);
    PavingField field;
    // Keep fitted concrete joints and paint coordinates on their authored paths.
    field.u = asphalt ? x + 0.24*fine.x : u;
    field.v = asphalt ? z + 0.22*fine.y : v;
    // Narrow banks and intermittent repairs break up broad areas of
    // standing water. Keep their height out of the texture coordinates
    // so the aggregate has consistent size across a wet/dry boundary.
    float rut = 0.0, polish = 0.0, shoulder = 0.0, breakUp = 0.0;
    if (asphalt) {
        JSD_WEATHER_VECTOR bank = JSD_WEATHER_VECTOR(0.0,0.0,0.0);
        if (footprint < 0.29)
            bank = (1.0 - smoothstep(0.073, 0.29, footprint)) *
                pavementNoise(x*3.23 + z*1.72 + fine.y,
                                                z*2.7 - x*1.44 + fine.z);
        breakUp = 0.20*bank.x + 0.17*bank.y - 0.11*abs(bank.z);
        // See deckLaneCoordinates. U remains linear through the centre
        // of a divided deck and through clipping in merging sections.
        float extent = abs(v) - 4096.0;
        if (extent > 0.5 && extent < 12.0) {
            float lanes = floor(extent + 0.01);
            float lane = v > 0.0 ? abs(u) - (extent - lanes) : u;
            float edge = min(lane, lanes - lane);
            float activeLane = smoothstep(-0.02, 0.17, edge);
            float path = lane + 0.048*bed.x + 0.009*fine.z;
            float across = abs(path - floor(path) - 0.5);
            float lateral = abs(across - 0.20 - 0.021*bed.z);
            float used = activeLane * (1.0 - fresh*0.62) * (1.0 - smoothstep(0.25, 1.15, footprint));
            float shoulderDust = 1.0 - smoothstep(-0.43, 0.06, edge);
            shoulder = shoulderDust * (0.69 + 0.25*fine.z + 0.30*bed.y);
            // A broad burnished band, two uneven rut bottoms and a
            // raised, less polished crown between the paired tracks.
            polish = used * (1.0 - smoothstep(0.034, 0.225, lateral)) *
                (0.76 + 0.28*bed.x + 0.20*bank.x);
            rut = used * ((1.0 - smoothstep(0.023, 0.145, lateral)) *
                (0.75 + 0.31*bed.y) - 0.29*(1.0 - smoothstep(0.0,0.18,across)));
        }
    }
    // Macro tone is deliberately quieter than the small chips. Darker
    // binder, smoother tracks and local drainage describe the same road.
    // Retain broad weathering even where the fine aggregate map is absent.
    // Fresh binder masks most of the older surface, including its sun fade.
    float weathering = (1.0 - fresh) * (0.16*bed.y + 0.16*fine.z + 0.062*fine.x);
    field.tone = asphalt ? 1.0 + 0.115*bed.y + 0.068*fine.z - 0.135*fresh +
        weathering - 0.185*polish + 0.093*shoulder : 1.0 + 0.156*bed.y + 0.095*fine.z - 0.098*fresh;
    field.retention = 0.24*bed.x + 0.175*fine.y - 0.10*fresh +
        0.147*polish + 0.21*breakUp - 0.07*shoulder;
    field.depression = clamp(0.50 + 0.49*fine.x + 0.36*bed.y + 0.16*fine.z -
        0.14*fresh + 0.19*rut + breakUp, 0.0, 1.0);
    return field;
}

struct WaterFilm {
    float pooling;
    float darkening;
    float coat;
    float roughness;
};

// Alpha below unity on opaque road vertices stores local drainage and shelter.
// An extra broad sky lobe on polished substrates. The fifth power is the
// grazing part of Schlick, bounded by the authored coating and metal coverage.
// Do not use weather-generated clearcoat here: a wet road is not lacquer.
float skyRim(float cosine, float metal, float resin, float rough) {
    float edge = 1.0 - clamp(cosine, 0.0, 1.0);
    float edge2 = edge * edge;
    float finishWeight = clamp(max(metal, resin), 0.0, 1.0);
    return 0.125 * edge2 * edge2 * edge * finishWeight * (1.0 - smoothstep(0.18, 0.74, rough));
}

// Estimate the shallow receiver from the refracted sightline, then project
// toward the refracted sun. A moving, warped interference pattern approximates
// the concentrated light on that bed without a second geometry pass.
// Returns a linear response to incident sunlight. Caller applies visibility.
JSD_WEATHER_VECTOR shallowCaustic(JSD_WEATHER_VECTOR pos, JSD_WEATHER_VECTOR towardEye,
    JSD_WEATHER_VECTOR toSun, float seconds, float pixelWidth, float waves) {
    float visibility = smoothstep(0.05, 0.38, toSun.y) * smoothstep(0.035, 0.42, towardEye.y)
        * smoothstep(0.02, 0.50, waves) * (1.0 - smoothstep(0.036, 0.145, pixelWidth));
    if (visibility <= 0.0) return JSD_WEATHER_VECTOR(0.0, 0.0, 0.0);
    // Snell horizontal displacement at 0.85 m depth, n_water = 1.333.
    float eyeShift = 0.85 / sqrt(0.777 + towardEye.y * towardEye.y);
    float sunShift = 0.85 / sqrt(0.777 + toSun.y * toSun.y);
    float x = pos.x - towardEye.x * eyeShift + toSun.x * sunShift;
    float z = pos.z - towardEye.z * eyeShift + toSun.z * sunShift;
    JSD_WEATHER_VECTOR warp = pavementNoise(x * 0.88 + 0.12 * seconds, z * 0.88 - 0.09 * seconds);
    float a = 4.7*x + 2.3*z + 1.75*warp.x + 0.74*seconds;
    float b = 4.1*z - 3.2*x + 2.10*warp.y - 0.52*seconds;
    float folds = abs(sin(a + 0.87*sin(b)) + 0.83*sin(b + 0.94*cos(a)) + 0.69*warp.z);
    float width = 0.105 + 3.4*pixelWidth;
    float focus = (1.0 - smoothstep(0.0, width, folds)) * (0.105 / width);
    return JSD_WEATHER_VECTOR(0.045, 0.139, 0.122) * (visibility * focus * (0.79 + 0.4*warp.z));
}

float pavementRetention(float material, float collection) {
    float influence = 1.0 - smoothstep(0.975, 1.0, collection);
    float field = clamp(material*0.68 + collection*0.56 - 0.095, 0.0, 1.0);
    return JSD_WEATHER_MIX(material, field, influence);
}

// Plain UV meshes, including dedicated puddles, do not have a paving field.
// The common asphalt path avoids computing a second independent noise field.
float pavementBasin(JSD_WEATHER_VECTOR position, float depression) {
    if (depression >= 0.0) return depression;
    float a = dot(position, JSD_WEATHER_VECTOR(0.72, 0.0, -0.37));
    float b = dot(position, JSD_WEATHER_VECTOR(0.44, 0.0, 1.26));
    return 0.5 + 0.23 * sin(a + 0.77 * sin(b)) + 0.17 * sin(b + 0.64 * a)
        + 0.10 * sin(2.84 * a - 1.79 * b);
}

WaterFilm layeredWater(JSD_WEATHER_VECTOR position, float damp, float retention, float up, float rain,
                       float authoredCoat, float authoredRoughness, float depression) {
    WaterFilm film;
    float level = smoothstep(0.58, 0.97, up);
    float basin = pavementBasin(position, depression);
    float retained = clamp(0.78 * retention + 0.22 * basin, 0.0, 1.0);
    float depth = damp * (0.26 + 0.79 * retained) + 0.47 * (basin - 0.5);
    film.pooling = level * smoothstep(0.47, 0.81, depth);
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
                           float coat, float roughness, float footprint, float solarHeight, float depression) {
    float basin = pavementBasin(p, depression);
    float broad = 1.0 - smoothstep(0.28, 1.45, footprint);
    float close = 1.0 - smoothstep(0.052, 0.24, footprint);
    float retained = clamp(0.84 * retention + 0.16 * basin, 0.0, 1.0);
    // At low water levels only the lowest pockets hold a mirror. A thin
    // specular skin forms first on saturated gravel, without filling all
    // of the voids or wiping out individual dry islands.
    float depth = damp * (0.30 + 0.66 * retained) + 0.62 * broad * (basin - 0.5);
    float filterWidth = 0.046 + 0.123 * (1.0 - broad) + 0.052 * (1.0 - close);
    float saturated = smoothstep(0.17,0.73,damp) * smoothstep(0.28,0.64,depth);
    // Pool depth depends on the ground, not the clock. Vary only the
    // response of the thin, rough film in bright diffuse sky.
    float day = smoothstep(0.00, 0.32, solarHeight);
    WaterFilm film;
    film.pooling = smoothstep(0.68, 0.975, up) * smoothstep(0.14, 0.55, damp) *
        smoothstep(0.642 - filterWidth, 0.642 + filterWidth, depth);
    // Absorb diffuse light in saturated aggregate. Keep the dielectric
    // reflection above it separate so a wet street still mirrors signs.
    film.darkening = (0.30 + 0.17 * retained) * damp + 0.090 * saturated + 0.10 * film.pooling;
    float thin = max(coat * (0.17 + 0.47 * retained), damp * (0.10 + 0.17 * retained));
    thin += 0.28 * saturated;
    film.coat = JSD_WEATHER_MIX(thin * (1.0 - 0.19 * day), 0.975, film.pooling);
    float porous = min(1.0, roughness + (0.12 + (0.32 + 0.11 * day) * (1.0 - retained)) * damp);
    float crust = JSD_WEATHER_MIX(porous,max(0.26,roughness)+0.04*rain,0.80*saturated);
    float water = 0.072 + 0.062 * rain + 0.074 * (1.0 - retained) * close +
        0.039 * (1.0 - close) + 0.036 * (1.0 - broad);
    film.roughness = JSD_WEATHER_MIX(crust, water, film.pooling);
    return film;
}

// Retain the stone slopes at the banks while the deeper film levels out.
// Limit wide indirect glare on exposed aggregate, preserving direct lamps.
float pavementLeveling(float wet, float pooling) {
    return max(wet * 0.27, pooling * (0.78 + 0.19 * pooling));
}
float pavementReflection(float wet, float pooling) {
    return 1.0 - 0.63 * wet * (1.0 - pooling);
}

// A deterministic impact in each 31 cm cell. The two moving rings vanish
// inside the cell and at the end of the cycle, including during camera cuts.
JSD_WEATHER_VECTOR pavementSlope(JSD_WEATHER_VECTOR p, float time, float footprint, float impact) {
    float coverage = impact * (1.0 - smoothstep(0.016, 0.078, footprint));
    if (coverage <= 0.001) return JSD_WEATHER_VECTOR(0.0, 0.0, 0.0);
    float u = p.x * 2.58 + p.z * 1.93;
    float v = p.z * 2.58 - p.x * 1.93;
    float x = floor(u), z = floor(v);
    // Independent hash channels prevent the phase from advancing as a
    // visible line of impacts. Both rings end before touching a cell edge.
    JSD_WEATHER_VECTOR scatter = pavementKnot(x,z);
    float dx = u - x - 0.5 - 0.23 * scatter.x;
    float dz = v - z - 0.5 - 0.23 * scatter.y;
    float radius = sqrt(dx*dx + dz*dz + 0.0001);
    float age = scatter.z + time * (1.87 + scatter.y*0.68);
    age = age - floor(age);
    float phase = radius - 0.35 * age;
    float wave = sin(phase * 58.0) * (1.0 - smoothstep(0.024, 0.125, abs(phase)));
    float wake = phase + 0.085;
    wave += 0.39 * sin(wake * 79.0) * (1.0 - smoothstep(0.023, 0.088, abs(wake)));
    float envelope = (1.0 - smoothstep(0.27, 0.38, radius)) * smoothstep(0.0, 0.085, age) *
        (1.0 - smoothstep(0.45, 1.0, age));
    return JSD_WEATHER_VECTOR(0.8*dx - 0.6*dz, 0.0, 0.6*dx + 0.8*dz) *
        (0.044 * wave * envelope * coverage / radius);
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
