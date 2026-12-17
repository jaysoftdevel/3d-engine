float3 sampleIrradianceAtlas(Texture2D<float4> grid, SamplerState filter, float3 cell, float3 size) {
    float3 edge = min(cell, size - 1.0 - cell);
    float border = saturate(min(edge.x, edge.z) * 0.25);
    if (border <= 0.0) return 0.0;
    float3 p = clamp(cell, 0.0, size - 1.0);
    float layer = floor(p.y);
    float row = (p.z + 0.5 + layer * size.z) / (size.y * size.z);
    float next = (p.z + 0.5 + min(layer + 1.0, size.y - 1.0) * size.z) / (size.y * size.z);
    float u = (p.x + 0.5) / size.x;
    float3 a = grid.SampleLevel(filter, float2(u, row), 0).rgb;
    float3 b = grid.SampleLevel(filter, float2(u, next), 0).rgb;
    return lerp(a, b, frac(p.y)) * border;
}
