// Shared by the DX12 shadow stages and the portable filter tests. Pack
// outwards, including one code of slack for float-to-uint rounding.
uint packShadowBounds(float low, float high) {
    uint a = uint(low * 65535.0f);
    uint b = uint(high * 65535.0f);
    return (a == 0u ? 0u : a - 1u) | ((b >= 65534u ? 65535u : b + 2u) << 16u);
}

bool shadowFootprintFits(uint x, uint y) {
    // The four gathers span [floor(centre)-1, floor(centre)+2].
    return (x & 15u) >= 1u && (x & 15u) <= 13u && (y & 15u) >= 1u && (y & 15u) <= 13u;
}

// The contact term is a product of attenuations in [0,1]. Even a fully
// covered sample cannot darken a stronger mapped shadow under min().
static const float contactOpacityLimit = 0.84f;
bool sunContactCanDarken(float mapped, float weight) {
    return weight > 0.0f && mapped > 1.0f - contactOpacityLimit * weight;
}

// 0 keeps the full filter, 1 is fully lit, 2 is fully occluded.
uint classifyShadowBounds(uint bounds, float z, float slopeSum, float band) {
    float width = 2.0f * slopeSum + band + 0.000002f;
    if (z + width < float(bounds & 65535u) / 65535.0f) return 1u;
    if (z - width > float(bounds >> 16u) / 65535.0f) return 2u;
    return 0u;
}
