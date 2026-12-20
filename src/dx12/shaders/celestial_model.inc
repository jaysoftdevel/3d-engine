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
    float air = exp(-altitude * lerp(5.69, 3.4, haze));
    float horizon = exp(-altitude * 13.0);

    float3 night = float3(0.0013, 0.0029, 0.0067) + air * float3(0.0031, 0.0046, 0.0079);
    // Keep skylight out of the display shoulder. The long path through
    // marine air is brightest at the horizon, not across the whole sky.
    float3 molecular = float3(0.029, 0.119, 0.246) * (0.82 + 0.39 * cosine * cosine);
    float3 blue = lerp(molecular, float3(0.373, 0.567, 0.641), air * (0.73 + 0.27 * air));
    blue += float3(0.17, 0.126, 0.062) * horizon;
    blue = lerp(blue, diffuseSky * (0.78 + 0.38 * air), 0.82 * cover + 0.16 * haze);
    float3 color = lerp(night, blue, day);

    // Low sun: a broad mauve belt opposite the solar azimuth, and a narrow
    // amber band below the blue hour. Both lose saturation in overcast skies.
    float toward = clamp(cosine, 0.0, 1.0);
    float amber = toward * toward * toward;
    float low = smoothstep(-0.02, 0.08, solar.y) * (1.0 - smoothstep(0.12, 0.43, solar.y));
    // A broad forward-scattering belt fades into blue away from the sun.
    // This is integrated sky light. The disc and its bloom remain separate.
    float apricot = amber * low * (1.0 - 0.92 * cover);
    color = lerp(color, float3(0.92, 0.45, 0.21) * (0.56 + 0.67 * air), apricot * 0.81);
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
    float aureole = (0.27 + 0.21 * sunset) / (1.0 + r2 * scatter * (1.0 - 0.64 * sunset)) +
                     1.96 / (1.0 + r2 * 5100.0);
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
    float radius = 0.00042 + bright * 0.00077;
    float width2 = radius * radius + pixelAngle * pixelAngle * 0.30;
    float coverage = (radius * radius / width2) * exp(-dot(offset, offset) / width2);
    float warmth = float(skyScramble(h) & 255u) / 255.0;
    float3 tint = lerp(float3(0.64, 0.79, 1.0), float3(1.0, 0.82, 0.60), warmth * warmth);
    return tint * coverage * (0.125 + 1.18 * bright * bright);
}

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
    float3 halo = tint * intensity * phase * h * (0.035 / (1.0 + r2 / (radius * radius * 9.0))
        + 0.004 / (1.0 + r2 * 119.0));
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

float3 skyClouds(float3 background, float3 ray, float3 solar, float3 sunTint, float3 glow,
                  float3 lunar, float moonPower, float4 cameraTime, float4 layer,
                  float amount, float density, float quality, float pixelAngle) {
    if (quality < 0.5 || amount <= 0.0 || density <= 0.0 || ray.y <= 0.01 || layer.y <= 0.0)
        return background;
    float height = layer.x + 0.31 * layer.y - cameraTime.y;
    if (height <= 0.0) return background;
    float path = height / sqrt(ray.y * ray.y + 0.0025);
    float2 projected = cameraTime.xz + ray.xz * path - layer.zw * (cameraTime.w * 0.62);
    float2 p = projected * 0.0042;
    float2 uv = float2(0.83 * p.x - 0.56 * p.y, 0.56 * p.x + 0.83 * p.y);
    float bulk = cloudNoise(uv);
    float2 q = cloudOctave(uv);
    float lobes = cloudNoise(q);
    float field = 0.5 + 0.56 * (bulk - 0.5) + 0.26 * (lobes - 0.5);

    // Curl successive octaves around the lower-frequency cloud bodies.
    // Fade features that project below one pixel near the horizon.
    float footprint = (0.0042 * path * pixelAngle) / max(ray.y, 0.05);
    if (quality >= 2.0 && footprint < 0.19) {
        q = cloudOctave(q) * 1.36 + float2(bulk, lobes) * 1.64;
        float plumes = cloudNoise(q);
        field += 0.154 * (plumes - 0.5) * (1.0 - smoothstep(0.06, 0.19, footprint));
        if (quality >= 3.0 && footprint < 0.075) {
            q = cloudOctave(q) * 1.35 + plumes * 1.52;
            float knots = cloudNoise(q);
            field += 0.098 * (knots - 0.5) * (1.0 - smoothstep(0.024, 0.075, footprint));
            if (quality >= 4.0 && footprint < 0.027) {
                q = cloudOctave(q) * 1.4 + knots * 1.15;
                field += 0.059 * (cloudNoise(q) - 0.5) * (1.0 - smoothstep(0.008, 0.027, footprint));
                if (footprint < 0.01)
                    field += 0.031 * (cloudNoise(cloudOctave(q) * 1.32) - 0.5)
                        * (1.0 - smoothstep(0.003, 0.01, footprint));
            }
        }
    }
    float excess = field - (0.812 - 0.64 * amount);
    float mass = smoothstep(-0.066, 0.207, excess);
    float opticalDepth = mass * density * (1.5 + 0.048 * layer.y) * (1.4 - 0.4 * ray.y);
    float opacity = (1.0 - exp(-opticalDepth)) * smoothstep(0.015, 0.166, ray.y);
    if (opacity <= 0.0001) return background;
    float2 towardSun = float2(0.83 * solar.x - 0.56 * solar.z, 0.56 * solar.x + 0.83 * solar.z);
    float litFace = clamp(0.53 + 2.78 * (bulk - cloudNoise(uv + towardSun * 0.24)) + 1.8 * (field - bulk), 0.0, 1.0);
    float day = smoothstep(-0.16, 0.25, solar.y);
    float dusk = smoothstep(-0.29, -0.035, solar.y) * (1.0 - smoothstep(0.016, 0.22, solar.y));
    float dense = smoothstep(0.38, 0.93, amount);
    float forwardLight = 1.0 / (1.0 + 13.0 * max(0.0, 1.0 - dot(ray, solar)));
    float rim = (1.0 - mass) * (0.15 + 2.45 * forwardLight);
    float3 lit = lerp(sunTint, float3(1.0, 0.36, 0.13), dusk);
    float3 diffuse = lerp(float3(0.306, 0.417, 0.50), float3(0.212, 0.268, 0.305), dense);
    diffuse *= day * (1.0 - 0.52 * mass - 0.14 * bulk);
    diffuse += float3(0.067, 0.073, 0.117) * dusk;
    float sunlight = (day + dusk * 0.62) * (1.0 - 0.84 * dense);
    diffuse += lit * sunlight * (litFace * (0.98 - mass * 0.64) + rim);
    float silver = moonPower / (1.0 + 19.0 * max(0.0, 1.0 - dot(ray, lunar)));
    // Thick clouds still have relief on a moonless night. Airglow and
    // skylight penetrate their edges more readily than the dense cores.
    float airglow = (1.0 - day) * (0.44 + 1.48 * (1.0 - bulk) + 0.6 * (1.0 - mass));
    diffuse += float3(0.0018, 0.0034, 0.0067) * airglow;
    diffuse += float3(0.46, 0.60, 0.89) * silver * (0.024 - 0.021 * mass);
    diffuse += glow * (1.6 - 0.49 * mass);
    return lerp(background, diffuse, opacity);
}
)
