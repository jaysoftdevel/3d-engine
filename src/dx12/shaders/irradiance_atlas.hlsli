float3 sampleIrradianceAtlas(Texture2D<float4> grid, SamplerState filter, float3 cell, float3 size, float atlasWidth) {
    float3 edge = min(cell, size - 1.0 - cell);
    float border = saturate(min(edge.x, edge.z) * 0.25);
    if (border <= 0.0) return 0.0;
    float3 p = clamp(cell, 0.0, size - 1.0);
    float layer = floor(p.y);
    float2 extent = atlasWidth != 0.0 ? float2(abs(atlasWidth), size.z + abs(atlasWidth)) : float2(size.x, size.y * size.z);
    float2 stride = atlasWidth != 0.0 ? float2(size.x, 0.0) : float2(0.0, size.z);
    float2 a = (p.xz + 0.5 + layer * stride) / extent;
    float2 b = (p.xz + 0.5 + min(layer + 1.0, size.y - 1.0) * stride) / extent;
    return lerp(grid.SampleLevel(filter, a, 0).rgb, grid.SampleLevel(filter, b, 0).rgb, frac(p.y)) * border;
}

// Premultiplied blocker elevation keeps bilinear filtering from lowering the
// outer edge of a deck. Never darken a receiver on top of it.
float overheadCover(Texture2D<float4> grid, SamplerState filter, float3 world, float3 origin, float4 invStep, float3 size) {
    if (invStep.w <= 0.0) return 0.0;
    float2 f = (world.xz - origin.xz) * invStep.xz / (size.xz - 1.0);
    if (any(f < 0.0) || any(f > 1.0)) return 0.0;
    float2 uv = float2(f.x, (size.z + f.y * invStep.w) / (size.z + invStep.w));
    float4 mask = grid.SampleLevel(filter, uv, 0);
    float2 gap = origin.y + mask.rb * size.y / (max(mask.ga, 0.01) * invStep.y) - world.y;
    float deck = mask.g * smoothstep(1.45, 3.8, gap.x) * (1.0 - smoothstep(14.0, 38.0, gap.x));
    float walls = mask.a * smoothstep(0.6, 6.5, gap.y) * (1.0 - smoothstep(30.0, 40.0, gap.y));
    return max(deck, walls);
}
