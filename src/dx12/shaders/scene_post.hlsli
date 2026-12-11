#define JSD_DISPLAY_RGB float3
#define JSD_DISPLAY_TEXT(...) __VA_ARGS__
#include "display_transfer.inc"
#undef JSD_DISPLAY_TEXT
#undef JSD_DISPLAY_RGB

float3 speedResolve(Texture2D<float4> image, float2 uv, float3 color, out float edge) {
    float2 center = speedSubject.xy;
    float2 delta = uv - center;
    float2 subjectRadius = max(speedSubject.zw, float2(0.05, 0.05));
    float ellipse = length(delta / subjectRadius);
    edge = smoothstep(0.98, 3.45, ellipse);
    float radius = length((uv - 0.5) * float2(2.0, 1.72));
    float outer = smoothstep(0.42, 1.10, radius);
    if (speedOptions.x > 0.0001 && edge > 0.004) {
        float2 span = delta * (0.10 + 0.20 * outer + speedOptions.z * 0.025) * speedOptions.x * edge;
        float3 trail = color;
        float weights = 1.0;
        [unroll] for (uint j = 1; j <= 5; ++j) {
            float t = float(j) / 5.0;
            float2 tap = uv - span * t;
            float2 offset = (tap - center) / subjectRadius;
            float weight = (1.0 - 0.55 * t) * smoothstep(1.0, 1.54, dot(offset, offset));
            trail += image.SampleLevel(clampSampler, tap, 0).rgb * weight;
            weights += weight;
        }
        color = lerp(color, trail / weights, edge * speedOptions.x * (0.42 + 0.58 * outer));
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
        color += float3(0.18, 0.43, 0.68) * speedOptions.y * streak * pulse * fade * outer * edge;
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

float lensViewDepth(Texture2D<float> depth, int2 size, float2 uv) {
    int2 pixel = clamp(int2((uv + temporalOptions.xy) * size), int2(0, 0), size - 1);
    float deviceDepth = depth.Load(int3(pixel, 0));
    return postLensRange.x / max(0.000001, lerp(postLens.w, 1.0, deviceDepth));
}

float3 lensResolve(Texture2D<float4> image, float2 uv, float3 sharp) {
    [branch] if (postLens.z <= 0.0 || sceneFeatures.x == noImage) return sharp;
    Texture2D<float> depth = ResourceDescriptorHeap[sceneFeatures.x];
    uint width, height;
    depth.GetDimensions(width, height);
    int2 size = int2(width, height);
    float distance = lensViewDepth(depth, size, uv);
    float defocus = (distance - postLens.x) / max(distance, postLensRange.x);
    float radius = min(abs(defocus) * postLens.y * displaySize.y, postLens.z);
    [branch] if (radius < 0.48) return sharp;
    uint count = uint(postLensRange.y);
    float3 sum = sharp;
    float weight = 1.0;
    float threshold = max(0.035, distance * 0.025);
    float2 direction = float2(0.91, 0.414608);
    [loop] for (uint tap = 0; tap < count; ++tap) {
        float ring = sqrt((float(tap) + 0.5) / float(count));
        float2 sampleUv = saturate(uv + direction * radius * ring * displaySize.zw);
        float offset = lensViewDepth(depth, size, sampleUv) - distance;
        // A defocused background must not pull a sharp foreground silhouette into its blur.
        float visibility = smoothstep(-threshold, -threshold * 0.18, offset);
        float acrossEdge = defocus < 0.0 ? 0.76 : 0.30;
        float sampleWeight = visibility * lerp(1.0, acrossEdge,
            smoothstep(threshold, 3.0 * threshold, offset)) * (1.0 - 0.30 * ring);
        sum += image.SampleLevel(clampSampler, sampleUv, 0).rgb * sampleWeight;
        weight += sampleWeight;
        direction = float2(-0.73737 * direction.x - 0.67549 * direction.y,
                            0.67549 * direction.x - 0.73737 * direction.y);
    }
    return lerp(sharp, sum / weight, smoothstep(0.48, 0.95, radius));
}

float3 bloomPeak(float3 color) {
    float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
    float gain = max(0.0, luminance - bloomOptions.x) / max(0.001, luminance);
    float peak = max(color.r, max(color.g, color.b));
    float shoulder = max(0.75, bloomOptions.x * 1.6);
    return color * (gain / (1.0 + peak * gain / shoulder));
}

float4 bloomPrefilterPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    float2 targetSize = ceil(min(displaySize.xy, sourceSize.xy) * 0.5);
    float2 scale = sourceSize.xy / targetSize;
    float2 begin = floor(input.position.xy) * scale;
    float3 energy = 0.0;
    // Apply the nonlinear threshold before downsampling so even the smallest lamps retain their halo.
    [branch] if (all(sourceSize.xy == targetSize * 2.0)) {
        int2 origin = int2(begin);
        [unroll] for (int y = 0; y < 2; ++y) {
            [unroll] for (int x = 0; x < 2; ++x)
                energy += bloomPeak(image.Load(int3(origin + int2(x, y), 0)).rgb);
        }
        return float4(energy * 0.25, 0.0);
    }
    float2 end = min(begin + scale, sourceSize.xy);
    int2 first = int2(begin), last = int2(ceil(end));
    // At supersampled or odd resolutions, conserve energy across fractional source texel footprints.
    [loop] for (int y = first.y; y < last.y; ++y) {
        float weightY = min(end.y, y + 1.0) - max(begin.y, float(y));
        [loop] for (int x = first.x; x < last.x; ++x) {
            float weightX = min(end.x, x + 1.0) - max(begin.x, float(x));
            energy += bloomPeak(image.Load(int3(x, y, 0)).rgb) * (weightX * weightY);
        }
    }
    return float4(energy / (scale.x * scale.y), 0.0);
}

template<uint Taps>
float3 bloomRing(Texture2D<float4> image, float2 uv, float2 size) {
    float3 blur = 0.0;
    [unroll] for (uint j = 0; j < Taps; ++j) {
        // Each variant has a fixed tap count so the compiler can fold the ring offsets.
        float angle = (j + 0.5) * (2.0 * pi / Taps);
        float2 offset = float2(cos(angle), sin(angle)) * size;
        blur += image.SampleLevel(clampSampler, uv + offset, 0).rgb;
    }
    return blur * (bloomOptions.y / Taps);
}

float4 bloomPs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[firstInstance];
    // Keep the original radius in presentation pixels, independent of bloom buffer resolution.
    float2 size = max(displaySize.zw, sourceSize.zw) * (1.7 + 0.69 * effects.w);
    float3 halo;
    [branch] if (effects.w >= 4) halo = bloomRing<12>(image, input.uv, size);
    else if (effects.w >= 3) halo = bloomRing<8>(image, input.uv, size);
    else if (effects.w >= 2) halo = bloomRing<6>(image, input.uv, size);
    else halo = bloomRing<4>(image, input.uv, size);
    return float4(halo, 0.0);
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

float4 resolvePs(ScreenVertex input) : SV_Target {
    Texture2D<float4> image = ResourceDescriptorHeap[resources.z];
    float2 uv = input.uv;
    float2 footprint = abs(float2(ddx(uv.x), ddy(uv.y)));
    float3 color = resolveHdr(image, uv, footprint);
    if (displayModes.y != 0 || displayModes.z != 0 || displayModes.w != 0) {
        float2 p = sourceSize.zw;
        float3 left = image.SampleLevel(clampSampler, uv - float2(p.x, 0), 0).rgb;
        float3 right = image.SampleLevel(clampSampler, uv + float2(p.x, 0), 0).rgb;
        float3 above = image.SampleLevel(clampSampler, uv - float2(0, p.y), 0).rgb;
        float3 below = image.SampleLevel(clampSampler, uv + float2(0, p.y), 0).rgb;
        if (displayModes.z != 0 || displayModes.w != 0) {
            float3 average = (left + right + above + below) * 0.25;
            float localBrightness = dot(average, float3(0.2126, 0.7152, 0.0722)) * outputOptions.x;
            float centerBrightness = dot(color, float3(0.2126, 0.7152, 0.0722)) * outputOptions.x;
            float brightSpike = max(0.0, centerBrightness - localBrightness) / max(0.05, centerBrightness);
            float sharpening = bloomOptions.w * 0.88 * smoothstep(0.028, 0.18, localBrightness) *
                (1.0 - smoothstep(0.25, 0.66, brightSpike));
            float3 minimum = min(color, min(min(left, right), min(above, below)));
            float3 maximum = max(color, max(max(left, right), max(above, below)));
            color = clamp(color + (color - average) * sharpening, minimum, maximum);
        }
        if (displayModes.y != 0) {
            float3 luma = float3(0.2126, 0.7152, 0.0722);
            float4 neighbors = float4(dot(left, luma), dot(right, luma), dot(above, luma), dot(below, luma));
            float minimum = min(dot(color, luma), min(min(neighbors.x, neighbors.y), min(neighbors.z, neighbors.w)));
            float maximum = max(dot(color, luma), max(max(neighbors.x, neighbors.y), max(neighbors.z, neighbors.w)));
            if (maximum - minimum > max(0.055, 0.13 * maximum)) {
                float2 direction = float2(neighbors.z - neighbors.w, neighbors.y - neighbors.x);
                direction *= p / max(0.0005, max(abs(direction.x), abs(direction.y)));
                color = (resolveHdr(image, uv - direction * 0.40, footprint) +
                         resolveHdr(image, uv + direction * 0.40, footprint)) * 0.5;
            }
        }
    }
    color = lensResolve(image, uv, color);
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
        color += bloom.SampleLevel(clampSampler, uv, 0).rgb;
    }
    float vignette = saturate(bloomOptions.z * smoothstep(0.26, 0.70, length(uv - 0.5)));
    vignette = saturate(vignette + speedEdge * effects.x * 0.7);
    return float4(sceneToDisplay(color * (1.0 - vignette), int(displayModes.x),
        outputOptions.x, outputOptions.y, outputOptions.z, outputOptions.w), 1.0);
}

