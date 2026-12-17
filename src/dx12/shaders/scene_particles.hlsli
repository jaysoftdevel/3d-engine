struct ParticleVertex {
    float4 position : SV_Position;
    float4 color : COLOR;
    float2 texturePosition : TEXCOORD0;
    nointerpolation uint style : TEXCOORD1;
    float3 world : TEXCOORD2;
    nointerpolation float age : TEXCOORD3;
    nointerpolation float softness : TEXCOORD4;
    nointerpolation float phase : TEXCOORD5;
};
ParticleVertex particleVs(uint vertex : SV_VertexID, uint instanceID : SV_InstanceID) {
    const float2 corners[6] = {float2(-1,-1), float2(1,-1), float2(1,1),
        float2(-1,-1), float2(1,1), float2(-1,1)};
    Sprite sprite = spriteInstances[firstInstance + instanceID];
    ParticleVertex output;
    output.style = uint(sprite.shape.z);
    output.texturePosition = corners[vertex];
    float2 offset = output.texturePosition;
    float s, c;
    sincos(sprite.velocityRotation.w, s, c);
    offset = float2(c * offset.x - s * offset.y, s * offset.x + c * offset.y);
    float3 axis1 = rightVector.xyz, axis2 = upVector.xyz;
    float3 center = sprite.positionSize.xyz;
    float3 motion = sprite.velocityRotation.xyz;
    float size = sprite.positionSize.w;
    float alpha = sprite.color.a;
    output.age = sprite.shape.w;
    output.softness = sprite.shape.y;
    output.phase = sprite.velocityRotation.w;
    if (sprite.flight.w > 0) {
        float t = sprite.flight.x, drag = sprite.flight.z;
        float3 gravity = float3(0, sprite.flight.y, 0);
        if (drag < 0.015) {
            center += (motion + 0.5 * gravity * t) * t;
            motion += gravity * t;
        } else {
            // Use a series at tiny t to match the CPU's stable cull/sort trajectory.
            float3 drift = sprite.windHeight.xyz + gravity / drag;
            float3 initial = motion - drift;
            float normalizedTime = drag * t;
            float decay = exp(-normalizedTime);
            float travel = normalizedTime < 0.01 ? t * (1.0 - normalizedTime * (0.5 - normalizedTime / 6.0)) :
                (1.0 - decay) / drag;
            center += drift * t + initial * travel;
            motion = drift + initial * decay;
        }
        float3 ground = sprite.groundNormal.xyz;
        if (dot(ground, ground) > 0.5)
            alpha *= smoothstep(0.006, 0.026, dot(center, ground) - sprite.windHeight.w);
        float life = max(0.0, 1.0 - output.age);
        alpha *= sqrt(life) * (output.style == 2 ? 1.0 : life);
        if (output.style == 7) size *= 1.0 + output.age * 1.65;
        if (output.style == 8) size *= 1.0 + output.age * 2.65;
    }
    if (output.style == 4) {
        // Expand distant emitters just enough to integrate their energy across pixel boundaries.
        float pixel = max(0.0, mul(viewProjection, float4(center, 1)).w) * rightVector.w;
        size = max(size, 2.45 * pixel);
        float guard = 1.0 + 1.5 * pixel / size;
        output.texturePosition *= guard;
        offset *= guard;
    }
    float2 velocity = float2(dot(motion, axis1), dot(motion, axis2));
    float planarSpeed = length(velocity);
    if (output.style != 4 && sprite.shape.x > 0 && planarSpeed > 0.01) {
        velocity /= planarSpeed;
        float3 vertical = axis1 * velocity.x + axis2 * velocity.y;
        axis1 = axis1 * velocity.y - axis2 * velocity.x;
        axis2 = vertical;
        offset.y *= 1.0 + min(32.0, planarSpeed * sprite.shape.x);
    }
    output.world = center + (axis1 * offset.x + axis2 * offset.y) * size;
    output.position = mul(viewProjection, float4(output.world, 1));
    output.color = float4(sprite.color.rgb, alpha);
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
[earlydepthstencil]
float4 particlePs(ParticleVertex input) : SV_Target {
    float r = dot(input.texturePosition, input.texturePosition);
    float opacity = exp(-r * 3.8) * (1.0 - smoothstep(0.62, 1.0, r));
    if (input.style == 4) {
        float2 footprint = max(fwidth(input.texturePosition), 0.0001);
        opacity = emitterCoverage(input.texturePosition, footprint, 0.51) +
            0.24 * emitterCoverage(input.texturePosition, footprint, 0.84);
    }
    if (input.style == 5) opacity = 1.0 - smoothstep(0.74, 0.90,
        max(abs(input.texturePosition.x - input.texturePosition.y * 0.3), abs(input.texturePosition.y)));
    if (input.style == 2)
        opacity = (1.0 - smoothstep(0.05, 0.95, abs(input.texturePosition.x))) *
            (1.0 - smoothstep(0.12, 1.0, abs(input.texturePosition.y)));
    bool rain = input.style == 9;
    if (rain) {
        float2 footprint = max(fwidth(input.texturePosition), 0.0001);
        float2 edge = 1.0 - smoothstep(float2(0.04, 0.18),
            min(1.0, float2(0.54, 0.91) + 0.42 * footprint), abs(input.texturePosition));
        opacity = edge.x * edge.y * min(1.0, 0.65 / footprint.x);
    }
    bool smoke = input.style == 8;
    bool vapour = smoke || input.style == 1 || input.style == 7;
    // Keep fine noise anchored to each sprite as it expands and advects.
    if (vapour) {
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
                if (input.style == 6) lights.y = min(lights.y,8u);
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
