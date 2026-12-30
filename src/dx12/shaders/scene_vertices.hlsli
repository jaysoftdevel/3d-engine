struct VertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

struct SceneVertex {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : COLOR0;
    nointerpolation uint instance : TEXCOORD3;
    float3 source : TEXCOORD4;
    float3 local : TEXCOORD5;
};

// The return vector holds the weight gradient and the displacement weight.
float4 panelBend(float3 relative,float radius,float3 displacement,float4 travel,float narrow) {
    float inverseRadiusSquared=1./max(1e-12,radius*radius);
    float depthSquared=dot(displacement,displacement);
    float3 narrowGradient=relative*(-4.*narrow*inverseRadiusSquared);
    float4 contactBend=float4(narrowGradient,narrow*narrow);
    if (travel.w<=0. || depthSquared<1e-10) return contactBend;

    float3 inward=displacement*rsqrt(depthSquared);
    float3 tangent=travel.xyz-inward*dot(travel.xyz,inward);
    float tangentSquared=dot(tangent,tangent);
    if (tangentSquared<1e-6) return contactBend;
    tangent*=rsqrt(tangentSquared);
    float3 across=cross(inward,tangent);
    float span=dot(relative,across);
    // A pressure ridge bows along the loaded panel. Material folds
    // either side of the ridge. The gradient also bends the specular
    // normal, including on adjacent draws with duplicated seam vertices.
    float along=dot(relative,tangent);
    float3 metric=relative-.51*along*tangent-.30*span*across-.40*dot(relative,inward)*inward;
    float broad=max(0.,1.-dot(relative,metric)*inverseRadiusSquared);
    float stripe=(span+.12*along*along/radius)/(.44*radius);
    float crease=max(0.,1.-stripe*stripe);
    float shoulder=(stripe*stripe-1.10)*1.12;
    float fold=max(0.,1.-shoulder*shoulder);
    float ridge=.84+.44*crease*crease-.18*fold*fold;
    float slope=stripe*(-1.76*crease+1.6128*fold*shoulder);
    float3 creaseGradient=(across+tangent*(.24*along/radius))*(slope/(.44*radius));
    float3 broadGradient=metric*(-4.*broad*inverseRadiusSquared);
    return lerp(contactBend,float4(broadGradient*ridge+creaseGradient*broad*broad,broad*broad*ridge),travel.w);
}
float3 deformPanel(Instance d, float3 origin, inout float3 normal) {
    // A draw without damage has the identity deformation and normal matrix.
    [branch] if (d.damage.y == 0u) return origin;
    float3 position = origin;
    float3 x = float3(1, 0, 0), y = float3(0, 1, 0), z = float3(0, 0, 1);
    [loop] for (uint j = 0; j < d.damage.y; ++j) {
        Mark mark = marks[d.damage.x + j];
        float3 relative = origin - mark.centerRadius.xyz;
        float radius = mark.centerRadius.w;
        float rangeSquared = dot(relative, relative) / max(1e-12, radius * radius);
        if (rangeSquared >= 2.9) continue;
        float3 offset = mark.offsetAbrasion.xyz;
        float4 bend = panelBend(relative, radius, offset, mark.travel, max(0.0, 1.0 - rangeSquared));
        position += offset * bend.w;
        x += offset * bend.x;
        y += offset * bend.y;
        z += offset * bend.z;
    }
    float3 bentNormal = cross(y, z) * normal.x + cross(z, x) * normal.y + cross(x, y) * normal.z;
    if (dot(bentNormal, bentNormal) > 1e-10) normal = bentNormal;
    return position;
}

void deformWorld(Instance d, float windWeight, inout float3 world, inout float3 normal) {
    if (d.movement.x > 0) {
        float2 sway = float2(sin(dot(world.xz, float2(0.37, 0.21)) + eyeTime.w * 1.9),
            cos(dot(world.xz, float2(0.19, 0.28)) + eyeTime.w * 1.3));
        world.xz += sway * d.movement.x * windWeight * windWeight;
    }
    if (d.movement.y > 0) {
        float2 wave = d.movement.z < 1.5 ? float2(0.98, 0.26) : float2(3.21, 1.53);
        float phase = dot(world.xz, wave) + eyeTime.w * 1.53;
        float magnitude = d.movement.y * (d.movement.z < 1.5 ? 0.071 : 0.012);
        world.y += sin(phase) * magnitude;
        float2 gradient = cos(phase) * magnitude * wave;
        normal = normalizeOr(normal - float3(gradient.x, 0, gradient.y), normal);
    }
    if (d.tire.y > 0) {
        float3 axle = mul((float3x3)d.model, float3(1, 0, 0));
        float3 up = normalizeOr(float3(0, 1, 0) - axle * (axle.y / max(dot(axle, axle), 1e-8)), float3(0, 1, 0));
        float3 center = mul(d.model, float4(0, 0, 0, 1)).xyz;
        float penetration = d.tire.y - d.tire.x - dot(world - center, up);
        float shoulder = max(0.001, d.tire.y * 0.44);
        float blend = saturate(0.5 + 0.5 * penetration / shoulder);
        world += up * (blend * blend * shoulder + max(0.0, penetration - shoulder));
    }
}

SceneVertex worldVertex(VertexInput input, uint instanceID) {
    SceneVertex output;
    output.instance = firstInstance + instanceID;
    Instance d = instances[output.instance];
    float3 normal = input.normal;
    output.source = input.position;
    output.local = deformPanel(d, input.position, normal);
    output.world = mul(d.model, float4(output.local, 1)).xyz;
    output.normal = normalizeOr(mul((float3x3)d.normalModel, normal), float3(0, 1, 0));
    bool bakedWindWeight = (d.modes.w & 1024u) != 0u;
    deformWorld(d, bakedWindWeight ? saturate(input.color.a) : input.uv.y, output.world, output.normal);
    output.uv = input.uv;
    output.color = input.color * d.albedo;
    if (bakedWindWeight) output.color.a = d.albedo.a;
    output.position = mul(viewProjection, float4(output.world, 1));
    return output;
}

SceneVertex sceneVs(VertexInput input, uint instanceID : SV_InstanceID) {
    SceneVertex output;
    [branch] if (exposureResources.w < 3u) {
        output = (SceneVertex)0;
        output.instance = firstInstance + instanceID;
        output.position = mul(viewProjection, mul(instances[output.instance].model, float4(input.position, 1)));
    } else output = worldVertex(input, instanceID);
    float bias = clamp(instances[output.instance].movement.w, 0.0, 4.0);
    // At most a few depth bits and three millimetres per bias unit in view
    // space. A floating-point-scaled bias alone still grows with distance.
    float precision = abs(output.position.z) * 9.53674316e-7;
    float worldCap = 0.003 * temporalOptions.w / max(output.position.w, 0.001);
    output.position.z += bias * min(precision, worldCap);
    return output;
}

// Reuse the exact camera transform, deformation and depth bias. The
// depth-only signature lets the compiler drop all unused surface attributes.
float4 solidDepthVs(VertexInput input, uint instanceID : SV_InstanceID) : SV_Position {
    return sceneVs(input, instanceID).position;
}

SceneVertex shadowVs(VertexInput input, uint instanceID : SV_InstanceID) {
    SceneVertex output = worldVertex(input, instanceID);
    output.position = mul(sunViewProjection, float4(output.world, 1));
    return output;
}

float4 solidShadowVs(VertexInput input, uint instanceID : SV_InstanceID) : SV_Position {
    // Opaque shadow casters only need deformed position. Cutouts use shadowVs for alpha sampling.
    SceneVertex output = worldVertex(input, instanceID);
    return mul(sunViewProjection, float4(output.world, 1));
}

