// Display-only reconstruction. Reuse the four sharpening taps and work in
// perceptual brightness. Nothing here enters history, the HUD or the meter.
JSD_AA_TEXT(
JSD_AA_RGB diagonalResolve(JSD_AA_ARGS JSD_AA_RGB center, JSD_AA_RGB left,
    JSD_AA_RGB right, JSD_AA_RGB up, JSD_AA_RGB down, float strength) {
    float m = JSD_AA_LUMA(center);
    float l = JSD_AA_LUMA(left), r = JSD_AA_LUMA(right);
    float u = JSD_AA_LUMA(up), d = JSD_AA_LUMA(down);
    float lo = min(m, min(min(l, r), min(u, d)));
    float hi = max(m, max(max(l, r), max(u, d)));
    float span = hi - lo;
    float threshold = max(0.026, hi * 0.105);
    float edge = smoothstep(0.80 * threshold, 1.35 * threshold, span);
    if (edge <= 0.0) return center;
    // Leave intermediate coverage from jitter or the upscaler intact.
    edge *= 1.0 - smoothstep(0.08, 0.36, min(m - lo, hi - m) / span);
    if (edge <= 0.0) return center;

    float ul = JSD_AA_TAP(-1.0, -1.0), ur = JSD_AA_TAP(1.0, -1.0);
    float dl = JSD_AA_TAP(-1.0, 1.0), dr = JSD_AA_TAP(1.0, 1.0);
    // Find the major axis from both sides of the step. Never interpolate
    // opposite normals to zero on a rising diagonal.
    float gx = abs((ur - ul) + 2.0 * (r - l) + (dr - dl));
    float gy = abs((dl - ul) + 2.0 * (d - u) + (dr - ur));
    bool acrossX = gx > gy;
    float a = acrossX ? l : u, b = acrossX ? r : d;
    float bias = abs(b - m) - abs(a - m);
    float delta = (bias > 0.0 ? b : a) - m;
    // No reliable normal inside a thin strip or on isolated speculars.
    if (abs(bias) <= 0.10 * span) return center;
    edge *= smoothstep(0.10 * span, 0.55 * span, abs(bias));
    float side = bias > 0.0 ? 1.0 : -1.0;
    float first = acrossX ? u + (side > 0.0 ? ur : ul) : l + (side > 0.0 ? dl : ul);
    float last = acrossX ? d + (side > 0.0 ? dr : dl) : r + (side > 0.0 ? dr : ur);
    // Signed endpoint evidence. The first pair comes from the same 3x3
    // neighborhood. Two more pairs cover shallow lane markings.
    float p = (first - 2.0 * m) / delta - 1.0;
    float q = (last - 2.0 * m) / delta - 1.0;
    float nearP = smoothstep(0.28, 0.80, abs(p));
    float nearQ = smoothstep(0.28, 0.80, abs(q));
    float dx = acrossX ? 0.5 * side : 2.5;
    float dy = acrossX ? 2.5 : 0.5 * side;
    float farP = 0.0, farQ = 0.0;
    if (nearP < 1.0)
        farP = (2.0 * JSD_AA_TAP(acrossX ? dx : -dx, acrossX ? -dy : dy) - 2.0 * m) / delta - 1.0;
    if (nearQ < 1.0)
        farQ = (2.0 * JSD_AA_TAP(dx, dy) - 2.0 * m) / delta - 1.0;
    float midP = smoothstep(0.10, 0.90, abs(farP));
    float midQ = smoothstep(0.10, 0.90, abs(farQ));
    dx = acrossX ? dx : 4.5;
    dy = acrossX ? 4.5 : dy;
    float endP = 0.0, endQ = 0.0;
    if (nearP < 1.0 && midP < 1.0)
        endP = (2.0 * JSD_AA_TAP(acrossX ? dx : -dx, acrossX ? -dy : dy) - 2.0 * m) / delta - 1.0;
    if (nearQ < 1.0 && midQ < 1.0)
        endQ = (2.0 * JSD_AA_TAP(dx, dy) - 2.0 * m) / delta - 1.0;
    // Distances end at pixel boundaries, half a texel before the first crossing.
    float distP = 0.5 + (1.0 - nearP) * (1.0 + (1.0 - midP) * (4.5 - 2.5 * smoothstep(0.10, 0.90, abs(endP))));
    float distQ = 0.5 + (1.0 - nearQ) * (1.0 + (1.0 - midQ) * (4.5 - 2.5 * smoothstep(0.10, 0.90, abs(endQ))));
    float signedP = p * nearP + (1.0 - nearP) * (midP * farP + (1.0 - midP) * endP);
    float signedQ = q * nearQ + (1.0 - nearQ) * (midQ * farQ + (1.0 - midQ) * endQ);
    float stair = 0.5 * abs(distP - distQ) / (distP + distQ);
    stair *= smoothstep(0.08, 0.65, distP < distQ ? signedP : signedQ);
    // At 45 degrees both ends are equidistant. Opposite crossings
    // distinguish a real diagonal from a square corner or a lamp.
    float diagonal = 0.21 * smoothstep(0.12, 0.85, -p * q);
    float coverage = max(stair, diagonal) * edge * strength;
    JSD_AA_RGB other = acrossX ? (side > 0.0 ? right : left) : (side > 0.0 ? down : up);
    return JSD_AA_BLEND(center, other, coverage);
}
)
