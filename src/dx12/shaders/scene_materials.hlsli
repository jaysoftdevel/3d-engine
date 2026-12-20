float4 materialSample(Texture2D<float4> image, float2 uv, float2 dx, float2 dy, uint flags) {
    switch ((flags >> 5) & 7) {
    case 0: return image.SampleGrad(linearMaterialSampler, uv, dx, dy);
    case 1: return image.SampleGrad(aniso2Sampler, uv, dx, dy);
    case 2: return image.SampleGrad(aniso4Sampler, uv, dx, dy);
    case 3: return image.SampleGrad(aniso8Sampler, uv, dx, dy);
    default: return image.SampleGrad(materialSampler, uv, dx, dy);
    }
}

float3 triplanarWeights(float3 normal) {
    float3 weight = pow(abs(normal), 5.0);
    weight /= max(1e-6, weight.x + weight.y + weight.z);
    // Drop negligible planes without darkening albedo or changing ORM levels.
    weight = float3(weight.x > 0.004 ? weight.x : 0.0, weight.y > 0.004 ? weight.y : 0.0,
                    weight.z > 0.004 ? weight.z : 0.0);
    return weight / max(1e-6, weight.x + weight.y + weight.z);
}

float4 sampleMapFiltered(Texture2D<float4> image, SceneVertex v, Instance d, float3 normal, float2 roomUv,
    float footprint, float travelFootprint = 1.0) {
    float scale = d.mapping.x;
    // Use isotropic mip filtering for tiny bright panes. A narrow anisotropic
    // tap can retain a subpixel light when a facade is viewed at a steep angle.
    uint flags = footprint > 1.0 ? d.modes.w & ~(7u << 5u) : d.modes.w;
    footprint *= travelFootprint;
    if (d.modes.y == 0)
        return materialSample(image, roomUv, ddx(v.uv) * (scale * footprint), ddy(v.uv) * (scale * footprint), flags);
    float3 weights = triplanarWeights(normal);
    float4 sum = 0;
    // Explicit gradients let short-circuiting the two small weights remain well-defined at an axis seam.
    float3 dx = ddx(v.world) * (scale * footprint), dy = ddy(v.world) * (scale * footprint);
    float3 p = v.world * scale;
    if (weights.x > 0.0) sum += weights.x * materialSample(image, p.zy, dx.zy, dy.zy, flags);
    if (weights.y > 0.0) sum += weights.y * materialSample(image, p.xz, dx.xz, dy.xz, flags);
    if (weights.z > 0.0) sum += weights.z * materialSample(image, p.xy, dx.xy, dy.xy, flags);
    return sum;
}

float4 sampleMap(Texture2D<float4> image, SceneVertex v, Instance d, float3 normal, float2 roomUv) {
    return sampleMapFiltered(image, v, d, normal, roomUv, 1.0);
}

void shadowPs(SceneVertex input) {
    Instance d = instances[input.instance];
    if (d.modes.x == 1) {
        float alpha = input.color.a;
        if (d.images.x != noImage) {
            Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(d.images.x)];
            alpha *= sampleMap(image, input, d, input.normal, input.uv * d.mapping.x).a;
        }
        clip(alpha - d.surface.w);
    }
}

void sampledRoom(SceneVertex v, Instance d, inout float2 uv, out float glow) {
    glow = 1.0;
    if ((d.modes.w & 16) == 0) return;
    float3 dx = ddx(v.world), dy = ddy(v.world);
    float3 a = cross(dy, v.normal), b = cross(v.normal, dx);
    float denominator = dot(a, dx);
    float3 fromEye = v.world - eyeTime.xyz;
    float facing = -dot(fromEye, v.normal);
    if (abs(denominator) < 1e-8 || facing <= 0.001) return;
    float2 travel = (ddx(uv) * dot(fromEye, a) + ddy(uv) * dot(fromEye, b)) * (d.glass.w / (denominator * facing));
    float2 edge = float2(travel.x < 0 ? uv.x : 1.0 - uv.x,
                         travel.y < 0 ? uv.y : 1.0 - uv.y);
    float2 walls = edge / max(abs(travel), 0.0001);
    float hit = saturate(min(walls.x, walls.y));
    uv = clamp(uv + travel * hit, 0.009, 0.991);
    if (hit < 1.0) {
        bool sideWall = walls.x < walls.y;
        if (sideWall) uv.x = 0.15 + 0.16 * hit;
        else uv.y = travel.y < 0.0 ? 0.08 + 0.17 * hit : 0.91 - 0.16 * hit;
        glow = lerp(sideWall ? 0.36 : 0.52, 1.0, smoothstep(0.72, 1.0, hit));
    }
}
void cameraDepthPs(SceneVertex input, bool frontFace : SV_IsFrontFace) {
    Instance d = instances[input.instance];
    float3 normal = normalizeOr(input.normal, float3(0, 1, 0));
    if (!frontFace && (d.modes.w & 1) != 0) normal = -normal;
    float alpha = input.color.a;
    if (d.images.x != noImage) {
        float2 uv = input.uv * d.mapping.x;
        float shade;
        sampledRoom(input, d, uv, shade);
        Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(d.images.x)];
        alpha *= sampleMap(image, input, d, normal, uv).a;
    }
    clip(alpha - d.surface.w);
}
float3 decodeMappedNormal(float4 encoded, uint flags) {
    float3 n = encoded.xyz * 2.0 - 1.0;
    if ((flags & 512u) != 0) n.z = sqrt(max(0.0, 1.0 - dot(n.xy, n.xy)));
    return n;
}
float3 mappedNormal(Texture2D<float4> image, SceneVertex v, Instance d, float3 normal, float2 uv, out float variation, float travelFootprint) {
    variation = 0;
    if (d.modes.y == 0) {
        float3 dx = ddx(v.world), dy = ddy(v.world);
        float2 ux = ddx(v.uv), uy = ddy(v.uv);
        float determinant = ux.x * uy.y - uy.x * ux.y;
        if (abs(determinant) < 1e-8) return normal;
        float3 tangent = (dx * uy.y - dy * ux.y) / determinant;
        tangent -= normal * dot(normal, tangent);
        float3 fallback = abs(normal.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0);
        tangent = normalizeOr(tangent, normalize(cross(fallback, normal)));
        float3 across = cross(normal, tangent);
        float3 rawAcross = (dy * ux.x - dx * uy.x) / determinant;
        across *= dot(across, rawAcross) >= 0 ? 1.0 : -1.0;
        float3 map = decodeMappedNormal(materialSample(image, uv, ux * (d.mapping.x * travelFootprint), uy * (d.mapping.x * travelFootprint), d.modes.w), d.modes.w);
        variation = saturate(1.0 - length(map));
        return normalizeOr(normal * map.z + (tangent * map.x + across * map.y) * d.coating.w, normal);
    }
    float3 weights = triplanarWeights(normal);
    float3 dx = ddx(v.world) * (d.mapping.x * travelFootprint);
    float3 dy = ddy(v.world) * (d.mapping.x * travelFootprint);
    float3 p = v.world * d.mapping.x;
    float3 relief = 0;
    if (weights.x > 0.0) {
        float3 n = decodeMappedNormal(materialSample(image, p.zy, dx.zy, dy.zy, d.modes.w), d.modes.w);
        relief += weights.x * float3(0, n.y, n.x);
        variation += weights.x * saturate(1.0 - length(n));
    }
    if (weights.y > 0.0) {
        float3 n = decodeMappedNormal(materialSample(image, p.xz, dx.xz, dy.xz, d.modes.w), d.modes.w);
        relief += weights.y * float3(n.x, 0, n.y);
        variation += weights.y * saturate(1.0 - length(n));
    }
    if (weights.z > 0.0) {
        float3 n = decodeMappedNormal(materialSample(image, p.xy, dx.xy, dy.xy, d.modes.w), d.modes.w);
        relief += weights.z * float3(n.x, n.y, 0);
        variation += weights.z * saturate(1.0 - length(n));
    }
    return normalizeOr(normal + (relief - normal * dot(normal, relief)) * d.coating.w, normal);
}

