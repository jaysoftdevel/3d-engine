// Inline queries are confined to the DXR variants of the surface and reflection
// pixel shaders. Each instance transforms the same [-1,1] cube into a city proxy.
static const uint cityReflectionMask = 1u;
static const uint cityShadowMask = 2u;

struct CityRayMaterial {
    float4 base;       // linear albedo, roughness
    float4 emission;   // night fixture radiance, lit-window coverage
};

struct CityRayHit {
    uint id;
    float travel;
    float3 normal;
    float localHeight;
    float coverage;
};

// Each pair of box axes bounds a strip in the plane perpendicular to the ray.
// The narrowest remaining margin gives the distance to the projected silhouette
// in metres. Shared edges between two visible faces are not silhouettes.
float citySilhouetteMargin(float3 localHit, float3 direction, float3x3 worldToBox) {
    float3 inverseExtent2 = float3(dot(worldToBox[0], worldToBox[0]),
        dot(worldToBox[1], worldToBox[1]), dot(worldToBox[2], worldToBox[2]));
    float3 slope2 = direction * direction;
    float3 strip2 = slope2.yzx * inverseExtent2.zxy + slope2.zxy * inverseExtent2.yzx;
    float3 margin = abs(direction.yzx) + abs(direction.zxy) - abs(cross(localHit, direction));
    // A ray parallel to a principal axis projects onto just two strips.
    float3 metres = margin * rsqrt(max(strip2, 1e-20)) + (1.0 - step(1e-20, strip2)) * 1e6;
    return max(0.0, min(metres.x, min(metres.y, metres.z)));
}

CityRayHit traceCity(float3 origin, float3 direction, uint mask, float coneSlope, float minimumWidth) {
    CityRayHit hit = (CityRayHit)0;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.035;
    ray.TMax = float(rayResources.w);
    RaytracingAccelerationStructure city = ResourceDescriptorHeap[rayResources.x];
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(city, RAY_FLAG_NONE, mask, ray);
    // Only opaque triangles can be encountered. A single Proceed completes
    // closest-hit traversal, keeping the penumbra independent of BVH ordering.
    query.Proceed();
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return hit;

    float travel = query.CommittedRayT();
    float3 localRay = query.CommittedObjectRayDirection();
    float3 p = query.CommittedObjectRayOrigin() + localRay * travel;
    float3 side = abs(p);
    float3 axis = side.x >= max(side.y, side.z) ? float3(sign(p.x), 0, 0) :
        side.y >= side.z ? float3(0, sign(p.y), 0) : float3(0, 0, sign(p.z));
    // A recessed real facade may sit inside its proxy. Never use an exit
    // face as a blocker, even when the ray starts just behind the surface.
    if (dot(axis, localRay) >= 0.0) return hit;
    float3x3 worldToBox = (float3x3)query.CommittedWorldToObject3x4();
    float margin = citySilhouetteMargin(p, localRay, worldToBox);
    float radius = minimumWidth + travel * coneSlope;
    hit.coverage = smoothstep(0.0, radius, margin) * smoothstep(ray.TMin, 0.16, travel) *
        (1.0 - smoothstep(0.76 * ray.TMax, ray.TMax, travel));
    hit.id = query.CommittedInstanceID();
    hit.travel = travel;
    hit.normal = normalizeOr(mul(axis, worldToBox), -direction);
    hit.localHeight = p.y * rsqrt(max(1e-20, dot(worldToBox[1], worldToBox[1])));
    return hit;
}

float citySunVisibility(float3 world, float3 normal, float mapped, float nearWeight, bool thin) {
    float cosine = dot(normal, sunDirection.xyz);
    [branch] if (rayResources.x == noImage || (rayResources.z & cityShadowMask) == 0u ||
        rayResources.w == 0u || sunColorIntensity.a <= 0.005 || cosine <= 0.0)
        return mapped;
    float distanceMetres = length(world - eyeTime.xyz);
    float reach = float(rayResources.w);
    float fade = (1.0 - smoothstep(2.0 * reach, 3.0 * reach, distanceMetres)) *
        smoothstep(0.0, 0.075, cosine);
    if (shadowResources.z != 0u) {
        // A high sun and full near-map coverage already resolve the nearby
        // caster geometry at street scale. A proxy box there can fill real
        // gaps under balconies. Keep rays for long shadows and map borders.
        float mappedAuthority = nearWeight * smoothstep(0.31, 0.60, sunDirection.y);
        float limit = shadowResources.z == 1u ? 210.0 : shadowResources.z == 2u ? 158.0 : 126.0;
        fade *= (1.0 - mappedAuthority) * (1.0 - smoothstep(limit * 0.72, limit, distanceMetres));
    }
    float strength = (thin ? 0.63 : 0.90) * fade;
    // Skip traversal if even a fully opaque hit cannot affect this pixel.
    [branch] if (mapped <= 1.0 - strength) return mapped;
    float3 origin = world + normal * (0.024 + 0.024 * (1.0 - cosine));
    float pixelWidth = max(0.015, distanceMetres * displaySize.w);
    CityRayHit blocker = traceCity(origin, sunDirection.xyz, cityShadowMask, sunDirection.w, pixelWidth);
    // Keep fine foliage transmission and the cascade's direct-light floor.
    // Overlap with a mapped or screen-space shadow must not compound the loss.
    return min(mapped, 1.0 - strength * blocker.coverage);
}
