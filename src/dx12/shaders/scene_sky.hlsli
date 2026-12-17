struct ScreenVertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
ScreenVertex fullscreenVs(uint vertex : SV_VertexID) {
    ScreenVertex output;
    output.uv = float2((vertex << 1) & 2, vertex & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

uint skyStarHash(uint2 cell) {
    uint hash = cell.x * 1664525u + cell.y * 1013904223u + uint(celestialOptions.z);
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

float3 lunarDisc(float3 background, float3 direction) {
    float moonIntensity = celestialOptions.x;
    if (moonIntensity <= 0.0) return background;
    float3 moon = moonDirectionRadius.xyz;
    float radius = moonDirectionRadius.w;
    float3 offset = direction - moon;
    float radiusSquared = radius * radius;
    float distanceSquared = dot(offset, offset);
    float edge = max(1e-7, 0.55 * fwidth(distanceSquared));
    float opacity = 1.0 - smoothstep(radiusSquared - edge, radiusSquared + edge, distanceSquared);
    float heightFade = smoothstep(-0.008, 0.06, direction.y);
    float halo = 0.025 * exp(-distanceSquared / (radiusSquared * 13.0));
    float3 tint = lerp(float3(1.0, 0.79, 0.61), float3(0.88, 0.92, 1.0), smoothstep(0.07, 0.53, moon.y));
    if (opacity <= 0.0) return background + tint * (halo * moonIntensity * heightFade);
    float3 east = normalize(cross(abs(moon.y) < 0.98 ? float3(0, 1, 0) : float3(0, 0, 1), moon));
    float3 north = cross(moon, east);
    float2 p = float2(dot(offset, east), dot(offset, north)) / radius;
    float limb = sqrt(saturate(1.0 - dot(p, p)));
    float3 normal = normalize(east * p.x + north * p.y - moon * limb);
    float light = 0.018 + 0.982 * sqrt(saturate(dot(normal, sunDirection.xyz)));
    float2 maria = p - float2(-0.28, 0.25), seas = p - float2(0.34, -0.14), crater = p - float2(-0.38, -0.47);
    float albedo = 0.96 - 0.29 * exp(-8.0 * dot(maria, maria)) - 0.22 * exp(-14.0 * dot(seas, seas))
        + 0.12 * exp(-65.0 * dot(crater, crater));
    return lerp(background, tint * (moonIntensity * light * albedo),
        opacity * heightFade * smoothstep(0.0, 0.20, moonIntensity)) + tint * (halo * moonIntensity * heightFade);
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
        float3 imageColor = min(image.SampleGrad(panoramaSampler, uv, dx, dy).rgb, 48.0);
        if (celestialOptions.y > 0.5)
            imageColor /= 1.0 + max(0.0, dot(imageColor, float3(0.2126, 0.7152, 0.0722)) - 0.92);
        color = lerp(color, imageColor, panorama.y);
    }
    // Integrate the small solar disc across a pixel and reduce its peak when clouds broaden it.
    float discRadius = max(0.00025, sunDirection.w);
    float discRadiusSquared = discRadius * discRadius;
    float3 sunOffset = ray - sunDirection.xyz;
    float solarChordSquared = dot(sunOffset, sunOffset);
    float pixelWidth = max(1e-7, 0.62 * fwidth(solarChordSquared));
    float discCoverage = 1.0 - smoothstep(discRadiusSquared - pixelWidth,
        discRadiusSquared + pixelWidth, solarChordSquared);
    const float clearDiscRadiusSquared = 0.00465 * 0.00465;
    float disc = 8.0 * discCoverage * min(1.0, clearDiscRadiusSquared / max(discRadiusSquared, pixelWidth));
    float halo = 0.29 * pow(sunlight, lerp(22.0, 7.0, saturate(atmosphere.y)));
    float sunHorizon = celestialOptions.y > 0.5 ? smoothstep(-0.018, 0.008, ray.y) : 1.0;
    color += sunColorIntensity.rgb * sunColorIntensity.a * (halo + disc) * sunHorizon;
    if (atmosphere.w > 0) {
        float3 starRay = normalizeOr(float3(dot(ray, starBasisX.xyz), dot(ray, starBasisY.xyz), dot(ray, starBasisZ.xyz)), ray);
        float horizonVisibility = smoothstep(0.045, 0.38, ray.y);
        color += filteredStars(starRay) * atmosphere.w * horizonVisibility * (1.0 - 0.88 * saturate(atmosphere.y));
    }
    color = lunarDisc(color, ray);
    float3 glow = horizonRadiance(ray,horizonDirection.xyz,horizonLight.rgb);
    color += glow;
    if (atmosphere.z > 0 && ray.y > 0.01) {
        float2 intersection = eyeTime.xz + ray.xz * max(16.0, cloudLayer.x - eyeTime.y) / (0.17 + ray.y);
        float3 p = float3((intersection - cloudLayer.zw * eyeTime.w * 0.62) * 0.0061, 0.27);
        float clouds = valueNoise(p) * 0.59 + valueNoise(p * 2.07 + 3.1) * 0.26 + valueNoise(p * 4.13) * 0.15;
        float threshold = 0.78 - atmosphere.z * 0.42;
        float coverage = smoothstep(threshold, threshold + 0.17, clouds);
        float thickness = smoothstep(threshold + 0.01, threshold + 0.29, clouds);
        float receivingSun = saturate(sunColorIntensity.a / 2.87);
        float forwardLight = pow(sunlight, 6.0) * (0.23 * receivingSun + 0.31 * twilight);
        float3 ambient = horizon * lerp(0.93, 0.51, thickness) + glow * lerp(1.23, 0.71, thickness);
        float3 rim = lerp(sunColorIntensity.rgb, float3(1.0, 0.39, 0.17), twilight);
        float3 tint = ambient + rim * forwardLight * (1.0 - thickness * 0.69);
        float cloudOpacity = coverage * smoothstep(0.014, 0.132, ray.y) * lerp(0.68, 0.96, saturate(cloudLayer.y / 130.0));
        color = lerp(color, tint, cloudOpacity * (1.0 - panorama.y * 0.61));
    }
    if (froxelGrid.x != 0) {
        float distanceMetres = rcp(max(aerialColor.w, 0.0001));
        color = applyFog(color, eyeTime.xyz + ray * distanceMetres, distanceMetres);
    }
    return float4(max(color, 0), 1.0);
}

