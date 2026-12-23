struct ParticleVertex {
    float4 position : SV_Position;
    float4 color : COLOR;
    float2 texturePosition : TEXCOORD0;
    nointerpolation uint style : TEXCOORD1;
    float3 world : TEXCOORD2;
    nointerpolation float age : TEXCOORD3;
    nointerpolation float softness : TEXCOORD4;
    nointerpolation float phase : TEXCOORD5;
    nointerpolation float4 aperture : TEXCOORD6;
    nointerpolation float3 beam : TEXCOORD7;
};
// The same transform is evaluated once per sprite on compute or inline
// in the vertex shader on small batches and single-queue devices.
struct ParticleAxes { float4 x, y; };
ParticleAxes particleAxes(Sprite sprite) {
    float s, c;
    sincos(sprite.velocityRotation.w, s, c);
    float3 axis1 = rightVector.xyz, axis2 = upVector.xyz;
    float size = sprite.positionSize.w;
    float guard = 1.0;
    if (uint(sprite.shape.z) == 4u) {
        float pixel = max(0.0, mul(viewProjection, float4(sprite.positionSize.xyz, 1)).w) * rightVector.w;
        size = max(size, 2.45 * pixel);
        guard += 1.5 * pixel / size;
    } else if (sprite.shape.x > 0) {
        float3 motion = sprite.velocityRotation.xyz;
        float2 velocity = float2(dot(motion, axis1), dot(motion, axis2));
        float planarSpeed = length(velocity);
        if (planarSpeed > 0.01) {
            velocity /= planarSpeed;
            float3 vertical = axis1 * velocity.x + axis2 * velocity.y;
            axis1 = axis1 * velocity.y - axis2 * velocity.x;
            axis2 = vertical * (1.0 + min(32.0, planarSpeed * sprite.shape.x));
        }
    }
    ParticleAxes basis;
    basis.x = float4((axis1 * c + axis2 * s) * (size * guard), guard);
    basis.y = float4((axis2 * c - axis1 * s) * (size * guard), 0.0);
    return basis;
}

// Two adjacent RGBA32F texels per sprite, 256 sprites per row.
// Preserve CPU sorting and the sprite index used by both blend groups.
[numthreads(64, 1, 1)]
void particleSetupCs(uint3 id : SV_DispatchThreadID) {
    uint index = id.y * 256u + id.x;
    if (index >= asyncResources.y) return;
    RWTexture2D<float4> output = ResourceDescriptorHeap[asyncResources.z];
    ParticleAxes basis = particleAxes(spriteInstances[index]);
    output[uint2(id.x * 2u, id.y)] = basis.x;
    output[uint2(id.x * 2u + 1u, id.y)] = basis.y;
}

ParticleVertex particleVs(uint vertex : SV_VertexID, uint instanceID : SV_InstanceID) {
    const float2 corners[6] = {float2(-1,-1), float2(1,-1), float2(1,1),
        float2(-1,-1), float2(1,1), float2(-1,1)};
    uint index = firstInstance + instanceID;
    Sprite sprite = spriteInstances[index];
    ParticleAxes basis;
    [branch] if (asyncResources.x != noImage) {
        Texture2D<float4> prepared = ResourceDescriptorHeap[asyncResources.x];
        int3 offset = int3(2u * (index & 255u), index >> 8u, 0);
        basis.x = prepared.Load(offset);
        basis.y = prepared.Load(offset + int3(1, 0, 0));
    } else {
        basis = particleAxes(sprite);
    }
    ParticleVertex output;
    output.style = uint(sprite.shape.z);
    output.texturePosition = corners[vertex] * basis.x.w;
    output.age = sprite.shape.w;
    output.softness = sprite.shape.y;
    output.phase = sprite.velocityRotation.w;
    output.world = sprite.positionSize.xyz + basis.x.xyz * corners[vertex].x + basis.y.xyz * corners[vertex].y;
    output.aperture = sprite.positionSize;
    output.beam = sprite.velocityRotation.xyz;
    output.color = sprite.color;
    if (output.style == 15u) {
        float3 mid = sprite.positionSize.xyz + output.beam * 0.5 - eyeTime.xyz;
        float bound = sqrt(0.25 * dot(output.beam, output.beam) + sprite.positionSize.w * sprite.positionSize.w);
        float d = length(mid);
        float3 alongView = mid / max(0.001, d);
        float3 reference = abs(dot(alongView, upVector.xyz)) > 0.99 ? rightVector.xyz : upVector.xyz;
        float3 along = normalizeOr(cross(alongView, reference),rightVector.xyz);
        float3 across = cross(along, alongView);
        // Tangent rays to the bounding sphere intersect its front plane
        // at R*sqrt((d-R)/(d+R)). Keep full shaft coverage at grazing angles.
        float extent = bound * sqrt(saturate((d - bound) / max(0.001, d + bound)));
        output.world = eyeTime.xyz + mid - alongView * bound +
                       (along * corners[vertex].x + across * corners[vertex].y) * extent;
        output.color.a *= smoothstep(bound+0.35, bound+2.0, d);
    }
    // Reject a shaft whose proxy has reached the camera before it can
    // cover the viewport with fragments of zero optical weight.
    output.position = output.color.a < 0.001 ? float4(0,0,-1,1) : mul(viewProjection, float4(output.world, 1));
    return output;
}
float2 emitterIntegral(float2 x) {
    float2 p = clamp(x, -1.0, 1.0);
    float2 squared = p * p;
    return p * (1.0 + squared * (-2.0 / 3.0 + squared * 0.2));
}
float emitterCoverage(float2 uv, float2 footprint, float support) {
    float2 samplePoint = uv / support;
    float2 halfWidth = footprint * (0.5 / support);
    float2 coverage = (emitterIntegral(samplePoint + halfWidth) - emitterIntegral(samplePoint - halfWidth)) /
        (2.0 * halfWidth);
    return max(0.0, coverage.x * coverage.y);
}
#define JSD_LAMP_TEXT(...) __VA_ARGS__
#define JSD_LAMP_V2 float2
#define JSD_LAMP_V3 float3
#include "lamp_optics.inc"
#undef JSD_LAMP_V3
#undef JSD_LAMP_V2
#undef JSD_LAMP_TEXT
#define JSD_SPARK_TEXT(...) __VA_ARGS__
#include "spark_profile.inc"
#undef JSD_SPARK_TEXT

float particleDepthDistance(int2 pixel) {
    Texture2D<float> sceneDepth = ResourceDescriptorHeap[sceneFeatures.x];
    float depth = sceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0) return 1e5;
    float2 uv = (float2(pixel) + 0.5) * sourceSize.zw;
    float4 hit = mul(inverseViewProjection, float4(uv * float2(2, -2) + float2(-1, 1), depth, 1));
    return length(hit.xyz / max(0.000001, hit.w) - eyeTime.xyz);
}
[earlydepthstencil]
float4 particlePs(ParticleVertex input) : SV_Target {
    if (input.style == 15u) {
        float3 toPlane = input.world - eyeTime.xyz;
        float last = particleDepthDistance(int2(input.position.xy));
        float scatter = lampScattering(normalizeOr(toPlane,float3(0,0,1)),last,input.aperture.xyz-eyeTime.xyz,
            input.beam,input.softness,input.aperture.w);
        return float4(input.color.rgb,scatter*input.color.a);
    }
    if (input.style == 14u) {
        float4 clipPos = mul(viewProjection,float4(input.aperture.xyz,1));
        float2 center = (clipPos.xy / max(0.001,clipPos.w)) * float2(0.5,-0.5) + 0.5;
        int2 pixel = int2(clamp(center * sourceSize.xy, 0.0, sourceSize.xy - 1.0));
        float blocker = particleDepthDistance(pixel);
        float visible = smoothstep(-0.02,0.0,blocker-length(input.aperture.xyz-eyeTime.xyz));
        float2 footprint = fwidth(input.texturePosition);
        float flare = lampDiffraction(input.texturePosition,max(footprint.x,footprint.y));
        return float4(input.color.rgb,flare * visible * input.color.a);
    }
    if (input.style >= 11) {
    float s=input.texturePosition.yx.x, t=input.texturePosition.yx.y;
    float widthAA=min(.18,max(.014,fwidth(t)+fwidth(s)*.42));
    float edge, accent;
    if (input.style==11) {
        float cloud=min(length(input.texturePosition.yx+float2(.30,.14))-.46,
            min(length(input.texturePosition.yx-float2(.10,.23))-.56,length(input.texturePosition.yx-float2(.42,-.19))-.39));
        edge=cloud+.023*sin(15.*s+6.*t);
        accent=smoothstep(.07,.12,t+.18*s+.10*sin(7.*s));
    } else if (input.style==12) {
        float across=t-.13*sin(s*5.+input.age*9.);
        float core=max(abs(across)-(.32-.27*s),abs(s)-.91);
        float tongue=max(abs(t+.27+.1*s)-(.103-.085*s),abs(s+.12)-.68);
        edge=min(core,tongue);
        accent=1.-smoothstep(.04,.12,abs(across)+s*.12);
    } else {
        float bend=t-.14*s*s-.082*sin(4.*s+input.age*3.);
        edge=max(abs(bend)-.11*(1.-s*s),abs(s)-.98);
        float slash=max(abs(bend-.265+.14*s)-.044,abs(s+.22)-.41);
        edge=min(edge,slash);
        accent=smoothstep(-.4,.5,s);
    }
    float coverage=1.-smoothstep(-widthAA,widthAA,edge);
    float outline=smoothstep(-.084-widthAA,-.084+widthAA,edge);
    float3 paint=lerp(input.color.rgb*(.63+.45*accent),float3(.006,.010,.036),outline*.94);
    if(input.style==12)paint+=float3(2.4,1.91,.54)*accent;
    float inkAlpha=coverage*input.color.a;
    return float4(paint,inkAlpha);
}
    float r = dot(input.texturePosition, input.texturePosition);
    float opacity = exp(-r * 3.8) * (1.0 - smoothstep(0.62, 1.0, r));
    if (input.style == 4) {
        float2 footprint = max(fwidth(input.texturePosition), 0.0001);
        opacity = (exp(-11.0 * r) + 0.24 * exp(-5.0 * r)) * (1.0 - smoothstep(0.48,1.0,r));
        float unresolved = smoothstep(0.15,0.31,max(footprint.x,footprint.y));
        if (unresolved > 0.0) opacity = lerp(opacity, emitterCoverage(input.texturePosition, footprint, 0.51) +
            0.24 * emitterCoverage(input.texturePosition, footprint, 0.78), unresolved);
    }
    if (input.style == 5) opacity = 1.0 - smoothstep(0.74, 0.90,
        max(abs(input.texturePosition.x - input.texturePosition.y * 0.3), abs(input.texturePosition.y)));
    if (input.style == 2) {
        float2 footprint = fwidth(input.texturePosition);
        opacity = sparkProfile(input.texturePosition.y, input.texturePosition.x, footprint.y, footprint.x);
    }
    bool rain = input.style == 9;
    if (rain || input.style == 10) {
        float2 footprint = max(fwidth(input.texturePosition), 0.0001);
        float2 edge = 1.0 - smoothstep(float2(0.04, 0.18),
            min(1.0, float2(0.54, 0.91) + 0.42 * footprint), abs(input.texturePosition));
        opacity = edge.x * edge.y * min(1.0, 0.65 / footprint.x);
        // The particle PSO already depth tests against opaque geometry.
        if (input.style == 10) return float4(input.color.rgb, input.color.a * opacity);
    }
    bool smoke = input.style == 8;
    bool vapour = smoke || input.style == 1 || input.style == 7;
    // Keep fine noise anchored to each sprite as it expands and advects.
    if (vapour) {
        // Turbulence and depth can only reduce the alpha bound below.
        // Smoke has an additional optical density gain of at most 1.52.
        if (opacity * input.color.a * (smoke ? 1.52 : 1.0) < 0.001) discard;
        float3 noisePoint = float3(input.texturePosition * (smoke ? 2.2 : 1.5),
            input.phase + input.age * 0.25);
        float turbulence = 0.69 * valueNoise(noisePoint) + 0.31 * valueNoise(noisePoint * 2.3 + 0.4);
        float edge = smoothstep(0.19, 0.67, turbulence + (1.0 - r) * 0.18);
        opacity = smoke ? 1.0 - exp(-opacity * edge * 1.52) : opacity * edge;
    }
    float3 radiance = input.color.rgb;
    float3 viewRay = input.world - eyeTime.xyz;
    float distanceMetres = length(viewRay);
    float3 ray = normalizeOr(viewRay, float3(0, 1, 0));
    if ((vapour || rain) && sceneFeatures.x != noImage && input.softness > 0.001) {
        Texture2D<float> sceneDepth = ResourceDescriptorHeap[sceneFeatures.x];
        float depth = sceneDepth.Load(int3(int2(input.position.xy), 0));
        if (depth > 0.0) {
            float2 uv = input.position.xy * sourceSize.zw;
            float4 background = mul(inverseViewProjection, float4(uv * float2(2, -2) + float2(-1, 1), depth, 1));
            float visibleDistance = length(background.xyz / max(background.w, 0.0001) - eyeTime.xyz);
            opacity *= saturate((visibleDistance - distanceMetres) / input.softness);
        }
    }
    if (opacity * input.color.a < 0.001) discard;
    if (vapour || rain || input.style == 6) {
        float sunScatter = scatterPhase(dot(ray, sunDirection.xyz), rain ? 0.37 : smoke ? 0.42 : 0.31);
        float shadow = vapour ? fogSunVisibility(input.world) : 1.0;
        float3 sunlight = sunColorIntensity.rgb * sunColorIntensity.a * (0.12 * sunScatter * shadow);
        float3 nearby = 0.0;
        if (vapour || ((rain || input.style == 6) && distanceMetres < 42.0)) {
            float2 lightPixel = input.position.xy - temporalOptions.xy * sourceSize.xy;
            uint2 lights = lightClusterRange(lightPixel, mul(viewProjection, float4(input.world, 1.0)).w);
            if (rain) {
                lights.y = min(lights.y, 8u);
                nearby = min(3.0, fogLocalLights(lights, input.world, ray, 0.38) * 0.35) *
                    (1.0 - smoothstep(27.0, 42.0, distanceMetres));
            } else {
                // Bound light work in dense tiles even for overlapping spray.
                lights.y = min(lights.y, input.style == 6 ? 8u : 12u);
                float gain = input.style == 7 ? 0.29 : input.style == 6 ? 0.145 : 0.205;
                nearby = min(2.35, fogLocalLights(lights, input.world, ray, input.style == 7 ? 0.33 : 0.23) * gain);
            }
        }
        radiance *= skyAmbient.rgb * 0.76 + sunlight + nearby;
    }
    if (input.style == 2 || input.style == 4) {
        // Extinction reduces emitted energy without adding fog-colored glow around the emitter.
        radiance *= airTransmission(input.world, distanceMetres);
    } else radiance = applyFog(radiance, input.world, distanceMetres);
    return float4(radiance, input.color.a * opacity);
}
