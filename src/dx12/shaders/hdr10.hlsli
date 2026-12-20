// Linear Rec.709 in nits to full-range Rec.2020 ST 2084.
float3 jsdPQ(float3 nits) {
    float3 wide = float3(dot(nits, float3(.627404,.329283,.043313)),
                         dot(nits, float3(.069097,.919541,.011362)),
                         dot(nits, float3(.016392,.088013,.895595)));
    float3 y = pow(saturate(wide * .0001), .1593017578125);
    return pow((.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}
