// One complete wave covers a 16x16 source tile. Adjacent lanes own the
// upper and lower halves of a 4x4 cell, independent of thread ID ordering.
[WaveSize(32)]
[numthreads(32, 1, 1)]
void reduceReflectionDepthCs(uint3 groupId : SV_GroupID) {
    Texture2D<float> depth = ResourceDescriptorHeap[reflectionDepthHierarchy.z];
    RWTexture2D<float> fine = ResourceDescriptorHeap[reflectionDepthHierarchy.x];
    RWTexture2D<float> coarse = ResourceDescriptorHeap[reflectionDepthHierarchy.y];
    uint lane = WaveGetLaneIndex();
    uint2 cell = groupId.xy * 4u + uint2((lane >> 1u) & 3u, lane >> 3u);
    uint2 first = cell * 4u + uint2(0u, (lane & 1u) * 2u);

    // Sample at the shared corner of four texels. Clamp repeats the last
    // row/column for partial tiles, matching both raster reduction passes.
    float2 uv = (float2(first) + 1.0) * sourceSize.zw;
    float4 left = depth.GatherRed(clampSampler, uv);
    float4 right = depth.GatherRed(clampSampler, uv, int2(2, 0));
    float4 pairs = max(left, right);
    float closest = max(max(pairs.x, pairs.y), max(pairs.z, pairs.w));

    // Reversed Z puts the nearest sample at the maximum. All lanes take
    // part in both operations, including lanes beyond the image boundary.
    float cellDepth = max(closest, WaveReadLaneAt(closest, lane ^ 1u));
    float tileDepth = WaveActiveMax(closest);
    if ((lane & 1u) == 0u && all(first < uint2(sourceSize.xy)))
        fine[cell] = cellDepth;
    if (lane == 0u) coarse[groupId.xy] = tileDepth;
}
