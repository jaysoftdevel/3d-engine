JSD_CELESTIAL_TEXT(
// All radiance is scene-linear. The horizon path length and the scattering angle
// are independent, so the sky seen through the rear window differs from the view
// into the sun. Keep the unlit zenith separate from the street's ambient light.
float3 skyScattering(float3 ray, float3 solar, float3 diffuseSky, float aerosol, float cloudAmount) {
    float altitude = clamp(ray.y, 0.0, 1.0);
    float day = smoothstep(-0.15, 0.25, solar.y);
    float dusk = smoothstep(-0.32, -0.042, solar.y) * (1.0 - smoothstep(0.005, 0.29, solar.y));
    float haze = smoothstep(1.45, 4.2, aerosol);
    float cover = smoothstep(0.29, 0.94, cloudAmount);
    float cosine = clamp(dot(ray, solar), -1.0, 1.0);
    // Small-angle approximation for atmospheric curvature. A short blue
    // molecular column at the zenith looks through a pale aerosol layer
    // near the sea. Weather shifts the optical depth of the two independently.
    float air = exp(-altitude * lerp(8.7, 4.7, haze));
    float horizon = exp(-altitude * 22.0);
    float forwardMie = 1.0 / (1.0 + 5.2 * (1.0 - cosine));
    float3 night = float3(0.0015, 0.0030, 0.0071) + air * float3(0.0040, 0.0084, 0.0129);
    float3 molecular = float3(0.018, 0.084, 0.206) * (0.81 + 0.42 * cosine * cosine);
    float3 marine = float3(0.258, 0.328, 0.461) + float3(0.179, 0.141, 0.064) * horizon;
    float3 blue = lerp(molecular, marine, air * (0.77 + 0.23 * air));
    blue += float3(0.105, 0.085, 0.054) * forwardMie * (0.66 + 1.6 * air + haze);
    float3 stratus = diffuseSky * float3(0.85, 0.63, 0.77) * (0.88 + 0.40 * air);
    blue = lerp(blue, stratus, 0.79 * cover + 0.17 * haze);
    float3 color = lerp(night, blue, day);

    // Low sun: a broad mauve belt opposite the solar azimuth, and a narrow
    // amber band below the blue hour. Both lose saturation in overcast skies.
    float toward = clamp(cosine, 0.0, 1.0);
    float amber = toward * toward * toward;
    float low = smoothstep(-0.02, 0.08, solar.y) * (1.0 - smoothstep(0.12, 0.43, solar.y));
    // A broad forward-scattering belt fades into blue away from the sun.
    // This is integrated sky light. The disc and its bloom remain separate.
    float apricot = amber * low * (1.0 - 0.92 * cover) * (0.28 + 0.72 * exp(-4.3 * altitude));
    color = lerp(color, float3(0.78, 0.38, 0.16) * (0.52 + 0.66 * air), apricot * 0.72);
    float belt = max(0.0, -cosine) * exp(-180.0 * (altitude - 0.12) * (altitude - 0.12));
    float3 twilight = float3(0.014, 0.039, 0.108) + air * float3(0.082, 0.094, 0.137);
    twilight += (1.0 - 0.86 * cover) * (float3(0.105, 0.042, 0.052) * belt
        + float3(0.44, 0.124, 0.020) * air * amber + float3(0.23, 0.075, 0.014) * horizon);
    color = lerp(color, twilight, dusk);
    float3 below = lerp(night, float3(0.17, 0.16, 0.15), day);
    return lerp(below, color, smoothstep(-0.15, -0.002, ray.y));
}

// Angular footprint is continuous at the panorama seam and at the poles.
// Broaden sub-pixel discs and conserve their integrated power at reduced resolution.
float3 solarRadiance(float3 ray, float3 solar, float3 illuminance, float radius, float pixelAngle, float cloudAmount) {
    float3 delta = ray - solar;
    float r2 = dot(delta, delta);
    float width = max(radius, pixelAngle * 0.58);
    float edge = max(1e-8, width * pixelAngle * 1.12);
    float disc = 1.0 - smoothstep(width * width - edge, width * width + edge, r2);
    float energy = min(1.0, (0.00465 * 0.00465) / (width * width));
    float limb = 1.0 - 0.32 * clamp(r2 / (width * width), 0.0, 1.0);
    float scatter = lerp(102.0, 25.0, smoothstep(0.27, 0.87, cloudAmount));
    float sunset = 1.0 - smoothstep(0.04, 0.38, solar.y);
    float aureole = (0.19 + 0.19 * sunset) / (1.0 + r2 * scatter * (1.0 - 0.64 * sunset)) +
                     1.36 / (1.0 + r2 * 1900.0) + 1.24 / (1.0 + r2 * 23150.0);
    return illuminance * (disc * limb * energy * 11.6 + aureole) * smoothstep(-0.016, 0.012, ray.y);
}

uint skyScramble(uint n) {
    n ^= n >> 16u;
    n *= 0x7feb352du;
    n ^= n >> 15u;
    n *= 0x846ca68bu;
    return n ^ (n >> 16u);
}

// Seed one sparse candidate per celestial cube cell. Acceptance is proportional
// to solid angle so stars don't accumulate along the cube edges or at the poles.
float3 stellarRadiance(float3 ray, float pixelAngle, uint seed) {
    float3 axis = abs(ray);
    bool sideX = axis.x >= max(axis.y, axis.z);
    bool sideY = axis.y >= axis.z;
    float3 face = sideX ? ray.yzx : (sideY ? ray.zxy : ray.xyz);
    uint faceId = (sideX ? 0u : (sideY ? 2u : 4u)) + (face.z < 0.0 ? 1u : 0u);
    float major = max(0.001, abs(face.z));
    float2 pos = (face.xy / major + 1.0) * 72.0;
    float2 cell = floor(pos);
    uint key = uint(cell.x) + 151u * uint(cell.y) + 23917u * faceId;
    uint h = skyScramble(key ^ seed);
    if (float(h & 1023u) > 76.0 * major * major * major)
        return float3(0.0, 0.0, 0.0);
    float2 jitter = float2(float((h >> 10u) & 127u), float((h >> 17u) & 127u)) / 127.0;
    float2 local = (cell + 0.18 + 0.64 * jitter) / 72.0 - 1.0;
    float3 offset = face - normalize(float3(local, sign(face.z)));
    float magnitude = float((h >> 24u) & 255u) / 255.0;
    float bright = magnitude * magnitude * magnitude;
    float radius = 0.00047 + bright * 0.00062;
    float width2 = radius * radius + pixelAngle * pixelAngle * 0.30;
    float coverage = (radius * radius / width2) * exp(-dot(offset, offset) / width2);
    float warmth = float(skyScramble(h) & 255u) / 255.0;
    float3 tint = lerp(float3(0.64, 0.79, 1.0), float3(1.0, 0.82, 0.60), warmth * warmth);
    // Keep subpixel stars energy-normalized. Brighter objects have
    // a faint scattering skirt rather than a larger opaque disc.
    float skirt = 0.017 * bright * bright * exp(-dot(offset, offset) / (5.0 * width2));
    return tint * (coverage + skirt * radius * radius / width2) * (0.152 + 1.24 * bright * bright);
}

float cloudNoise(float2 p);
float3 lunarRadiance(float3 background, float3 ray, float3 solar, float3 lunar,
                     float radius, float intensity, float pixelAngle) {
    if (intensity <= 0.0) return background;
    float3 delta = ray - lunar;
    float r2 = dot(delta, delta);
    float h = smoothstep(-0.008, 0.06, ray.y);
    float width = max(radius, pixelAngle * 0.58);
    float edge = max(1e-8, width * pixelAngle * 1.12);
    float disc = 1.0 - smoothstep(width * width - edge, width * width + edge, r2);
    float3 tint = lerp(float3(1.0, 0.72, 0.47), float3(0.86, 0.92, 1.0), smoothstep(0.05, 0.52, lunar.y));
    float phase = clamp(0.5 - 0.5 * dot(solar, lunar), 0.0, 1.0);
    float3 halo = tint * intensity * phase * h * (0.047 / (1.0 + r2 / (radius * radius * 8.0))
        + 0.009 / (1.0 + r2 * 108.0));
    if (disc <= 0.0) return background + halo;
    float3 pole = abs(lunar.y) < 0.98 ? float3(0.0, 1.0, 0.0) : float3(0.0, 0.0, 1.0);
    float3 east = normalize(cross(pole, lunar));
    float3 north = cross(lunar, east);
    float2 p = float2(dot(delta, east), dot(delta, north)) / width;
    float limb = sqrt(max(0.0, 1.0 - dot(p, p)));
    float3 n = normalize(east * p.x + north * p.y - lunar * limb);
    float light = 0.012 + 0.988 * sqrt(max(0.0, dot(n, solar)));
    float2 ocean = p - float2(-0.27, 0.26), sea = p - float2(0.34, 0.09);
    float2 crater = p - float2(-0.15, -0.56);
    float albedo = 0.96 - 0.36 * exp(-9.0 * dot(ocean, ocean)) - 0.25 * exp(-15.0 * dot(sea, sea))
        + 0.17 * exp(-140.0 * dot(crater, crater));
    // Only resolve mare and regolith variation when the disc spans
    // enough samples. These coordinates stay locked to the lunar limb.
    float rock = cloudNoise(p * 4.1 + float2(2.70, 5.80));
    float highland = cloudNoise(p * 10.2 + rock * 1.72);
    albedo *= 1.0 + 0.46 * (rock - 0.5) * smoothstep(1.5, 5.0, radius / pixelAngle)
        + 0.30 * (highland - 0.5) * smoothstep(4.0, 16.0, radius / pixelAngle);
    float3 surface = tint * (intensity * light * albedo * radius * radius / (width * width));
    return lerp(background, surface, disc * h * smoothstep(0.0, 0.20, intensity)) + halo;
}

// World-anchored layer. The two broad octaves also drive the CPU's direct-light
// transmission (frontier/detail/sky_clouds.hpp). Finer erosion only affects the
// visible vapour, so it cannot make cast shadows pulse as the car moves.
float cloudCorner(uint key) {
    key = (key ^ (key >> 16u)) * 0x7feb352du;
    return float((key ^ (key >> 15u)) & 65535u) / 65535.0;
}
float cloudNoise(float2 p) {
    float2 cell = floor(p);
    float2 s = p - cell;
    s = s * s * (3.0 - 2.0 * s);
    uint key = uint(int(cell.x)) * 1664525u + uint(int(cell.y)) * 1013904223u;
    return lerp(lerp(cloudCorner(key), cloudCorner(key + 1664525u), s.x),
        lerp(cloudCorner(key + 1013904223u), cloudCorner(key + 1015568748u), s.x), s.y);
}
float2 cloudOctave(float2 p) {
    return float2(1.63 * p.x + 1.24 * p.y, 1.63 * p.y - 1.24 * p.x) + float2(4.3, -3.1);
}

// Interpolate adjacent lattice slices. The lower two octaves still use
// cloudNoise and the exact world-space weather projection used by the CPU.
float vaporNoise(float3 p) {
    float z = floor(p.z);
    float f = p.z - z;
    float2 shift = float2(37.0, 17.0);
    float2 base = p.xy + z * shift;
    return lerp(cloudNoise(base), cloudNoise(base + shift), f * f * (3.0 - 2.0 * f));
}
float cloudField(float2 p) {
    return 0.09 + 0.56 * cloudNoise(p) + 0.26 * cloudNoise(cloudOctave(p));
}
float3 skyClouds(float3 background, float3 ray, float3 solar, float3 sunTint, float3 glow,
                  float3 lunar, float moonPower, float4 cameraTime, float4 layer,
                  float amount, float density, float quality, float pixelAngle) {
    float baseHeight = layer.x - cameraTime.y;
    if (quality < 0.5 || amount <= 0.0 || density <= 0.0 || ray.y <= 0.01 ||
            layer.y <= 0.0 || baseHeight + 0.31 * layer.y <= 0.0)
        return background;
    float invElevation = 1.0 / sqrt(ray.y * ray.y + 0.0025);
    float2 origin = cameraTime.xz - layer.zw * (cameraTime.w * 0.62);
    float2 plane = (origin + ray.xz * (invElevation * baseHeight)) * 0.0042;
    float2 slope = ray.xz * (invElevation * layer.y * 0.0042);
    float2 uv = float2(0.83 * plane.x - 0.56 * plane.y, 0.56 * plane.x + 0.83 * plane.y);
    float2 drift = float2(0.83 * slope.x - 0.56 * slope.y, 0.56 * slope.x + 0.83 * slope.y);
    float2 toSun = float2(0.83 * solar.x - 0.56 * solar.z, 0.56 * solar.x + 0.83 * solar.z);
    float dense = smoothstep(0.38, 0.93, amount);
    float day = smoothstep(-0.16, 0.25, solar.y);
    float dusk = smoothstep(-0.29, -0.035, solar.y) * (1.0 - smoothstep(0.016, 0.22, solar.y));
    float forwardLight = 1.0 / (1.0 + 13.0 * max(0.0, 1.0 - dot(ray, solar)));
    float3 lit = lerp(sunTint * float3(1.0, 1.03, 1.13), float3(1.0, 0.36, 0.13), dusk);
    lit *= (day + dusk * 0.62) * (1.0 - 0.95 * dense);
    float silver = moonPower / (1.0 + 14.0 * max(0.0, 1.0 - dot(ray, lunar)));
    float3 nocturnal = glow * 1.30 + float3(0.0022, 0.0034, 0.0060) * (1.0 - day)
        + float3(0.009, 0.014, 0.024) * silver;
    float3 diffuse = day * lerp(float3(0.127, 0.169, 0.239), float3(0.172, 0.172, 0.226), dense);
    diffuse += float3(0.089, 0.079, 0.123) * dusk + nocturnal;
    float threshold = 0.812 - 0.64 * amount;
    float path = (baseHeight + 0.31 * layer.y) * invElevation;
    float footprint = 0.0042 * path * invElevation * pixelAngle;
    float detail = 1.0 - smoothstep(0.040, 0.147, footprint);
    float fine = 1.0 - smoothstep(0.012, 0.075, footprint);
    // Keep sampling patterns fixed in altitude as the camera moves. One
    // slice on Low, several on Medium, full relief on High and Ultra.
    int count = quality >= 3.5 ? 20 : (quality >= 2.5 ? 12 : (quality >= 1.5 ? 5 : 1));
    float stepHeight = 1.0 / float(count);
    float stepDepth = density * (4.90 + 0.085 * layer.y) * (1.0 + 0.64 * (1.0 - ray.y)) * stepHeight;
    // Filter the density profile across the physical width of a
    // slice. Long grazing rays otherwise reveal regular horizontal bands.
    float slice = min(0.55, length(drift) * stepHeight);
    float broadening = count > 1 ? 0.29 * slice : 0.036;
    float transmittance = 1.0;
    float3 scatter = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < count; ++i) {
        float h = count == 1 ? 0.31 : (float(i) + 0.5) * stepHeight;
        float2 p = uv + drift * (h + (h - 0.31) * 0.45 * (1.0 - dense));
        float raw = cloudField(p);
        // Flat condensation base and rounded towers. The high wisps and
        // curling sides grow out of the same coarse bodies as their shadows.
        float rise = h - 0.27;
        float shape = raw - threshold - rise * rise * (0.55 - 0.17 * dense);
        if (shape < -0.19) continue;
        // Contract the finest octaves around the mid-layer. This keeps
        // near-horizontal marches from skipping several noise cells in a
        // single step while retaining the main cloud's full parallax.
        float2 detailXY = uv + drift * (0.31 + (h - 0.31) * 0.71);
        float3 w = float3(cloudOctave(cloudOctave(detailXY)), h * 2.69);
        float body = vaporNoise(w);
        shape += 0.188 * (body - 0.49);
        if (quality >= 2.5 && detail > 0.0 && shape > -0.13) {
            float2 warp = uv + drift * (0.31 + (h - 0.31) * 0.38);
            w = float3(cloudOctave(cloudOctave(cloudOctave(warp))) * 1.56, w.z * 2.15) + body * 1.45;
            float fringe = vaporNoise(w);
            shape += 0.097 * (fringe - 0.51) * detail;
            if (quality >= 3.5 && fine > 0.0)
                shape += 0.064 * (vaporNoise(w * 2.58 + fringe * 1.08) - 0.52) * fine;
        }
        float mass = smoothstep(-0.016 - broadening, 0.090 + broadening, shape) * smoothstep(0.0, 0.105, h);
        if (mass <= 0.0001) continue;
        // A short density probe toward the sun darkens the interior and
        // leaves a bright rim where the direct light exits a cloud bank.
        float probe = cloudField(p + toSun * 0.20);
        float above = rise + 0.33 * solar.y;
        float occlusion = smoothstep(-0.045, 0.159, probe - threshold - 0.52 * above * above);
        float illumination = (1.0 - 0.86 * occlusion) * (1.0 - 0.41 * mass) * (0.60 + 0.87 * h);
        float rim = (1.0 - mass) * (0.105 + 1.96 * forwardLight);
        float under = 0.65 + 0.56 * h + 0.38 * (1.0 - mass) + 0.51 * (0.5 - body);
        float selfShadow = clamp(0.65 + 1.95 * (raw - probe) + 1.42 * (body - 0.5), 0.14, 1.35);
        float3 incoming = diffuse * under + lit * (illumination * selfShadow + rim);
        float extinguished = 1.0 - exp(-stepDepth * mass);
        scatter += incoming * (transmittance * extinguished);
        transmittance *= 1.0 - extinguished;
        if (transmittance < 0.006) break;
    }
    if (quality > 2.5 && transmittance > 0.035 && dense < 1.0) {
        // A slower, high ice layer seen through gaps between the cumuli.
        float2 high = (cameraTime.xz - layer.zw * (cameraTime.w * 1.22)) * 0.00087
            + ray.xz * (1.31 / sqrt(ray.y * ray.y + 0.079));
        float bank = cloudNoise(high * 2.2);
        high += cloudNoise(cloudOctave(high) * 1.66) * 0.094;
        high = float2(2.6 * high.x - 1.7 * high.y, 3.8 * high.x + 7.7 * high.y);
        float filaments = 0.44 * cloudNoise(high) + 0.31 * cloudNoise(high * 2.46) + 0.25 * cloudNoise(high * 8.52);
        float ice = smoothstep(0.46, 0.83, filaments) * smoothstep(0.19, 0.73, bank);
        float highCover = 0.135 * ice * (1.0 - dense) * smoothstep(0.04, 0.30, amount);
        float3 cirrus = diffuse * 0.85 + lit * (0.28 + 0.22 * forwardLight);
        background = lerp(background, cirrus, highCover * smoothstep(0.05, 0.24, ray.y));
    }
    // Air between camera and cloud should not transmit the solar
    // disc through a dense bank. Only atmospheric radiance fills the gap.
    float cloudWeight = smoothstep(0.015, 0.119, ray.y) * smoothstep(0.0, 0.09, amount);
    float3 airlight = min(background, diffuse * 2.7 + lit * 0.31);
    float3 color = background * transmittance
        + lerp(airlight * (1.0 - transmittance), scatter, exp(-0.00026 * path));
    return lerp(background, color, cloudWeight);
}
)
