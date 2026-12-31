float filteredCut(float distance, float width, float footprint) {
    footprint = max(0.0004, footprint);
    return (1.0 - smoothstep(max(0.0, width - 0.5 * footprint), width + 0.5 * footprint, distance)) *
        min(1.0, 2.0 * width / footprint);
}

// A measured stroke has a leading edge and a feathered exit. Keep the
// middle groove on the sampled path even for a very short contact.
float4 paintLayers(float2 p,float radius,float abrasion,float coverage,float seed,float footprint) {
    float run=p.x/max(.001,radius);
    float taper=smoothstep(-1.,-.78,run)*(1.-smoothstep(.45,1.,run));
    float across=p.y+.00115*sin(p.x*39.+seed*6.)+.00055*sin(p.x*94.+seed*13.);
    float pitch=.008+.006*abrasion;
    float lane=floor(across/pitch+.5);
    float grain=frac(abs(lane)*.579+lane*.219+seed*.739);
    float wander=clamp(abs(lane),0.,1.)*(grain-.5)*pitch*.48;
    float gap=abs(across-lane*pitch-wander);
    float width=(.0011+.0016*abrasion)*(.75+.60*grain)*(1.-.28*run);
    // Once several grooves occupy a pixel, keep their mean coverage.
    // A hard sub-pixel test makes the scratches vanish in the chase view.
    float resolved=filteredCut(gap,width,footprint);
    float scratch=lerp(resolved,min(1.,2.*width/pitch),smoothstep(.48,1.,footprint/pitch));
    float grainFade=1.-smoothstep(.003,.016,footprint);
    float grainLine=sin(p.x*55.+across*81.+seed*11.);
    float streak=coverage*taper*(.83+.17*grainFade*grainLine);
    float scuff=streak*(.47+.48*scratch);
    float transfer=streak*(.43+.42*scratch)*(.8+.2*grainLine*grainFade);
    float primer=streak*(.18+.82*scratch)*smoothstep(.14,.55,abrasion);
    float substrate=streak*scratch*smoothstep(.42,.85,abrasion)*(.50+.50*grain);
    return float4(scuff,transfer,primer,substrate);
}
float fracturedGlass(float2 p, float coverage, float seed, float footprint) {
    float radius = length(p);
    float angle = atan2(p.y, p.x + 0.00001);
    float spokes = abs(sin(angle * 6.0 + 0.23 * sin(angle * 11.0 + seed * 6.0))) * radius * 0.166667;
    float spacing = 0.034 + 0.015 * seed;
    float ring = abs(frac((radius + 0.006 * sin(angle * 7.0)) / spacing + seed) - 0.5) * spacing;
    float branches = filteredCut(ring, 0.0016, footprint) * (0.26 + 0.36 * sin(angle * 9.0 + radius * 31.0));
    return coverage * max(filteredCut(spokes, 0.0014, footprint), branches);
}

float panelWear(Instance d, float3 localPoint, inout float4 base, inout float rough, inout float metal) {
    [branch] if (d.damage.y == 0) return 0.0;
    float3 dx = ddx(localPoint), dy = ddy(localPoint);
    float3 plane=cross(dx,dy);
    float plane2=dot(plane,plane);
    plane*=rsqrt(max(plane2,1e-30));
    float4 wear = 0.0;
    float cracks = 0.0;
    [loop] for (uint i = 0; i < d.damage.y; ++i) {
        Mark mark = marks[d.damage.x + i];
        float4 sphere = mark.centerRadius;
        float3 delta = localPoint - sphere.xyz;
        float4 impact=mark.offsetAbrasion;
        float depth2=dot(impact.xyz,impact.xyz);
        if(impact.w<=.001 || depth2<1e-10 || dot(delta,delta)>sphere.w*sphere.w) continue;
        float3 inward=impact.xyz*rsqrt(depth2);
        // Reject perpendicular seams and other layers behind the contacted skin.
        float facing=abs(dot(plane,inward));
        float thickness=abs(dot(delta,inward));
        if(facing<=.32 || thickness>=.048) continue;
        float coverage=impact.w*smoothstep(.32,.68,facing)*(1.-smoothstep(.012,.048,thickness));
        float3 travel=mark.travel.xyz;
        float3 projected=travel-inward*dot(travel,inward);
        if(dot(projected,projected)<1e-6) continue;
        float3 axis=normalize(projected);
        float3 across=cross(axis,inward);
        float2 p=float2(dot(delta,axis),dot(delta,across));
        float seed=frac(dot(sphere.xyz,float3(.697,.271,.459))+.324);
        float footprint=abs(dot(dx,across))+abs(dot(dy,across));
        // A crush has a small pressure patch. Only paint-depth grooves
        // carry a sliding track. A secondary buckle has no abrasion.
        if(depth2>1e-6) {
            float patchWidth=min(.136,sphere.w*.20);
            float chipped=sin(p.x*129.+seed*21.)*sin(p.y*165.-seed*3.);
            float contact=coverage*(1.-smoothstep(.15,1.,length(p)/patchWidth+.12*chipped));
            if(d.damage.z != 0u)
                cracks=max(cracks,fracturedGlass(p,contact,seed,length(dx)+length(dy)));
            else
                wear=max(wear,float4(.84,.55,.44,.17)*contact);
        } else {
            float halfWidth=min(.013+.034*impact.w,sphere.w*.48);
            if(abs(p.y)>=halfWidth) continue;
            coverage*=1.-smoothstep(.28,1.,abs(p.y)/halfWidth);
            float4 cut=paintLayers(p,sphere.w,impact.w,coverage,seed,footprint);
            if(d.damage.z != 0u) cracks=max(cracks,cut.z*.65);
            else wear=max(wear,cut);
        }
    }
    if (d.damage.z != 0) {
        base.rgb = lerp(base.rgb, float3(0.70, 0.77, 0.81), min(0.87, cracks * 1.34));
        rough = lerp(rough, 0.68, cracks);
        base.a += max(0.0, 1.0 - base.a) * cracks * 0.78;
        return cracks;
    }
    base.rgb = lerp(base.rgb, base.rgb * float3(0.50, 0.54, 0.58), wear.x);
    base.rgb = lerp(base.rgb, float3(0.068, 0.063, 0.056), wear.y * 0.92);
    base.rgb = lerp(base.rgb, float3(0.45, 0.44, 0.41), wear.z * 0.97);
    base.rgb = lerp(base.rgb, float3(0.71, 0.74, 0.78), wear.w * 0.96);
    rough = lerp(rough, 0.86, max(wear.x * 0.78, wear.z));
    metal = lerp(lerp(metal, 0.05, wear.z * 0.86), 0.83, wear.w);
    return saturate(max(wear.x * 0.82, wear.z + wear.w * 0.28));
}

float detailNoise(float3 p, out float3 gradient) {
    float3 cell = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0 - 2.0 * f);
    float4 lower = float4(noiseHash(cell), noiseHash(cell + float3(1, 0, 0)),
                         noiseHash(cell + float3(0, 1, 0)), noiseHash(cell + float3(1, 1, 0)));
    cell.z += 1.0;
    float4 upper = float4(noiseHash(cell), noiseHash(cell + float3(1, 0, 0)),
                         noiseHash(cell + float3(0, 1, 0)), noiseHash(cell + float3(1, 1, 0)));
    float2 lowBand = lerp(lower.xz, lower.yw, u.x);
    float2 highBand = lerp(upper.xz, upper.yw, u.x);
    float low = lerp(lowBand.x, lowBand.y, u.y);
    float high = lerp(highBand.x, highBand.y, u.y);
    // Reuse the eight noise samples for the complete slope of the interpolation.
    float x0 = lerp(lower.y - lower.x, lower.w - lower.z, u.y);
    float x1 = lerp(upper.y - upper.x, upper.w - upper.z, u.y);
    gradient = float3(lerp(x0, x1, u.z), lerp(lowBand.y - lowBand.x, highBand.y - highBand.x, u.z),
                      high - low) * (6.0 * f * (1.0 - f));
    return lerp(low, high, u.z);
}

float crackDepth(float2 p) {
    p *= float2(0.93, 1.08);
    float a = abs(frac(p.x + 0.21 * sin(p.y * 2.7 + 0.13 * p.x) + 0.05 * sin(p.y * 7.9) * cos(p.x * 3.1)) - 0.5);
    float b = abs(frac(p.y * 0.78 + 0.23 * cos(p.x * 3.3 - 0.16 * p.y) + 0.07 * sin(p.x * 9.1)) - 0.5);
    float aOpen = smoothstep(-0.30, 0.42, sin(p.y * 2.9 + p.x * 0.72));
    float bOpen = smoothstep(0.04, 0.67, cos(p.x * 3.7 - p.y * 0.95));
    return max((1.0 - smoothstep(0.007, 0.036, a)) * aOpen, (1.0 - smoothstep(0.006, 0.026, b)) * bOpen * 0.78);
}

float sampleRelief(SceneVertex input, float3 n, float depthMetres, float uvScale, inout float2 uv) {
    [branch] if (depthMetres <= 0.0) return 0.0;
    float3 dx = ddx(input.world), dy = ddy(input.world);
    float2 gx = ddx(input.uv) * uvScale, gy = ddy(input.uv) * uvScale;
    float footprint = max(length(dx), length(dy)) * upVector.w;
    float3 ray = normalizeOr(eyeTime.xyz - input.world, n);
    float facing = dot(ray, n);
    float fade = (1.0 - smoothstep(0.016, 0.052, footprint)) *
        smoothstep(0.42, 0.91, n.y) * smoothstep(0.07, 0.20, facing);
    if (fade <= 0.0) return 0.0;
    float3 a = cross(dy, n), b = cross(n, dx);
    float area = dot(a, dx);
    if (abs(area) < 1e-10) return 0.0;
    float3 travel = -(ray - n * facing) * (depthMetres * fade / max(0.14, facing));
    float2 origin = input.world.xz;
    float depth = crackDepth(origin);
    if (depth <= 0.0) return 0.0;
    float previousDepth = depth, layer = 0.0;
    const float stepSize = 0.125;
    [loop] for (uint i = 0; i < 8; ++i) {
        if (layer >= depth) break;
        previousDepth = depth;
        layer += stepSize;
        depth = crackDepth(origin + travel.xz * layer);
    }
    float before = max(0.0, previousDepth - layer + stepSize), after = max(0.0, layer - depth);
    float hit = layer - stepSize * after / max(1e-6, before + after);
    uv += (gx * dot(a, travel) + gy * dot(b, travel)) * (hit / area);
    return crackDepth(origin + travel.xz * hit) * fade;
}

float3 materialTangent(SceneVertex input, float3 n) {
    float3 dx = ddx(input.world), dy = ddy(input.world);
    float2 gx = ddx(input.uv), gy = ddy(input.uv);
    float3 flow = dy * gx.x - dx * gy.x;
    float3 fallback = abs(n.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0);
    return normalizeOr(flow - n * dot(n, flow), normalize(cross(fallback, n)));
}

float3 surfaceReflectance(float3 n, float3 coatNormal, float3 uvTangent, float anisotropy,
    float3 v, float3 l, float3 specularDirection, float3 base, float metal, float roughAlpha,
    float coat, float coatAlpha, float wrap, float pavementPool) {
    float nl = dot(n, l);
    float diffuse = saturate((nl + wrap * 0.6) / (1.0 + wrap * 0.6));
    if (diffuse <= 0.0) return 0.0;
    float3 h = normalizeOr(v + specularDirection, n);
    float specularNl = saturate(dot(n, specularDirection)), nv = max(0.001, saturate(dot(n, v)));
    float nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
    float3 f = fresnel(lerp(0.04, base, metal), vh);
    float squaredAlpha = roughAlpha * roughAlpha;
    float distribution = filteredDistribution(nh, squaredAlpha);
    [branch] if (abs(anisotropy) > 0.001) {
        float3 across = cross(n, uvTangent);
        float aspect = sqrt(1.0 - 0.9 * abs(anisotropy));
        float2 alpha = min(1.0, float2(roughAlpha / aspect, roughAlpha * aspect));
        if (anisotropy < 0.0) alpha = alpha.yx;
        float2 slope = float2(dot(h, uvTangent), dot(h, across)) / alpha;
        float shape = dot(slope, slope) + nh * nh;
        distribution = rcp(max(1e-9, pi * alpha.x * alpha.y * shape * shape + 0.021));
    }
    float specular = distribution * smithProjected(nv, specularNl, squaredAlpha);
    float3 substrateDiffuse = (1.0 - f) * base * ((1.0 - metal) * diffuse / pi);
    substrateDiffuse *= roughDiffuse(nv, saturate(nl), vh, sqrt(roughAlpha));
    float3 substrateSpecular = f * specular;
    [branch] if (coat <= 0.0) return substrateDiffuse + substrateSpecular;
    float3 coatHalf = normalizeOr(v + specularDirection, coatNormal);
    float lightHalf = saturate(dot(specularDirection, coatHalf));
    float coatF, topSpecular, diffuseTransmission;
    // The varnish has its own visibility term. Substrate specular crosses
    // the layer twice, so it loses more energy than diffuse as the angle closes.
    [branch] if (pavementPool >= 0.0) {
        coatF = coat * pavementFresnel(lightHalf, pavementPool);
        diffuseTransmission = 1.0 - coatF;
        topSpecular = coatF * pavementSpecular(coatNormal, v, specularDirection, coatHalf, coatAlpha, pavementPool);
    } else {
        float nhCoat = saturate(dot(coatNormal, coatHalf));
        float alpha2 = coatAlpha * coatAlpha;
        float shape = 1.0 + nhCoat * nhCoat * (alpha2 - 1.0);
        float coatD = alpha2 / max(1.e-10, pi * shape * shape + 0.0036 * alpha2);
        coatF = coat * (0.04 + 0.96 * pow5Unit(1.0 - lightHalf));
        float coatVisibility = 0.25 / max(lightHalf * lightHalf, 0.0144);
        float coatNl = saturate(dot(coatNormal, specularDirection));
        topSpecular = coatD * coatVisibility * coatF * coatNl;
        diffuseTransmission = coatTransmission(coat, saturate(dot(coatNormal, v)), coatNl);
    }
    float transmitted = 1.0 - coatF;
    return substrateDiffuse * diffuseTransmission + substrateSpecular * transmitted * transmitted + topSpecular;
}

float3 thinScatter(Instance d, float facing, float3 base, float backLight) {
    [branch] if (d.optics.z <= 0.0) return 0.0;
    float scatter = smoothstep(-0.50, 0.24, facing) * (1.0 - smoothstep(0.08, 0.70, facing));
    float path = 0.0032 / max(0.28, abs(facing));
    float through = saturate(0.2 - facing) * (0.48 + 0.52 * smoothstep(0.02, 0.92, backLight));
    scatter += (1.0 - scatter) * through;
    float3 tint = d.transmission.rgb * exp(-path / (max(0.0005, d.optics.w) * float3(1.7, 0.84, 0.50)));
    return tint * d.optics.z * scatter * (0.034 + 0.066 * sqrt(saturate(dot(base, float3(0.2126, 0.7152, 0.0722)))));
}
float treadDecal(SceneVertex input, float3 normal, float enabled) {
    [branch] if (enabled <= 0.0) return 0.0;
    float2 position = input.world.xz;
    float footprint = max(length(ddx(position)), length(ddy(position))) * upVector.w;
    float fade = (1.0 - smoothstep(0.055, 0.175, footprint)) * smoothstep(0.46, 0.79, normal.y) *
        (1.0 - smoothstep(42.0, 60.0, length(position - eyeTime.xz)));
    if (fade <= 0.0) return 0.0;
    float4 grid = marks[0].centerRadius;
    float2 gridPosition = (position - grid.xy) / grid.w;
    int2 cell = int2(floor(gridPosition));
    int side = int(grid.z);
    if (any(cell < 0) || any(cell >= side)) return 0.0;
    float4 tile = marks[1 + cell.y * side + cell.x].centerRadius;
    [branch] if (tile.y <= 0.0) return 0.0;
    uint2 subtile = uint2(frac(gridPosition) * 4.0);
    if ((uint(tile.z) & (1u << (subtile.y * 4u + subtile.x))) == 0) return 0.0;
    float result = 0.0;
    [loop] for (uint i = 0; i < uint(tile.y); ++i) {
        Mark decal = marks[uint(tile.x) + i];
        float4 a = decal.centerRadius, b = decal.offsetAbrasion, data = decal.travel;
        float2 axis = b.xz - a.xz, from = position - a.xz;
        float q = saturate(dot(axis, from) / dot(axis, axis));
        float height = abs(input.world.y - lerp(a.y, b.y, q));
        float width = lerp(data.x, data.y, q), edge = length(from - axis * q);
        if (edge > width + 0.075 || height >= 0.15) continue;
        float across = saturate(edge / width);
        float run = length(axis) * q + data.z;
        float grain = 1.0 - 0.24 * pow(0.5 + 0.5 * cos(across * 12.5663706), 5.0);
        grain *= 0.87 + 0.13 * sin(run * 19.6 + across * 4.8);
        grain = lerp(grain, 0.85, smoothstep(0.011, 0.035, footprint));
        float shape = 1.0 - smoothstep(width * 0.70 - footprint * 0.23, width + footprint * 0.42, edge);
        float opacity = lerp(a.w, b.w, q) * shape * grain * (1.0 - smoothstep(0.055, 0.15, height));
        result = max(opacity, result);
    }
    return result * fade;
}

uint2 packReflectionSurface(float3 normal, float roughness, float3 response) {
    float2 encoding = normal.xy / max(1e-5, abs(normal.x) + abs(normal.y) + abs(normal.z));
    if (normal.z < 0.0)
        encoding = (1.0 - abs(encoding.yx)) * (step(0.0, encoding) * 2.0 - 1.0);
    uint2 oct = uint2(round(saturate(encoding * 0.5 + 0.5) * 4095.0));
    uint rough = uint(round(saturate(roughness) * 255.0));
    uint3 fresnelResponse = uint3(round(saturate(response) * 1023.0));
    return uint2(oct.x | (oct.y << 12) | (rough << 24),
        fresnelResponse.x | (fresnelResponse.y << 10) | (fresnelResponse.z << 20));
}

template<bool Cutout, bool CaptureReflection>
float4 shadeScene(SceneVertex input, bool frontFace, out uint2 reflectionSurface) {
    // Frame-uniform exits precede gradients, map fetches and all lighting.
    reflectionSurface = uint2(0,0);
    [branch] if (exposureResources.w < 3u) return float4(instances[input.instance].emission.rgb, 1);
    [branch] if (exposureResources.w == 3u)
        return float4(0.5 + 0.5 * normalizeOr(input.normal, float3(0,1,0)), 1);
    Instance d = instances[input.instance];
    [branch] if (!Cutout && !CaptureReflection && d.modes.x == 4u) {
        reflectionSurface = uint2(0, 0);
        return float4(0, 0, 0, saturate(input.color.a));
    }
    float3 geometricNormal = normalizeOr(input.normal, float3(0, 1, 0));
    if (!frontFace && (d.modes.w & 1) != 0) geometricNormal = -geometricNormal;
    float3 surfaceX = ddx(input.world), surfaceY = ddy(input.world);
    float wetFootprint = max(length(surfaceX), length(surfaceY)) * upVector.w;
    // SV_Position.w is reciprocal clip W. Keep alpha-tested silhouettes
    // identical to the prepass and sign text in the driving corridor sharp.
    float2 lens = input.position.xy * sourceSize.zw * 2.0 - 1.0;
    float travelFootprint = 1.0 + ((!Cutout && d.modes.x == 0u) ? postMotion.w : 0.0) *
        (1.0 - smoothstep(12.0, 40.0, rcp(max(0.00001, input.position.w)))) *
        smoothstep(0.0324, 0.70, dot(lens, lens));
    float retained = 0.0, depression = -1.0;
    [branch] if (d.modes.y >= 2u) {
        PavingField paving = pavingField(input.world, input.uv.x, input.uv.y, d.modes.y == 2u,
            wetFootprint * travelFootprint);
        input.uv = float2(paving.u, paving.v);
        input.color.rgb *= paving.tone;
        retained = paving.retention;
        depression = paving.depression;
        d.modes.y = 0u; // Reuse ordinary UV filtering and tangent reconstruction.
    }
    float2 uv = input.uv * d.mapping.x;
    float roomGlow;
    sampledRoom(input, d, uv, roomGlow);
    float roadRelief = sampleRelief(input, geometricNormal, d.optics.x, d.mapping.x, uv);
    float4 base = input.color;
    if (d.images.x != noImage) {
        Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(d.images.x)];
        base *= sampleMapFiltered(map, input, d, geometricNormal, uv, 1.0, travelFootprint);
    }
    if (Cutout) clip(base.a - d.surface.w);
    base.rgb *= 1.0 - 0.33 * roadRelief;
    float3 normal = geometricNormal;
    float mipNormalVariation = 0;
    if (d.images.y != noImage) {
        Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(d.images.y)];
        float2 normalUv = d.optics.x > 0.0 ? uv : input.uv * d.mapping.x;
        normal = mappedNormal(map, input, d, normal, normalUv, mipNormalVariation, travelFootprint);
    }
    float4 orm = 1.0;
    if (d.images.z != noImage) {
        Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(d.images.z)];
        orm = sampleMapFiltered(map, input, d, geometricNormal, uv, 1.0, travelFootprint);
    }
    orm.a = saturate(orm.a + retained);
    float rough = clamp(d.surface.x * saturate(orm.g - 0.22 * retained), 0.07, 1.0);
    float metallic = saturate(d.surface.y * orm.b);
    if (d.refinish.w > 0.0) {
        float3 paintView = normalizeOr(eyeTime.xyz - input.world, geometricNormal);
        refinishSurface(d.refinish.xyz, d.refinish.w, dot(normal, paintView), input.color.a, base.rgb,
                        rough, metallic, d.coating.x, d.coating.y);
    }
    float occlusion = lerp(1.0, orm.r, d.surface.z);
    float drainage = lerp(0.74, 1.0, smoothstep(0.45, 0.96, abs(geometricNormal.y)));
    if ((d.modes.w & 2048) != 0 && !Cutout) {
        orm.a = pavementRetention(orm.a, input.color.a);
        rough = clamp(rough * (1.0 - 0.115 * smoothstep(0.71,0.95,input.color.a) *
            (1.0-smoothstep(0.975,1.0,input.color.a))), 0.06, 1.0);
        base.a = 1.0;
    }
    float wet = saturate(d.coating.z * lerp(1.0, orm.a * drainage, d.tire.w));
    bool pavedFilm = (d.modes.w & 2048) != 0 && d.coating.z > 0.001;
    WaterFilm film = {0.0, wet * 0.19, max(d.coating.x, wet * 0.68), d.coating.y};
    bool detailedFilm = pavedFilm && (d.modes.w & 4096u) != 0u;
    [branch] if (detailedFilm)
        film = detailedPavement(input.world, d.coating.z, orm.a, geometricNormal.y, horizonLight.w,
            d.coating.x, d.coating.y, wetFootprint, sunDirection.y, depression);
    else if (pavedFilm)
        film = layeredWater(input.world, d.coating.z, orm.a, geometricNormal.y, horizonLight.w, d.coating.x, d.coating.y, depression);
    float pavementPool = detailedFilm ? film.pooling : -1.0;
    base.rgb *= 1.0 - film.darkening;
    base.rgb = lerp(base.rgb, float3(0.33, 0.26, 0.17), saturate(d.tire.z) * 0.36);
    rough = lerp(rough, max(0.085, rough * 0.45), wet);
    float coat = film.coat;
    bool worldSurface = (d.modes.w & 4) != 0;
    float3 surfacePosition = worldSurface ? input.world : input.local;
    if ((d.modes.w & 8) != 0) surfacePosition = float3(input.uv, 0);
    float detailScale = max(0.01, d.detail.x);
    float3 dx = ddx(surfacePosition);
    float3 dy = ddy(surfacePosition);
    float footprint = max(length(dx), length(dy)) * upVector.w * travelFootprint;
    float coverage = 1.0 - smoothstep(0.30, 0.92, detailScale * footprint);
    if (d.modes.z != 0 || d.mapping.y > 0 || d.detail.x > 0) {
        float macroStrength = d.mapping.y * 0.57 + (d.modes.z == 0 ? 0.0 : 0.14);
        float variation = 0.0;
        [branch] if (macroStrength != 0.0) {
            // Road and ground chunks share one continuous variation field.
            float seed = worldSurface ? 0.0 : 0.01 * d.damage.w;
            float3 offset = float3(seed, 0.31, 0.71);
            float broad = 0.0;
            [branch] if (footprint * 0.046 < 0.92) broad = (valueNoise(surfacePosition * 0.046 + offset) - 0.5) *
                (1.0 - smoothstep(0.30, 0.92, footprint * 0.046));
            float patch = 0.0;
            [branch] if (footprint * 0.18 < 0.92) patch = (valueNoise(surfacePosition * 0.18 + offset.zxy) - 0.5) *
                (1.0 - smoothstep(0.30, 0.92, footprint * 0.18));
            variation = 0.68 * broad + 0.52 * patch;
        }
        float micro = 0.0;
        float3 grainSlope = 0.0;
        bool relief = d.detail.z > 0.0 && coverage > 0.0;
        [branch] if (relief)
            micro = detailNoise(surfacePosition * detailScale + 0.19, grainSlope) - 0.5;
        else if (coverage > 0.0 && (d.detail.y != 0.0 || d.detail.w != 0.0))
            micro = valueNoise(surfacePosition * detailScale + 0.19) - 0.5;
        // Filter separate mottling and grain bands in presentation pixels. A
        // softer coarse band survives at mid range after the grain has faded.
        float middleScale = detailScale * 0.113;
        float middleCoverage = 1.0 - smoothstep(0.23, 0.81, middleScale * footprint);
        float mottling = 0.0;
        [branch] if (d.detail.x > 0.0 && middleCoverage > 0.0 && d.detail.y + d.detail.w > 0.0)
            mottling = (valueNoise(surfacePosition * middleScale + float3(0.91, 0.43, 0.19)) - 0.5) * middleCoverage;
        float smallDetail = micro * coverage;
        base.rgb *= 1.0 + variation * macroStrength + (smallDetail * 0.73 + mottling * 0.43) * d.detail.y;
        rough = clamp(rough + (smallDetail * 0.26 + mottling * 0.19) * d.detail.w, 0.07, 1.0);
        if (relief) {
            float3 areaX = cross(surfaceY, normal), areaY = cross(normal, surfaceX);
            float area = dot(surfaceX, areaX);
            if (abs(area) > 1e-10) {
                float3 gradient = (areaX * dot(dx, grainSlope) + areaY * dot(dy, grainSlope)) / area;
                normal = normalizeOr(normal - gradient * (0.18 * d.detail.z * coverage), normal);
            }
        }
    }
    coat *= 1.0 - 0.91 * panelWear(d, input.source, base, rough, metallic);
    [branch] if (exposureResources.w == 4u)
        return float4(base.rgb * orm.r * (0.82 + 0.12 * rough + 0.06 * metallic)
            + 0.035 * (normal * 0.5 + 0.5) + 0.01 * coat, 1);
    float tread = treadDecal(input, geometricNormal, d.transmission.w);
    base.rgb *= 1.0 - tread * 0.79;
    rough = lerp(rough, max(rough, 0.82), tread * 0.52);
    coat *= 1.0 - tread * 0.68;
    rough = lerp(rough, max(rough, 0.94), 0.29 * roadRelief);
    float coatMix = pavedFilm ? max(wet * 0.46, film.pooling * 0.91) : max(wet * 0.70, d.coating.x * 0.62);
    if (detailedFilm) coatMix = pavementLeveling(wet, film.pooling);
    float3 coatNormal = normalizeOr(lerp(normal, geometricNormal, coatMix), normal);
    [branch] if (pavedFilm) {
        float impact = film.pooling * horizonLight.w;
        float3 tilt = rainFilmSlope(input.world, eyeTime.w, detailedFilm ? wetFootprint : footprint, impact);
        if (detailedFilm) tilt = 0.53 * tilt + pavementSlope(input.world, eyeTime.w, wetFootprint, impact);
        coatNormal = normalizeOr(coatNormal - tilt, coatNormal);
    }
    float3 ddxNormal = ddx(normal), ddyNormal = ddy(normal);
    // Both lobes need the footprint of a presentation pixel, also when the source is supersampled.
    float footprintScale = upVector.w * upVector.w;
    float slopeVariance = (dot(ddxNormal, ddxNormal) + dot(ddyNormal, ddyNormal)) * footprintScale;
    float roughSpan = abs(ddx(rough)) + abs(ddy(rough));
    float mipVariance = mipNormalVariation * saturate(d.coating.w * d.coating.w);
    float roughAlpha = saturate(rough * rough + min(0.12, slopeVariance * 0.24 + mipVariance * 0.45 +
        roughSpan * roughSpan * 0.42 * footprintScale));
    rough = sqrt(roughAlpha);
    float authoredCoat = max(0.08, film.roughness);
    float3 coatDx = ddx(coatNormal), coatDy = ddy(coatNormal);
    float coatSlope = (dot(coatDx, coatDx) + dot(coatDy, coatDy)) * footprintScale;
    float coatSpan = abs(ddx(authoredCoat)) + abs(ddy(authoredCoat));
    float coatFilter = detailedFilm ? mipVariance * 0.18 * (1.0 - coatMix) +
        coatSpan * coatSpan * 0.38 * footprintScale : mipVariance * 0.32;
    float coatAlpha = saturate(authoredCoat * authoredCoat + min(0.10, coatSlope * 0.18 + coatFilter));
    float3 uvTangent = abs(d.optics.y) > 0.001 ? materialTangent(input, normal) : float3(0, 0, 0);
    float3 delta = eyeTime.xyz - input.world;
    float3 view = normalizeOr(delta, float3(0, 0, 1));
    // As in the GL path, the opaque atlas carries the glazing coverage in ORM.a.
    float pane = d.modes.x == 0 && d.images.z != noImage ?
        max(0.0, d.glass.y - 0.04) * orm.a * (1.0 - metallic) : 0.0;
    float facing = saturate(dot(view, normal));
    float3 baseLinear = layeredPigment(max(base.rgb, 0), metallic, min(coat, d.coating.x), rough, facing)
        * (roomGlow * glazingTransmission(pane, facing));
    float diffuse = (1.0 - metallic) * skyAmbient.a * occlusion;
    float3 ambient = hemisphereLight(normal, sunDirection.xyz, sunColorIntensity.rgb,
        sunColorIntensity.a, groundFog.rgb, skyAmbient.rgb);
    if (resources.x != noImage && panorama.z > 0) {
        Texture2D<float4> image = ResourceDescriptorHeap[resources.x];
        float3 ambientMap = image.SampleLevel(panoramaSampler, panoramaUv(normal), max(0.0, panorama.w - 1.0)).rgb;
        ambient = lerp(ambient, min(ambientMap, 4.0), panorama.z * 0.58);
    }
    // Block the low-frequency sky, preserving direct lamps, sun shadow maps
    // and emissive surfaces. A local bounce can still light an underpass.
    float cover = 0.0;
    [branch] if (irradianceResources.x != noImage && irradianceInvSpacing.w > 0) {
        Texture2D<float4> grid = ResourceDescriptorHeap[irradianceResources.x];
        cover = overheadCover(grid, clampSampler, input.world, irradianceOrigin.xyz,
            irradianceInvSpacing, irradianceResources.yzw);
    }
    float3 irradiance = (ambient * (diffuse * (1.0 - cover * 0.64)) + volumeDiffuse(input.world, normal) *
        ((1.0 - metallic) * occlusion * (1.0 - cover * 0.22))) * baseLinear;
    // A metal has no diffuse lobe. A dielectric or resin layer must leave
    // room for the reflected fraction at its exit interface.
    float coatFacing = saturate(dot(view, coatNormal));
    float coatReflection = 0.04 + 0.96 * pow5Unit(1.0 - coatFacing);
    float diffuseF = 0.04 + max(0.0, 0.96 - rough) * pow5Unit(1.0 - facing);
    if (!detailedFilm) irradiance *= (1.0 - diffuseF) * (1.0 - coat * coatReflection);
    bool glass = d.modes.x == 2 && d.glass.x > 0.0;
    float indirect = skyAmbient.a * d.mapping.w * occlusion * 0.55 * (1.0 - cover * 0.34);
    if (detailedFilm) indirect *= pavementReflection(d.coating.z, film.pooling);
    else indirect *= 1.0 + 0.36 * max(metallic, coat);
    float3 reflected = 0;
    // Stabilize the direction used by both the environment estimate and its
    // screen/world ray correction. Preserve local wave normals for sun and lamps.
    float3 reflectedBase = normal;
    float3 reflectedCoat = coatNormal;
    bool usePlane = (d.modes.w & 32768u) != 0u && localReflectionHeight.z > 0.5;
    if (usePlane) {
        float planarRange = length(delta);
        float flatten = (0.25 + 0.60 * smoothstep(0.015, 0.15, wetFootprint))
            * (1.0 - smoothstep(109.0, 180.0, planarRange));
        reflectedBase = normalizeOr(lerp(normal, float3(0,1,0), flatten), normal);
        reflectedCoat = normalizeOr(lerp(coatNormal, float3(0,1,0), flatten), coatNormal);
    }
    float3 receiverNormal = reflectedBase;
    float receiverRoughness = rough;
    float3 receiverResponse = 0.0;
    // Keep the environment lobe on probe-only materials. An empty packed
    // response also terminates the screen/ray correction before a trace.
    bool traceSurface = CaptureReflection && !Cutout && d.glass.w <= 0.0 && (d.modes.w & 16384u) == 0;
    [branch] if (glass || indirect != 0.0) {
        ReflectionRay ray = reflectionRay(reflect(-view, reflectedBase));
        reflected = environmentReflection(ray, rough);
        [branch] if (!glass && indirect != 0.0) {
            float3 f0 = lerp(0.04, baseLinear, metallic);
            float2 dfg = integratedGGX(facing, rough);
            float3 baseFresnel = detailedFilm ? fresnel(f0, facing) :
                reflectedEnergy(f0, dfg) + pane * dfg.x;
            float3 coatedReflection = reflected * baseFresnel;
            if (traceSurface)
                receiverResponse = baseFresnel * (1.0 - smoothstep(0.38, 0.64, rough));
            [branch] if (coat > 0.001) {
                float coatF0 = lerp(0.04, 0.0204, film.pooling);
                float coatF = coatF0 + (1.0 - coatF0) * pow(1.0 - coatFacing, 5.0);
                float coatRoughness = max(sqrt(coatAlpha), rough * 0.35);
                ReflectionRay coatRay = reflectionRay(reflect(-view, reflectedCoat));
                float coatWeight = coat * coatF;
                float through = 1.0 - coatWeight;
                if (!detailedFilm) through *= through;
                coatedReflection = coatedReflection * through +
                    environmentReflection(coatRay, coatRoughness) * coatWeight;
                if (traceSurface) {
                    float coatResponse = coatWeight * (1.0 - smoothstep(0.38, 0.64, coatRoughness));
                    receiverResponse *= through;
                    float share = coatResponse / max(0.001, coatResponse +
                        dot(receiverResponse, float3(0.2126, 0.7152, 0.0722)));
                    receiverNormal = normalizeOr(lerp(reflectedBase, reflectedCoat, share), reflectedBase);
                    receiverRoughness = lerp(rough, coatRoughness, share);
                    receiverResponse += coatResponse;
                }
            }
            float rim = skyRim(facing, metallic, d.coating.x, rough);
            irradiance += (coatedReflection + ambient * rim) * indirect;
        }
    }
    [branch] if (sunColorIntensity.a != 0.0 && (dot(normal, sunDirection.xyz) > -d.mapping.z * 0.6 || d.optics.z > 0.0)) {
        float shadowFactor = 1.0;
        [branch] if ((d.modes.w & 2u) != 0u) {
            float nearWeight;
            shadowFactor = sunVisibility(input.world, geometricNormal, nearWeight);
            // Jittered screen depth can paint a second, crawling tyre edge on
            // the road. Fade contacts back in on walls and beyond the near map.
            float contactWeight = 1.0 - nearWeight * smoothstep(0.57, 0.82, geometricNormal.y);
            [branch] if (sunContactCanDarken(shadowFactor, contactWeight))
                shadowFactor = min(shadowFactor,
                    lerp(1.0, sunContactVisibility(input.world, geometricNormal), contactWeight));
#if defined(JSD_DXR)
            [branch] if (d.modes.x < 2u)
                shadowFactor = citySunVisibility(input.world, geometricNormal, shadowFactor, nearWeight,
                    Cutout || d.optics.z > 0.0);
#endif
        }
        float sunVariance = min(0.2, 0.46 * sunDirection.w);
        float3 sunResponse = surfaceReflectance(normal, coatNormal, uvTangent, d.optics.y, view,
            sunDirection.xyz, sunDirection.xyz, baseLinear, metallic, saturate(roughAlpha + sunVariance),
            coat, saturate(coatAlpha + sunVariance), d.mapping.z, pavementPool);
        sunResponse += solarGlint(normal, coatNormal, view, sunDirection.xyz, roughAlpha, metallic,
            coat, coatAlpha, glass ? 1.0 : pane, sunDirection.w);
        sunResponse += thinScatter(d, dot(normal, sunDirection.xyz), baseLinear,
            dot(-sunDirection.xyz, view)) * (1.0 - metallic);
        if (d.movement.z == 1.0)
            sunResponse += shallowCaustic(input.world, view, sunDirection.xyz, eyeTime.w, wetFootprint, d.movement.y);
        irradiance += sunResponse * sunColorIntensity.rgb * sunColorIntensity.a * shadowFactor;
    }
    float2 lightPixel = input.position.xy - temporalOptions.xy * sourceSize.xy;
    uint2 range = lightClusterRange(lightPixel, mul(viewProjection, float4(input.world, 1.0)).w);
    float3 mirror = reflect(-view, detailedFilm ? coatNormal : normal);
    // screenContactVisibility reaches exactly zero occlusion at 22/28 m.
    // Skip contact setup for all local lights outside that range.
    float contactLimit = shadowResources.z >= 2u ? 22.0 : 28.0;
    bool receiveContacts = (d.modes.w & 2u) != 0u && sceneFeatures.y != 0u &&
        sceneFeatures.x != noImage && dot(delta, delta) <= contactLimit * contactLimit;
    [loop] for (uint i = 0; i < range.y; ++i) {
        uint lightIndex = tileLights[range.x + i];
        LightParameters light = sceneLights[lightIndex];
        int shape = int(light.shape.y);
        float3 centerRay = receiverToLight(shape,light.positionRadius.xyz - input.world,light.directionCone.xyz);
        float3 offset = centerRay;
        float correction = 1.0;
        float squared = dot(centerRay, centerRay);
        [branch] if (isRibbonLight(shape) && squared < light.shape.z) {
            offset = ribbonReceiverVector(shape, centerRay, light.directionCone.xyz, light.emitter.xyz, light.emitterCross.xyz, correction);
            squared = dot(offset, offset);
        }
        float radius = light.positionRadius.w;
        if ((radius > 0.0 && squared >= radius * radius) || squared <= 0.0) continue;
        float distanceMetres = sqrt(squared);
        float3 towards = offset / distanceMetres;
        float facing = dot(normal, towards);
        // Skip receivers outside both the BRDF and the thin scattering lobe before tracing shadows.
        if (facing + d.mapping.z * 0.6 <= 0.0 && (d.optics.z <= 0.0 || facing <= -0.5)) continue;
        int pattern = (shape >> 2) & 3;
        bool lowBeam = pattern == 1 || pattern == 2;
        float angular = lightAngularWeight(shape, -towards, light.directionCone.xyz,
            light.shape.x, light.directionCone.w, squared, radius);
        if (angular <= 0.0) continue;
        float weight;
        if ((shape & 32) != 0) weight = correction * punctualAttenuation(shape,squared,radius);
        else {
            float radialRatio = squared / (radius * radius);
            if (lowBeam) radialRatio *= radialRatio;
            weight = saturate(1.0 - radialRatio);
            weight *= weight;
            weight *= light.shape.z >= 0.0 ? 1.0 / max(0.08, squared + light.shape.z) : 0.11;
        }
        weight *= angular;
        if (weight <= ((shape & 32) != 0 || lowBeam ? 0.0 : 0.00001)) continue;
        [branch] if (receiveContacts && light.emitter.w >= 0.08) {
            // Keep the emitter and specular response even when its local
            // shadow is too faint to warrant another depth march.
            float energy = max(light.colorIntensity.r, max(light.colorIntensity.g, light.colorIntensity.b)) *
                light.colorIntensity.a * weight;
            float contact = shadowResources.z != 0u && !lowBeam ? smoothstep(0.001, 0.008, energy) : 1.0;
            [branch] if (contact > 0.0)
                weight *= lerp(1.0, localContactVisibility(input.world, geometricNormal, towards,
                    distanceMetres, light.emitter.w), contact);
        }
        // The highlight follows the emitter shape. Its remaining radius rounds the edge of the source.
        float3 highlight = towards;
        float emitterDistance = distanceMetres;
        [branch] if ((shape & 2) != 0) {
            float3 emitter = emitterHighlight(centerRay, mirror, light.emitter.xyz, light.emitterCross.xyz);
            float3 towardMirror = mirror * max(0.0, dot(emitter, mirror)) - emitter;
            float3 rounded = emitter + towardMirror * min(1.0, light.shape.w / max(length(towardMirror), 0.001));
            highlight = normalizeOr(rounded, towards);
            emitterDistance = length(emitter);
        }
        float sourceAngle = light.shape.w / max(1.e-6, emitterDistance + light.shape.w);
        float sourceVariance = min(0.28, 0.46 * sourceAngle);
        float3 response = surfaceReflectance(normal, coatNormal, uvTangent, d.optics.y, view, towards, highlight,
            baseLinear, metallic, saturate(roughAlpha + sourceVariance), coat,
            saturate(coatAlpha + sourceVariance), d.mapping.z, pavementPool);
        response += thinScatter(d, facing, baseLinear, dot(-towards, view)) * (1.0 - metallic);
        irradiance += response * light.colorIntensity.rgb * light.colorIntensity.a * weight;
    }
    float3 emitted = d.emission.rgb;
    if (d.images.w != noImage) {
        Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(d.images.w)];
        float3 delta = input.world - eyeTime.xyz;
        float footprint = d.emission.w > 0.5 ?
            distantEmissionScale(dot(delta, delta), max(length(surfaceX), length(surfaceY)), upVector.w) : 1.0;
        emitted *= sampleMapFiltered(image, input, d, geometricNormal, uv, footprint).rgb;
        emitted *= displayTransmission(dot(geometricNormal, view), d.emission.w > 0.5 ? 1.0 : 0.0);
    }
    if ((d.modes.w & 8192u) != 0u) {
    float3 inkBase=baseLinear;
    float inkKey=dot(irradiance,float3(.2126,.7152,.0722))/max(.05,dot(inkBase,float3(.2126,.7152,.0722)))+0.0;
    float inkFace=abs(dot(geometricNormal,view));
    float band=.22+.40*smoothstep(.22,.27,inkKey)+.49*smoothstep(.66,.73,inkKey)+.22*smoothstep(1.34,1.42,inkKey);
    float contour=smoothstep(.175,.275,inkFace);
    float3 tintBand=lerp(float3(.56,.59,.85),float3(1.13,1.01,.92),smoothstep(.20,.75,inkKey));
    irradiance=inkBase*tintBand*band*(.065+.935*contour)+float3(.014,.02,.055)*(1.-contour);
}
    irradiance += emitted * ((1.0 - pane) * roomGlow);
    float finalAlpha = 1.0;
    if (d.modes.x >= 2) {
        finalAlpha = saturate(base.a);
        float grazing = 1.0 - saturate(abs(dot(geometricNormal, view)));
        if (glass) {
            float dielectric = pow((1.0 - d.glass.x) / (1.0 + d.glass.x), 2.0);
            float normalReflectance = max(dielectric, d.glass.y);
            float reflection = normalReflectance + (1.0 - normalReflectance) * pow(grazing, 5.0);
            float absorbed = (1.0 - reflection) * finalAlpha;
            finalAlpha = reflection + absorbed;
            // Return straight alpha for the color pipeline and keep reflected
            // light from being attenuated a second time by the pane coverage.
            irradiance = (reflected * reflection + irradiance * absorbed) / max(finalAlpha, 0.00001);
        } else
            finalAlpha = lerp(finalAlpha, 1.0, pow(grazing, 2.8) * d.glass.z);
    }
    reflectionSurface = CaptureReflection ? packReflectionSurface(receiverNormal, receiverRoughness,
        receiverResponse * indirect) : uint2(0, 0);
    // Each Fresnel channel uses 10 bits. Preserve zero as the no-trace sentinel.
    if (CaptureReflection && usePlane && reflectionSurface.y != 0u) reflectionSurface.y |= 0x40000000u;
    [branch] if (exposureResources.w < 6u) return float4(max(irradiance, 0), finalAlpha);
    return float4(applyFog(max(irradiance, 0), input.world, length(delta)), finalAlpha);
}

[earlydepthstencil]
float4 scenePs(SceneVertex input, bool frontFace : SV_IsFrontFace) : SV_Target {
    uint2 unused;
    return shadeScene<false, false>(input, frontFace, unused);
}

float4 sceneMaskPs(SceneVertex input, bool frontFace : SV_IsFrontFace) : SV_Target {
    uint2 unused;
    return shadeScene<true, false>(input, frontFace, unused);
}

struct ReflectiveSceneOutput {
    float4 color : SV_Target0;
    uint2 surface : SV_Target1;
};

[earlydepthstencil]
ReflectiveSceneOutput reflectionSurfacePs(SceneVertex input, bool frontFace : SV_IsFrontFace) {
    ReflectiveSceneOutput result;
    result.color = shadeScene<false, true>(input, frontFace, result.surface);
    return result;
}

ReflectiveSceneOutput reflectionSurfaceMaskPs(SceneVertex input, bool frontFace : SV_IsFrontFace) {
    ReflectiveSceneOutput result;
    result.color = shadeScene<true, true>(input, frontFace, result.surface);
    return result;
}

