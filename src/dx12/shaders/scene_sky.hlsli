struct ScreenVertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
ScreenVertex fullscreenVs(uint vertex : SV_VertexID) {
    ScreenVertex output;
    output.uv = float2((vertex << 1) & 2, vertex & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

uint skyStarHash(uint2 cell) {
    uint hash = cell.x * 1664525u + cell.y * 1013904223u + 73021u;
    hash ^= hash >> 16;
    hash *= 2246822519u;
    hash ^= hash >> 13;
    return hash;
}

float3 filteredStars(float3 ray) {
    const int2 grid = int2(560, 280);
    float2 uv = panoramaUv(ray);
    float2 dx = ddx(uv), dy = ddy(uv);
    // Longitude wraps at the panorama seam.
    dx.x -= round(dx.x);
    dy.x -= round(dy.x);
    float2 position = uv * grid;
    int2 cell = int2(floor(position));
    float2 pixel = (abs(dx) + abs(dy)) * grid * 0.44;
    float visibility = 1.0 - smoothstep(0.52, 1.20, max(pixel.x, pixel.y));
    float3 sky = 0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 nearCell = cell + int2(i, j);
            uint2 key = uint2((nearCell.x + grid.x) % grid.x, clamp(nearCell.y, 0, grid.y - 1));
            uint hash = skyStarHash(key);
            if ((hash & 1023u) >= 4u) continue;
            float2 positionInCell = 0.23 + 0.54 * float2((hash >> 10) & 63u, (hash >> 16) & 63u) / 63.0;
            float brightness = float((hash >> 22) & 127u) / 127.0;
            float radius = lerp(0.058, 0.133, brightness * brightness);
            float2 widthSquared = radius * radius + pixel * pixel;
            float2 delta = position - float2(nearCell) - positionInCell;
            // Integrate unresolved stars across the pixel while conserving their energy.
            float coverage = radius * radius * rsqrt(widthSquared.x * widthSquared.y) *
                exp(-dot(delta, delta / widthSquared));
            float warmth = float((hash >> 29) & 7u) / 7.0;
            float3 tint = lerp(float3(0.72, 0.85, 1.0), float3(1.0, 0.86, 0.71), warmth);
            sky += tint * coverage * (0.055 + 0.31 * pow(brightness, 6.0));
        }
    }
    return sky * visibility;
}

[earlydepthstencil]
float4 skyPs(ScreenVertex input) : SV_Target {
    if (effects.y < 0.5) return float4(skyAmbient.rgb, 1.0);
    float4 world = mul(inverseViewProjection, float4(input.uv * float2(2, -2) + float2(-1, 1), 0.03, 1));
    float3 ray = normalizeOr(world.xyz / max(0.0001, world.w) - eyeTime.xyz, float3(0, 1, 0));
    float vertical = saturate(ray.y);
    float sunlight = max(0.0, dot(ray, sunDirection.xyz));
    float twilight = atmosphere.x * smoothstep(-0.25, -0.045, sunDirection.y)
        * (1.0 - smoothstep(0.035, 0.27, sunDirection.y));
    float3 zenith = skyAmbient.rgb * float3(0.64, 0.83, 1.19);
    // Let the horizon share the atmospheric illumination used by the streets below it.
    float horizonHaze = max(0.34 * twilight, 0.79 * saturate(atmosphere.y));
    float3 horizon = lerp(skyAmbient.rgb * 1.45, aerialFogColor(), horizonHaze);
    horizon += aerialColor.rgb * twilight * smoothstep(0.48, 0.96, sunlight) *
        (0.31 * (1.0 - 0.74 * saturate(atmosphere.y)));
    float3 color = lerp(horizon, zenith, pow(vertical, 0.52));
    color = lerp(groundFog.rgb, color, smoothstep(-0.15, 0.02, ray.y));
    if (resources.x != noImage && panorama.y > 0) {
        Texture2D<float4> image = ResourceDescriptorHeap[resources.x];
        float2 uv = panoramaUv(ray);
        float2 dx = ddx(uv), dy = ddy(uv);
        dx.x -= round(dx.x);
        dy.x -= round(dy.x);
        color = lerp(color, min(image.SampleGrad(panoramaSampler, uv, dx, dy).rgb, 48.0), panorama.y);
    }
    // Integrate the small solar disc across a pixel and reduce its peak when clouds broaden it.
    float discRadius = max(0.00025, sunDirection.w);
    float discRadiusSquared = discRadius * discRadius;
    float solarChordSquared = 2.0 * (1.0 - saturate(sunlight));
    float pixelWidth = max(1e-7, 0.62 * fwidth(solarChordSquared));
    float discCoverage = 1.0 - smoothstep(discRadiusSquared - pixelWidth,
        discRadiusSquared + pixelWidth, solarChordSquared);
    const float clearDiscRadiusSquared = 0.00465 * 0.00465;
    float disc = 8.0 * discCoverage * min(1.0, clearDiscRadiusSquared / max(discRadiusSquared, pixelWidth));
    float halo = 0.29 * pow(sunlight, lerp(22.0, 7.0, saturate(atmosphere.y)));
    color += sunColorIntensity.rgb * sunColorIntensity.a * (halo + disc);
    float cloudOpacity = 0;
    if (atmosphere.z > 0 && ray.y > 0.01) {
        float3 p = float3(ray.xz / (0.28 + ray.y), 0) * 3.9 + float3(eyeTime.w * 0.014, 0, 0);
        float clouds = valueNoise(p) * 0.59 + valueNoise(p * 2.07) * 0.26 + valueNoise(p * 4.13) * 0.15;
        float coverage = smoothstep(0.91 - atmosphere.z * 0.56, 1.01 - atmosphere.z * 0.45, clouds);
        float receivingSun = saturate(sunColorIntensity.a / 2.87);
        float3 tint = lerp(horizon * (0.71 - atmosphere.y * 0.23), sunColorIntensity.rgb * 0.51,
            0.29 * sunlight * receivingSun);
        cloudOpacity = coverage * smoothstep(0.02, 0.17, ray.y);
        color = lerp(color, tint, cloudOpacity * (1.0 - panorama.y * 0.61));
    }
    if (atmosphere.w > 0) {
        float horizonVisibility = smoothstep(0.045, 0.38, ray.y);
        color += filteredStars(ray) * atmosphere.w * horizonVisibility * (1.0 - 0.98 * cloudOpacity) *
            (1.0 - 0.88 * saturate(atmosphere.y));
    }
    if (froxelGrid.x != 0) {
        float distanceMetres = rcp(max(aerialColor.w, 0.0001));
        color = applyFog(color, eyeTime.xyz + ray * distanceMetres, distanceMetres);
    }
    return float4(max(color, 0), 1.0);
}

