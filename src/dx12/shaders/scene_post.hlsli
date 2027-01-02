#define JSD_DISPLAY_RGB float3
#define JSD_DISPLAY_TEXT(...) __VA_ARGS__
#include "display_transfer.inc"
#undef JSD_DISPLAY_TEXT
#undef JSD_DISPLAY_RGB

float lensInverseDepth(Texture2D<float> depth, int2 size, float2 uv);
float closeWeight(float2 uv) {
    if (sceneFeatures.x == noImage || postLensRange.x <= 0.0) return 0.0;
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    uint w, h;
    depth.GetDimensions(w, h);
    float z = rcp(lensInverseDepth(depth, int2(w, h), uv));
    return 1.0 - smoothstep(12.0, 40.0, z);
}
float3 speedResolve(Texture2D<float4> image, float2 uv, float3 color, out float edge) {
    float2 center = speedSubject.xy;
    float2 delta = uv - center;
    float2 subjectRadius = max(speedSubject.zw, float2(0.05, 0.05));
    float ellipse = length(delta / subjectRadius);
    edge = smoothstep(1.0, 1.24, ellipse);
    float radius = length((uv - 0.5) * float2(2.0, 1.72));
    float outer = smoothstep(0.42, 1.10, radius);
    float middle = smoothstep(0.14, 0.55, radius);
    float ground = smoothstep(0.04, 0.44, uv.y - 0.5);
    float closeRange = closeWeight(uv);
    float amount = speedOptions.x * closeRange * edge * saturate(0.51 * middle + 0.49 * outer + 0.63 * ground);
    if (amount > 0.002) {
        // Keep the focus on the road even when the car is off centre.
        float2 span = (uv - 0.5) * (0.043 * middle + 0.108 * outer + 0.092 * ground) * speedOptions.x * closeRange;
        float3 trail = color * 0.46;
        float weights = 0.46;
        uint samples = outer > 0.32 ? 12 : 6;
        [loop] for (uint j = 1; j <= samples; ++j) {
            float t = (float(j) - 0.34) / float(samples);
            float2 tap = uv - span * t;
            float2 offset = (tap - center) / subjectRadius;
            float weight = closeWeight(tap) * (1.0 - 0.55 * t) * smoothstep(1.0, 1.54, dot(offset, offset));
            float3 sampleLight = image.SampleLevel(clampSampler, tap, 0).rgb;
            float peak = max(sampleLight.r, max(sampleLight.g, sampleLight.b));
            weight *= 1.0 + 0.64 * smoothstep(0.70, 2.50, peak);
            trail += sampleLight * weight;
            weights += weight;
        }
        color = lerp(color, trail / weights, amount);
    }
    if (speedOptions.y > 0.0001) {
        float sector = atan2(delta.y, delta.x * sourceSize.x / sourceSize.y + 1e-6) * (28.0 / (2.0 * pi));
        float ray = floor(sector + 0.5);
        float variation = noiseHash(float3(ray, 2.0, 0.3));
        float progress = frac(speedOptions.w + variation);
        float end = 0.70 + 0.49 * progress;
        float lengthScale = 1.0 + 0.50 * speedOptions.z;
        float lengthAlong = (0.10 + 0.12 * variation) * lengthScale;
        float streak = 1.0 - smoothstep(0.045, 0.115 + min(fwidth(sector) * 0.35, 0.08), abs(sector - ray));
        float pulse = smoothstep(end - lengthAlong, end - 0.55 * lengthAlong, radius) *
            (1.0 - smoothstep(end - 0.018, end + 0.02, radius));
        float fade = smoothstep(0.0, 0.24, progress) * (1.0 - smoothstep(0.80, 1.0, progress));
        color += float3(0.18, 0.43, 0.68) * speedOptions.y * closeRange * streak * pulse * fade * outer * edge;
    }
    return color;
}

float3 resolveHdr(Texture2D<float4> image, float2 uv, float2 footprint) {
    [branch] if (upVector.w <= 1.1) return image.SampleLevel(clampSampler, uv, 0).rgb;
    // A luminance-weighted supersample resolve keeps isolated HDR pixels from flooding the output pixel.
    const float3 luminance = float3(0.2126, 0.7152, 0.0722);
    float2 step = footprint * 0.25;
    float3 a = image.SampleLevel(clampSampler, uv + step * float2(-1, -1), 0).rgb;
    float3 b = image.SampleLevel(clampSampler, uv + step * float2( 1, -1), 0).rgb;
    float3 c = image.SampleLevel(clampSampler, uv + step * float2(-1,  1), 0).rgb;
    float3 d = image.SampleLevel(clampSampler, uv + step * float2( 1,  1), 0).rgb;
    float4 weights = rcp(1.0 + max(0.0, float4(dot(a, luminance), dot(b, luminance), dot(c, luminance), dot(d, luminance))));
    return (a * weights.x + b * weights.y + c * weights.z + d * weights.w) / dot(weights, 1.0);
}

float2 shutterMotion(float4 surface) {
    float2 motion = surface.xy * displaySize.xy * postMotion.x;
    if (surface.z <= 0.0 || surface.w <= 0.0 || any(!isfinite(motion))) return 0.0;
    float limit = postMotion.y * displaySize.y / 1080.0;
    return motion * min(1.0, limit / max(0.001, length(motion)));
}

float4 motionResolvePs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    Texture2D<float4> vectors = ResourceDescriptorHeap[temporalResources.x];
    uint width, height;
    vectors.GetDimensions(width, height);
    int2 dimensions = int2(width, height);
    float2 uv = input.uv;
    int2 sourcePixel = clamp(int2(uv * sourceSize.xy), 0, int2(sourceSize.xy) - 1);
    float4 center = image.Load(int3(sourcePixel, 0));
    const float alphaFloor = temporalResources.w != 0u ? 0.0 : 0.995;
    float4 surface = vectors.Load(int3(clamp(int2((uv + temporalOptions.xy) * dimensions), 0, dimensions - 1), 0));
    float nearField = surface.w > 0.0 ? 1.0 - smoothstep(12.0, 40.0, surface.w) : 0.0;
    float2 motion = shutterMotion(surface) * nearField;
    float roadExposure = 1.0, slope = 0.0, tail = 0.0;
    [branch] if (postMotion.w > 0.0) {
        float2 delta = (uv - 0.5) * float2(2.0, 1.72);
        float2 offset = (uv - speedSubject.xy) / max(0.05, speedSubject.zw);
        float mask = (1.0 - smoothstep(0.82, 1.36, dot(offset, offset))) *
                     (1.0 - smoothstep(10.0, 17.0, surface.w));
        float flow = postMotion.w * (2.0 - postMotion.w);
        float edge = smoothstep(0.06, 1.06, dot(delta, delta));
        float road = nearField * smoothstep(0.035, 0.41, uv.y - 0.5);
        float sweep = 0.34 + edge * (0.83 + nearField * 0.91) + road * 1.32;
        roadExposure = lerp(1.0, sweep, flow) * (1.0 - mask);
        roadExposure = min(roadExposure, postMotion.y * displaySize.y / (1080.0 * max(0.001, length(motion))));
        motion *= roadExposure;
        // Project samples onto the local road plane. Reject discontinuities.
        float2 grad = float2(ddx(surface.w), ddy(surface.w));
        float dz = dot(grad, motion) / max(0.01, surface.w);
        slope = abs(dz) < 0.46 ? dz * flow : 0.0;
        tail = flow * (0.36 * edge + 0.11 * road);
    }
    float span = length(motion);
    [branch] if (span < 0.75 || center.a < alphaFloor) return center;
    int count = min(int(postMotion.z) / 2, max(2, int(ceil(span * 0.23))));
    float3 sum = center.rgb;
    float total = 1.0;
    float3 revealed = 0.0;
    float revealedWeight = 0.0, shutterWeight = 1.0;
    [loop] for (int i = -count; i <= count; ++i) {
        if (i == 0) continue;
        float phase = float(i) / float(2 * count);
        // Here motion points from the current pixel to its previous position.
        float offset = phase + abs(phase) * tail;
        float2 tapUv = uv + motion * offset * displaySize.zw;
        if (any(tapUv < 0.0) || any(tapUv >= 1.0)) continue;
        int2 motionPixel = clamp(int2((tapUv + temporalOptions.xy) * dimensions), 0, dimensions - 1);
        float4 tap = vectors.Load(int3(motionPixel, 0));
        if (!(tap.w > 0.0 && tap.w < 40.0)) continue;
        float kernel = (1.0 - 2.4 * phase * phase) * (1.0 + sign(phase) * tail) *
            (1.0 - smoothstep(12.0, 40.0, tap.w));
        shutterWeight += kernel;
        float expected = surface.w / (1.0 - slope * offset);
        float tolerance = max(0.06, expected * (0.011 + 0.30 * abs(offset) * span * displaySize.w));
        int2 pixel = clamp(int2(tapUv * sourceSize.xy), 0, int2(sourceSize.xy) - 1);
        if (tap.w <= 0.0 || tap.w > expected + tolerance * 2.7) {
            // Integrate limited background coverage for the moving foreground silhouette only.
            float4 background = image.Load(int3(pixel, 0));
            if (background.a >= alphaFloor) {
                revealed += background.rgb * kernel;
                revealedWeight += kernel;
            }
            continue;
        }
        if (tap.z <= 0.0) continue;
        float delta = length(shutterMotion(tap) * roadExposure * nearField - motion);
        float agreement = 1.0 - smoothstep(max(1.25, span * 0.16), max(3.0, span * 0.48), delta);
        float depth = 1.0 - smoothstep(tolerance, tolerance * 2.7, abs(tap.w - expected));
        float weight = depth * agreement * kernel;
        if (weight < 0.003) continue;
        // Filter coherent motion continuously. At depth boundaries never
        // blend the colour of the adjacent lane, car or reactive particle.
        float4 tapColor;
        [branch] if (depth * agreement > 0.86)
            tapColor = image.SampleLevel(clampSampler, tapUv, 0);
        else tapColor = image.Load(int3(pixel, 0));
        if (tapColor.a < alphaFloor) continue;
        sum += tapColor.rgb * weight;
        total += weight;
    }
    float3 shutterColor = lerp(sum / total, revealed / max(0.001, revealedWeight),
        min(0.16, 0.42 * revealedWeight / shutterWeight));
    float peak = max(center.r, max(center.g, center.b));
    float streak = max(shutterColor.r, max(shutterColor.g, shutterColor.b));
    float core = smoothstep(0.8, 2.4, peak) * smoothstep(0.16, 0.67, (peak - streak) / max(0.08, peak));
    return float4(lerp(center.rgb, shutterColor, smoothstep(0.75, 2.8, span) * (1.0 - 0.56 * core)), center.a);
}

float lensInverseDepth(Texture2D<float> depth, int2 size, float2 uv) {
    int2 pixel = clamp(int2((uv + temporalOptions.xy) * size), int2(0, 0), size - 1);
    float deviceDepth = depth.Load(int3(pixel, 0));
    // Signed circle of confusion is affine in device depth. Reject
    // subpixel discs before reconstructing linear distances.
    return max(0.000001, lerp(postLens.w, 1.0, deviceDepth)) / postLensRange.x;
}

float lensCircle(float physical, float metres) {
    if (postLensRange.w > 0.0 && metres > 95.0)
        physical = max(physical, postLensRange.w * (displaySize.y / 1080.0) * smoothstep(95.0, 410.0, metres));
    return clamp(physical, -postLens.z, postLens.z);
}

float3 lensResolve(Texture2D<float4> image, float2 uv, float3 sharp) {
    [branch] if (postLens.z <= 0.0 || sceneFeatures.x == noImage) return sharp;
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    uint width, height;
    depth.GetDimensions(width, height);
    int2 size = int2(width, height);
    int2 colorSize = int2(sourceSize.xy);
    float invDepth = lensInverseDepth(depth, size, uv);
    float scale = postLens.y * (postLensRange.z > 0.0 ? displaySize.y : 1.0);
    float distance = rcp(invDepth);
    float circle = lensCircle((1.0 - postLens.x * invDepth) * scale, distance);
    float radius = abs(circle);
    [branch] if (radius < 0.58) return sharp;
    uint count = uint(postLensRange.y);
    if (postLensRange.w > 0.0 && distance > 95.0) count = min(count, 8u);
    float refinement = smoothstep(1.2, 3.1, radius);
    float3 sum = sharp;
    float weight = 1.0;
    float edge = max(0.042, distance * 0.018);
    float2 direction = float2(0.91, 0.414608);
    [loop] for (uint tap = 0; tap < count; ++tap) {
        bool inner = tap < 8u;
        if (!inner && refinement <= 0.0) break;
        // The small kernel retains its sample pattern when the second tier fades in.
        float ring = inner ? sqrt((float(tap) + 0.5) * 0.125) :
            sqrt((float(tap - 8u) + 0.5) / float(max(1u, count - 8u)));
        float2 sampleUv = saturate(uv + direction * radius * ring * displaySize.zw);
        direction = float2(-0.73737 * direction.x - 0.67549 * direction.y,
                            0.67549 * direction.x - 0.73737 * direction.y);
        float tapInverse = lensInverseDepth(depth, size, sampleUv);
        float tapDistance = rcp(tapInverse);
        float tapCircle = lensCircle((1.0 - postLens.x * tapInverse) * scale, tapDistance);
        float sharedFocus = circle > 0.0 ? tapCircle : -tapCircle;
        if (sharedFocus <= radius * ring * 0.38) continue;
        float delta = tapDistance - distance;
        float overlap = smoothstep(radius * ring * 0.38, max(0.58, radius * ring * 0.86), sharedFocus);
        // Reject foreground silhouettes from the background gather and avoid
        // carrying distant highlights into the sharply focused car and road.
        float nearGate = smoothstep(-edge * 1.6, -edge * 0.29, delta);
        float farGate = 1.0 - 0.82 * smoothstep(edge * 1.20, edge * 6.0, delta);
        float sampleWeight = overlap * nearGate * farGate * (1.0 - 0.28 * ring) *
            (inner ? 1.0 : refinement);
        if (sampleWeight < 0.003) continue;
        int2 pixel = clamp(int2(sampleUv * colorSize), 0, colorSize - 1);
        float3 rgb;
        [branch] if (abs(delta) < edge * 0.61 && sharedFocus > 0.82 && overlap > 0.75)
            rgb = image.SampleLevel(clampSampler, sampleUv, 0).rgb;
        else rgb = image.Load(int3(pixel, 0)).rgb;
        sum += rgb * sampleWeight;
        weight += sampleWeight;
    }
    return lerp(sharp, sum / weight, smoothstep(0.58, 1.40, radius));
}

#define JSD_BLOOM_RGB float3
#define JSD_BLOOM_UV float2
#define JSD_BLOOM_ARGUMENT Texture2D<float4> image,
#define JSD_BLOOM_PARAMETER image,
#define JSD_BLOOM_SAMPLE(uv) image.SampleLevel(clampSampler, uv, 0).rgb
#define JSD_BLOOM_VEC4 float4
#define JSD_BLOOM_DEPTH Texture2D<float>
#define JSD_BLOOM_SKY(uv) step(depthMap.GatherRed(clampSampler, uv), 0.0)
#define JSD_BLOOM_TEXT(...) __VA_ARGS__
#define JSD_BLOOM_SCATTER_TEXT(...) __VA_ARGS__
#include "bloom_threshold.inc"
#include "bloom_optics.inc"
#undef JSD_BLOOM_SCATTER_TEXT
#undef JSD_BLOOM_TEXT
#undef JSD_BLOOM_SAMPLE
#undef JSD_BLOOM_VEC4
#undef JSD_BLOOM_DEPTH
#undef JSD_BLOOM_SKY
#undef JSD_BLOOM_PARAMETER
#undef JSD_BLOOM_ARGUMENT
#undef JSD_BLOOM_UV
#undef JSD_BLOOM_RGB

#define JSD_LENS_COLOR float3
#define JSD_LENS_UV float2
#define JSD_LENS_SOURCE Texture2D<float4> halo,
#define JSD_LENS_TAP(at) halo.SampleLevel(clampSampler, at, 0).rgb
#define JSD_DIFFUSION_TEXT(...) __VA_ARGS__
#include "lens_diffusion.inc"
#undef JSD_DIFFUSION_TEXT
#undef JSD_LENS_COLOR
#undef JSD_LENS_UV
#undef JSD_LENS_SOURCE
#undef JSD_LENS_TAP

float4 solarAperture() {
    float4 projected = mul(viewProjection, float4(sunDirection.xyz, 0.0));
    float invZ = 0.5 / max(0.1, projected.w);
    float2 center = 0.5 + projected.xy * float2(invZ, -invZ) - temporalOptions.xy;
    float radius = invZ * abs(mul(viewProjection, float4(upVector.xyz, 0.0)).y) * min(0.00465, sunDirection.w);
    float strength = projected.w > 0.1 && radius > 0.0 ?
        saturate(sunColorIntensity.a * 2.0) * saturate(sunDirection.y * 50.0) : 0.0;
    return float4(center, radius, strength);
}

float4 bloomPrefilterPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    float2 targetSize = ceil(min(displaySize.xy, sourceSize.xy) * 0.5);
    float2 scale = sourceSize.xy / targetSize;
    float2 begin = floor(input.position.xy) * scale;
    float3 energy = 0.0;
    float exposure = effectiveExposure();
    float sunlight = 0.0;
    [branch] if (celestialOptions.y > 0.5 && sceneFeatures.x != noImage && all(input.position.xy < 1.0)) {
        Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
        uint w, h;
        depth.GetDimensions(w, h);
        sunlight = solarVisibility(image, depth, float2(w, h), temporalOptions.xy, solarAperture(),
                                   displaySize.x / displaySize.y, exposure);
    }
    // Apply the nonlinear threshold before downsampling so even the smallest lamps retain their halo.
    [branch] if (all(sourceSize.xy == targetSize * 2.0)) {
        int2 origin = int2(begin);
        [unroll] for (int y = 0; y < 2; ++y) {
            [unroll] for (int x = 0; x < 2; ++x)
                energy += bloomHighlight(image.Load(int3(origin + int2(x, y), 0)).rgb, exposure, bloomOptions.x);
        }
        return float4(energy * 0.25, sunlight);
    }
    float2 end = min(begin + scale, sourceSize.xy);
    int2 first = int2(begin), last = int2(ceil(end));
    // At supersampled or odd resolutions, conserve energy across fractional source texel footprints.
    [loop] for (int y = first.y; y < last.y; ++y) {
        float weightY = min(end.y, y + 1.0) - max(begin.y, float(y));
        [loop] for (int x = first.x; x < last.x; ++x) {
            float weightX = min(end.x, x + 1.0) - max(begin.x, float(x));
            energy += bloomHighlight(image.Load(int3(x, y, 0)).rgb, exposure, bloomOptions.x) * (weightX * weightY);
        }
    }
    return float4(energy / (scale.x * scale.y), sunlight);
}

float4 bloomPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[firstInstance];
    float2 opticalPixel = displaySize.zw * (displaySize.y / 1080.0);
    float2 footprint = max(opticalPixel, sourceSize.zw);
    float3 halo = bloomScatter(image, input.uv, footprint, effects.w);
    float sunlight = image.Load(int3(0, 0, 0)).a;
    [branch] if (sunlight > 0.0)
        halo += sunlight * solarFlare(input.uv, solarAperture().xy, sunColorIntensity.rgb, displaySize.x / displaySize.y);
    return float4(halo * bloomOptions.y, 0.0);
}

float glassEdge(float2 uv, float2 a, float2 b) {
    float2 edge = b - a, offset = uv - a;
    return (edge.x * offset.y - edge.y * offset.x) / max(length(edge), 1e-4);
}

float3 windshieldDrops(float2 p, float2 scale, float coverage, float stretch) {
    float2 grid = p * scale;
    float2 cell = floor(grid);
    float2 tiled = cell - floor(cell / 64.0) * 64.0;
    float seed = noiseHash(float3(tiled, 0.36));
    if (seed >= coverage) return 0.0;
    float2 center = 0.34 + 0.32 * float2(noiseHash(float3(tiled, 1.74)), noiseHash(float3(tiled, 7.13)));
    float2 local = (frac(grid) - center) * float2(1.0, 1.0 / stretch);
    float radius = 0.15 + 0.09 * noiseHash(float3(tiled, 3.28));
    float2 normal = local / radius;
    float shape = 1.0 - smoothstep(0.28, 1.0, dot(normal, normal));
    return float3(normal * shape / scale, shape);
}

// XY is optical displacement, Z is drop coverage and W is the wiper blade.
float4 windshieldFlow(float2 uv) {
    float2 a = windshieldUpper.xy, b = windshieldUpper.zw;
    float2 c = windshieldLower.zw, d = windshieldLower.xy;
    float pane = min(min(glassEdge(uv, a, b), glassEdge(uv, c, d)),
                     min(glassEdge(uv, b, c), glassEdge(uv, d, a)));
    if (pane <= 0.0) return 0.0;
    float inset = smoothstep(0.0, 0.018, pane);
    float2 lo = min(a, d), hi = max(b, c);
    float2 p = (uv - lo) / max(hi - lo, 0.001);
    float2 fromPivot = (p - float2(0.60, 1.045)) * float2(1.38, 1.0);
    float radius = length(fromPivot);
    float angle = atan2(-fromPivot.y, fromPivot.x);
    const float sweepDuration = 0.84, firstAngle = 0.12, angleSpan = 2.64;
    float wiperPhase = windshieldWiper.x;
    float clearing = 1.0, blade = 0.0;
    if (wiperPhase >= 0.0) {
        float sweptAngle = saturate((angle - firstAngle) / angleSpan);
        float passTime = acos(1.0 - sweptAngle * 2.0) * (sweepDuration / (2.0 * pi));
        float sincePass = min(frac(wiperPhase - passTime), frac(wiperPhase - sweepDuration + passTime));
        float arc = smoothstep(firstAngle, firstAngle + 0.05, angle) *
                    (1.0 - smoothstep(firstAngle + angleSpan - 0.05, firstAngle + angleSpan, angle));
        float span = smoothstep(0.13, 0.21, radius) * (1.0 - smoothstep(0.92, 0.99, radius));
        clearing -= arc * span * (1.0 - smoothstep(0.11, 0.51, sincePass));
        float phase = saturate(wiperPhase / sweepDuration);
        float arm = firstAngle + angleSpan * (0.5 - 0.5 * cos(2.0 * pi * phase));
        blade = (1.0 - smoothstep(0.006, 0.023, abs(angle - arm) * radius)) *
                smoothstep(0.08, 0.14, radius) * (1.0 - smoothstep(0.94, 1.0, radius));
    }

    float4 rain = windshieldOptions;
    float3 beads = windshieldDrops(p, float2(37.0, 24.0), rain.x * 0.48, 1.02);
    float2 flow = p + float2(-p.y * rain.z * 0.31, rain.y / 20.0);
    float3 streaks = windshieldDrops(flow, float2(31.0, 20.0), rain.x * 0.46, 1.37 + rain.w * 1.39);
    float3 drops = beads + streaks * (0.62 + rain.w * 0.27);
    return float4(drops.xy * (hi - lo) * (0.52 * clearing * inset),
                  saturate(drops.z) * clearing * inset, blade * inset);
}

float edgeBrightness(float3 rgb, float exposure) {
    float x = max(0.0, dot(rgb, exposureLuma) * exposure);
    return sqrt(x / (1.0 + x));
}

float3 edgeBlend(float3 center, float3 other, float coverage, float exposure) {
    // Limit energy leaking from subpixel HDR lamps into dark asphalt.
    float a = (1.0 - coverage) / (1.0 + max(0.0, dot(center, exposureLuma) * exposure));
    float b = coverage / (1.0 + max(0.0, dot(other, exposureLuma) * exposure));
    return lerp(center, other, b / max(0.000001, a + b));
}

#define JSD_AA_ARGS Texture2D<float4> image, float2 uv, float2 pixelSize, float exposure,
#define JSD_AA_RGB float3
#define JSD_AA_LUMA(value) edgeBrightness(value, exposure)
#define JSD_AA_TAP(x,y) edgeBrightness(image.SampleLevel(clampSampler, uv + float2(x,y) * pixelSize, 0).rgb, exposure)
#define JSD_AA_BLEND(a,b,t) edgeBlend(a,b,t,exposure)
#define JSD_AA_TEXT(...) __VA_ARGS__
#include "diagonal_coverage.inc"
#undef JSD_AA_TEXT
#undef JSD_AA_BLEND
#undef JSD_AA_TAP
#undef JSD_AA_LUMA
#undef JSD_AA_RGB
#undef JSD_AA_ARGS

float3 displayEdges(Texture2D<float4> image, float2 uv, float2 footprint, float exposure) {
    float3 color = resolveHdr(image, uv, footprint);
    if (temporalResources.w != 0 || displayModes.y != 0 || displayModes.z != 0 || displayModes.w != 0) {
        float2 p = sourceSize.zw;
        float3 left = image.SampleLevel(clampSampler, uv - float2(p.x, 0), 0).rgb;
        float3 right = image.SampleLevel(clampSampler, uv + float2(p.x, 0), 0).rgb;
        float3 above = image.SampleLevel(clampSampler, uv - float2(0, p.y), 0).rgb;
        float3 below = image.SampleLevel(clampSampler, uv + float2(0, p.y), 0).rgb;
        // Native TAA eventually stops jittering when parked. Residual stair
        // steps also survive history rejection on fast-moving silhouettes.
        if (temporalResources.w != 0)
            color = diagonalResolve(image, uv, p, exposure, color, left, right, above, below, 1.0);
        if (displayModes.z != 0 || displayModes.w != 0) {
            float3 average = (left + right + above + below) * 0.25;
            float localBrightness = dot(average, exposureLuma) * exposure;
            float centerBrightness = dot(color, exposureLuma) * exposure;
            float brightSpike = max(0.0, centerBrightness - localBrightness) / max(0.05, centerBrightness);
            float sharpening = bloomOptions.w * 0.88 * smoothstep(0.028, 0.18, localBrightness) *
                (1.0 - smoothstep(0.25, 0.66, brightSpike));
            float3 minimum = min(color, min(min(left, right), min(above, below)));
            float3 maximum = max(color, max(max(left, right), max(above, below)));
            // Keep the sharpening lobe off high-contrast building silhouettes
            // and backlit lane markings. Reuse the four resolve samples.
            float contrast = dot(maximum - minimum, exposureLuma) * exposure;
            float edge = smoothstep(0.12, 0.62, contrast / max(0.10, localBrightness));
            if (displayModes.z != 0 && displayModes.y == 0 && temporalResources.w == 0) {
                // Compact spatial resolve. Reuse all four neighbours. The
                // half-span threshold protects thin, continuous straight lines.
                float2 slope = abs(float2(dot(left - right, exposureLuma), dot(above - below, exposureLuma))) * exposure;
                float diagonal = min(slope.x, slope.y) / (0.02 + max(slope.x, slope.y));
                float impulse = smoothstep(0.50 * contrast, 0.94 * contrast + 0.001, abs(centerBrightness - localBrightness));
                float coverage = edge * max(0.52 * min(1.0, 1.6 * diagonal), 0.48 * impulse);
                color = edgeBlend(color, average, coverage, exposure);
                sharpening *= 1.0 - edge;
            } else sharpening *= 1.0 - 0.88 * edge;
            color = clamp(color + (color - average) * sharpening, minimum, maximum);
        }
        if (displayModes.y != 0) {
            float3 luma = float3(0.2126, 0.7152, 0.0722);
            float4 neighbors = float4(dot(left, luma), dot(right, luma), dot(above, luma), dot(below, luma));
            float minimum = min(dot(color, luma), min(min(neighbors.x, neighbors.y), min(neighbors.z, neighbors.w)));
            float maximum = max(dot(color, luma), max(max(neighbors.x, neighbors.y), max(neighbors.z, neighbors.w)));
            float threshold = max(0.031 / max(0.05, exposure), 0.105 * maximum);
            float edgeWeight = smoothstep(0.70 * threshold, 1.35 * threshold, maximum - minimum);
            if (edgeWeight > 0.0) {
                float2 direction = float2(neighbors.z - neighbors.w, neighbors.y - neighbors.x);
                float major = max(0.0005, max(abs(direction.x), abs(direction.y)));
                float diagonal = min(abs(direction.x), abs(direction.y)) / major;
                direction *= p * (0.50 + 0.25 * diagonal) / major;
                float3 pair = (resolveHdr(image, uv - direction, footprint) +
                               resolveHdr(image, uv + direction, footprint)) * 0.5;
                // Do not widen a saturated lamp into adjacent dark pixels.
                float spike = max(0.0, dot(pair - color, luma)) / max(0.001, maximum);
                color = lerp(color, pair, edgeWeight * (1.0 - 0.75 * smoothstep(0.38, 0.88, spike)));
            }
        }
    }
    return color;
}

float4 resolvePs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    float2 uv = input.uv;
    float2 footprint = abs(float2(ddx(uv.x), ddy(uv.y)));
    // The flip target needs a format conversion even at native size. This
    // path performs only that transfer and the selected stage-7 AA/scale.
    [branch] if (exposureResources.w < 8u) {
        float3 raw;
        [branch] if (exposureResources.w == 7u)
            raw = displayEdges(image, uv, footprint, 1.0);
        else raw = image.SampleLevel(clampSampler, uv, 0).rgb;
        [branch] if ((displayModes.x & 256u) != 0u)
            raw = jsdPQ(saturate(raw) * 255.0);
        return float4(raw, 1.0);
    }
    float exposure = effectiveExposure();
    float protection = 0.0;
    if (speedOptions.x > 0.0001 && temporalResources.z != noImage) {
        float subject = length((uv - speedSubject.xy) / max(speedSubject.zw, 0.05));
        protection = 1.0 - smoothstep(0.98, 1.24, subject);
    }
    // Do the edge work once in the fully protected subject, using the
    // unblurred source so restoring the car cannot bring back stair steps.
    float3 color = 0.0;
    [branch] if (protection < 1.0)
        color = lensResolve(image, uv, displayEdges(image, uv, footprint, exposure));
    [branch] if (protection > 0.0) {
        Texture2D<float4> sharpImage = ResourceDescriptorHeap[temporalResources.z];
        color = lerp(color, displayEdges(sharpImage, uv, footprint, exposure), protection);
    }
    float speedEdge = 0;
    [branch] if (speedOptions.x > 0.0001 || speedOptions.y > 0.0001 || effects.x != 0.0)
        color = speedResolve(image, uv, color, speedEdge);
    [branch] if (windshieldOptions.x > 0.001 || windshieldWiper.x >= 0.0) {
        float4 wet = windshieldFlow(uv);
        [branch] if (wet.z > 0.001) {
            float3 direct = image.SampleLevel(clampSampler, uv, 0).rgb;
            float3 refracted = image.SampleLevel(clampSampler, uv - wet.xy, 0).rgb;
            color = max(0.0, color + (refracted - direct) * min(0.86, wet.z));
            color *= 1.0 - wet.z * 0.035;
        }
        color *= 1.0 - 0.86 * wet.w;
    }
    [branch] if (resources.w != noImage) {
        Texture2D<float4> bloom = ResourceDescriptorHeap[resources.w];
        float2 spread = displaySize.zw * max(0.75, displaySize.y / 1080.0);
        color += lensDiffusion(bloom, uv, spread, effects.w);
    }
    float vignette = saturate(bloomOptions.z * smoothstep(0.26, 0.70, length(uv - 0.5)));
    vignette = saturate(vignette + speedEdge * effects.x * 0.7);
    float ev = exposure * localExposureAt(uv, color, exposure);
    color *= 1.0 - vignette;
    [branch] if ((displayModes.x & 256u) != 0u) {
        // Retain linear highlight energy beyond paper white, with a 1000 nit shoulder.
        float3 balance = float3(1.0 + .11 * outputOptions.w, 1.0, 1.0 - .11 * outputOptions.w);
        float3 exposed = finishScene(max(0.0, color * balance * ev), daylightGrade.xyz, daylightGrade.w);
        float light = dot(exposed, float3(.2126,.7152,.0722));
        float3 graded = max(0.0, lerp(light.xxx, exposed, outputOptions.z));
        graded *= pow(max(.001, light / .18), clamp(outputOptions.y - 1.0, -.35, .35));
        if ((displayModes.x & 255u) == 0u) {
            // Share the SDR ACES toe and chromatic reference. Normalize at
            // diffuse white and retain linear headroom for PQ highlights.
            float reference = acesReference(graded, dot(graded, float3(.2126,.7152,.0722)), outputOptions.z);
            float shoulder = displayTone(reference, 0) / max(0.00001, reference * displayTone(1.0, 0));
            graded *= lerp(1.0, shoulder, 0.26);
        }
        float3 nits = graded * 255.0;
        float peak = max(nits.x, max(nits.y, nits.z));
        return float4(jsdPQ(nits / (1.0 + peak * .001)), 1.0);
    }
    return float4(sceneToDisplay(color, int(displayModes.x), ev,
        outputOptions.y, outputOptions.z, outputOptions.w, daylightGrade.xyz, daylightGrade.w), 1.0);
}

