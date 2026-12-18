cbuffer Frame : register(b0) {
    float4x4 viewProjection, inverseViewProjection, sunProjection;
    float4 eye, sun, sunColor, sky, ground, fog, viewport;
    uint4 lightGrid;
    float4 depthRange;
    float4 irradianceOrigin, irradianceInvSpacing;
    uint4 irradianceCells;
    float4 horizonLight,horizonDirection;
};
cbuffer Instance : register(b1) {
    float4x4 model, normalModel;
    float4 albedo, emission, finish, features, options, car, movement, optics, weather;
};
cbuffer Resolve : register(b2) {
    float4 sourceSize, tone, style, speedOptions, protectedSubject;
};
struct DamageMark { float4 centerRadius, offsetAbrasion, travelCrumple; };
cbuffer Damage : register(b3) { DamageMark damageMarks[8]; };
cbuffer Overlay : register(b4) { float4 uiSize; };
Texture2D<float4> baseMap : register(t0);
Texture2D<float4> normalMap : register(t1);
Texture2D<float4> ormMap : register(t2);
Texture2D<float4> emissiveMap : register(t3);
Texture2D<float> shadowMap : register(t4);
Texture2D<float4> overlayImage : register(t5);
Texture2D<float4> filmImage : register(t6);
Texture2D<float4> hdrImage : register(t7);
struct Lamp { float4 positionRadius, colorIntensity, directionCone, shape; };
StructuredBuffer<Lamp> lamps : register(t8);
StructuredBuffer<uint2> tileRanges : register(t9);
StructuredBuffer<uint> tileLights : register(t10);
Texture2D<float4> irradianceGrid : register(t11);
SamplerState materialSampler : register(s0);
SamplerState linearClamp : register(s1);
SamplerComparisonState shadowSampler : register(s2);

struct Vertex {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};
struct Surface {
    float4 clip : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : COLOR0;
    float viewDepth : TEXCOORD3;
    float3 local : TEXCOORD4;
};
float3 damagePosition(float3 position) {
    float3 result=position;
    [loop] for (uint j=0;j<(uint)car.x;++j) {
        DamageMark mark=damageMarks[j];
        float3 relative=position-mark.centerRadius.xyz;
        float radius=mark.centerRadius.w;
        float radius2=max(1e-10,radius*radius);
        float distance2=dot(relative,relative)/radius2;
        if (distance2>=2.9) continue;
        float narrow=saturate(1.0-distance2);
        float weight=narrow*narrow;
        float3 offset=mark.offsetAbrasion.xyz;
        float depth2=dot(offset,offset);
        if (mark.travelCrumple.w>0 && depth2>=1e-10) {
            float3 inward=offset*rsqrt(depth2);
            float3 tangent=mark.travelCrumple.xyz-inward*dot(mark.travelCrumple.xyz,inward);
            float square=dot(tangent,tangent);
            if (square>=1e-6) {
                tangent*=rsqrt(square);
                float3 across=cross(inward,tangent);
                float span=dot(relative,across);
                float3 metric=relative-.654*tangent*dot(relative,tangent)-.36*across*span-.45*inward*dot(relative,inward);
                float broad=saturate(1.0-dot(relative,metric)/radius2);
                float stripe=span/(.44*radius);
                float crease=saturate(1.0-stripe*stripe);
                weight=lerp(weight,broad*broad*(.80+.48*crease*crease),mark.travelCrumple.w);
            }
        }
        result+=offset*weight;
    }
    return result;
}
Surface worldVertex(Vertex input) {
    Surface result;
    result.local=input.position;
    result.world=mul(model,float4(damagePosition(input.position),1)).xyz;
    if (car.z>0 && car.w>0) {
        float3 hub=mul(model,float4(0,0,0,1)).xyz;
        float3 axle=mul((float3x3)model,float3(1,0,0));
        float3 vertical=normalize(float3(0,1,0)-axle*(axle.y/max(1e-8,dot(axle,axle))));
        result.world+=vertical*max(0.0,car.w-car.z-dot(result.world-hub,vertical));
    }
    result.normal=mul((float3x3)normalModel,input.normal);
    result.uv=input.uv*options.x;
    result.color=input.color*albedo;
    if (movement.x>0.0) {
        float weight=saturate(movement.y>.5?input.color.a:input.uv.y);
        float phase=dot(result.world.xz,float2(.25,.33))+eye.w*1.6;
        result.world.xz+=float2(sin(phase),cos(phase*.79))*weight*weight*movement.x*.20;
    }
    if (movement.y>.5) result.color.a=albedo.a;
    if (movement.z>.5) {
        float phase=dot(result.world.xz,float2(.33,.51))+eye.w*1.4;
        float height=sin(phase)*movement.w*.045;
        result.world.y+=height;
        result.normal-=float3(.33,0,.51)*cos(phase)*movement.w*.045;
    }
    result.clip=mul(viewProjection,float4(result.world,1));
    result.viewDepth=result.clip.w;
    return result;
}
Surface sceneVs(Vertex input) {
    Surface result=worldVertex(input);
    float precision=abs(result.clip.z)*9.53674316e-7;
    float worldCap=.003*depthRange.x/max(result.clip.w,.001);
    result.clip.z+=clamp(options.y,0.0,4.0)*min(precision,worldCap);
    return result;
}
Surface shadowVs(Vertex input) {
    Surface result=worldVertex(input);
    result.clip=mul(sunProjection,float4(result.world,1));
    return result;
}
float2 coordinates(Surface input,float3 normal) {
    if (options.w<0.5) return input.uv;
    float3 p=input.world*options.x, weight=abs(normal);
    if (weight.y>=max(weight.x,weight.z)) return p.xz;
    return weight.x>weight.z?p.zy:p.xy;
}
void shadowPs(Surface input) {
    clip(input.color.a*baseMap.Sample(materialSampler,coordinates(input,input.normal)).a-features.z);
}
float3 safeNormalize(float3 value,float3 fallback) {
    float square=dot(value,value);
    return square>1e-10?value*rsqrt(square):fallback;
}
float shadow(Surface input,float3 normal,float nDotSun) {
    if (features.y<.5 || depthRange.z<=0) return 1.0;
    float4 projected=mul(sunProjection,float4(input.world+normal*depthRange.z*.6,1));
    float3 ndc=projected.xyz/projected.w;
    float2 uv=ndc.xy*float2(.5,-.5)+.5;
    float edge=max(abs(ndc.x),abs(ndc.y));
    if (edge>=1.0 || ndc.z<0.0 || ndc.z>1.0) return 1.0;
    float refDepth=ndc.z-lerp(.0012,.00025,nDotSun);
    return lerp(shadowMap.SampleCmpLevelZero(shadowSampler,uv,refDepth),1.0,smoothstep(.84,1.0,edge));
}
float3 skyRadiance(float3 direction) {
    float horizon=saturate(direction.y*.75+.38);
    float3 upper=sky.rgb*lerp(.64,1.25,horizon);
    float3 horizonTint=lerp(ground.rgb,sky.rgb,smoothstep(-.30,.26,direction.y));
    return lerp(horizonTint,upper,smoothstep(-.18,.52,direction.y)) +
        horizonRadiance(direction,horizonDirection.xyz,horizonLight.rgb);
}
float3 lightResponse(float3 base,float3 normal,float3 coatNormal,float3 towardEye,float3 towardLight,
                     float rough,float metal,float coat,float coatRough,float pavementPool) {
    float wrap=finish.w;
    float diffuse=saturate((dot(normal,towardLight)+wrap)/(1.0+wrap));
    float3 halfway=safeNormalize(towardEye+towardLight,normal);
    float gloss=pow(saturate(dot(normal,halfway)),lerp(104.0,3.0,rough));
    float3 f0=lerp(float3(.04,.04,.04),base,metal);
    float fresnel=coat*(.04+.96*pow(1.0-saturate(dot(halfway,towardEye)),5.0));
    [branch] if (pavementPool>=0.0) {
        fresnel=coat*pavementFresnel(dot(halfway,towardEye),pavementPool);
        float through=1.0-fresnel;
        float top=fresnel*pavementSpecular(coatNormal,towardEye,towardLight,halfway,coatRough*coatRough,pavementPool);
        return (base*(1.0-metal)*.76+f0*gloss*lerp(2.2,.3,rough)*through)*(through*diffuse)+top;
    }
    float lobe=pow(saturate(dot(coatNormal,halfway)),lerp(340.0,7.0,coatRough));
    return diffuse*((base*(1.0-metal)*.76+f0*gloss*lerp(2.2,.3,rough))*(1.0-fresnel)+
        fresnel*lobe*lerp(9.0,1.3,coatRough));
}
float4 scenePs(Surface input,bool front : SV_IsFrontFace) : SV_Target {
    if (car.y>0.5) {
        float radius=length(input.uv*2.0-1.0);
        float coverage=1.0-smoothstep(car.y>1.5?.03:.24,.99,radius);
        return float4(input.color.rgb,input.color.a*coverage*coverage);
    }
    float3 geometric=safeNormalize(input.normal,float3(0,1,0));
    if (!front) geometric=-geometric;
    float3 normal=geometric;
    float2 uv=coordinates(input,normal);
    float2 du=ddx(uv), dv=ddy(uv);
    float4 base=baseMap.SampleGrad(materialSampler,uv,du,dv)*input.color;
    if (features.x>.5 && features.x<1.5) clip(base.a-features.z);
    float3 color=max(0.0,base.rgb);
    if (features.x>2.5) return float4(color,base.a);
    float4 orm=ormMap.SampleGrad(materialSampler,uv,du,dv);
    if (options.z>0.0) {
        float3 x=ddx(input.world),y=ddy(input.world);
        float3 tangent=x*dv.y-y*du.y,bitangent=y*du.x-x*dv.x;
        float mag=max(dot(tangent,tangent),dot(bitangent,bitangent));
        float determinant=du.x*dv.y-du.y*dv.x;
        if (mag>1e-12 && abs(determinant)>1e-10) {
            float3 map=normalMap.SampleGrad(materialSampler,uv,du,dv).xyz*2.0-1.0;
            if (features.w>.5) map.z=sqrt(saturate(1.0-dot(map.xy,map.xy)));
            float orientation=sign(determinant)*rsqrt(mag);
            normal=safeNormalize(normal*max(.15,map.z)+
                (tangent*map.x+bitangent*map.y)*(orientation*options.z),normal);
        }
    }
    float3 fromEye=input.world-eye.xyz;
    float distance=length(fromEye);
    float3 view=safeNormalize(-fromEye,normal);
    float3 nx=ddx(normal),ny=ddy(normal);
    float roughSpan=abs(ddx(orm.g))+abs(ddy(orm.g));
    float variance=min(.16,.20*(dot(nx,nx)+dot(ny,ny))+.30*roughSpan*roughSpan*finish.x*finish.x);
    float dryRough=finish.x*orm.g;
    float drainage=lerp(.74,1.0,smoothstep(.45,.96,abs(geometric.y)));
    if (weather.x>.5 && features.x<.5) {
        orm.a = pavementRetention(orm.a, input.color.a);
        dryRough = clamp(dryRough * (1.0 - 0.115 * smoothstep(0.71,0.95,input.color.a) *
            (1.0-smoothstep(0.975,1.0,input.color.a))), 0.06, 1.0);
        base.a = 1.0;
    }
    float wet=saturate(finish.z*lerp(1.0,orm.a*drainage,optics.z));
    WaterFilm film={0.0,wet*.20,max(optics.x,wet*.68),optics.y};
    bool pavedFilm=weather.x>.5 && finish.z>.001;
    bool detailedFilm=pavedFilm && weather.x>1.5;
    float wetFootprint=max(length(ddx(input.world)),length(ddy(input.world)))*viewport.w;
    [branch] if (detailedFilm)
        film=detailedPavement(input.world,finish.z,orm.a,geometric.y,horizonLight.w,optics.x,optics.y,wetFootprint);
    else if (pavedFilm) film=layeredWater(input.world,finish.z,orm.a,geometric.y,horizonLight.w,optics.x,optics.y);
    float pavementPool=detailedFilm?film.pooling:-1.0;
    float coat=film.coat;
    float coatRough=sqrt(saturate(film.roughness*film.roughness+variance*(.32-.22*film.pooling)));
    float leveling=pavedFilm?max(wet*.46,film.pooling*.91):max(optics.x*.60,wet*.66);
    if (detailedFilm) leveling=max(wet*.31,film.pooling*.965);
    float3 coatNormal=safeNormalize(lerp(normal,geometric,leveling),normal);
    if (pavedFilm) {
        float impact=film.pooling*horizonLight.w;
        float3 tilt=rainFilmSlope(input.world,eye.w,wetFootprint,impact);
        if (detailedFilm) tilt=.53*tilt+pavementSlope(input.world,eye.w,wetFootprint,impact);
        coatNormal=safeNormalize(coatNormal-tilt,coatNormal);
    }
    float rough=sqrt(saturate(pow(clamp(dryRough*(1.0-.47*wet),.095,1.0),2.0)+variance));
    color*=1.0-film.darkening;
    [loop] for (uint j=0;j<(uint)car.x;++j) {
        DamageMark mark=damageMarks[j];
        float3 relative=input.local-mark.centerRadius.xyz;
        float distance2=dot(relative,relative)/max(1e-10,mark.centerRadius.w*mark.centerRadius.w);
        float abrasion=saturate(1.0-distance2)*mark.offsetAbrasion.w;
        color=lerp(color,color*.47+float3(.025,.027,.028),abrasion);
        rough=lerp(rough,.9,abrasion);
        coat*=1.0-.82*abrasion;
    }
    float metal=saturate(finish.y*orm.b);
    float pane=max(0.0,weather.y-.04)*orm.a*(1.0-metal);
    color*=1.0-pane;
    float skySide=dot(normal.xz,sun.xz)*saturate(sun.w);
    float3 ambient=lerp(ground.rgb,sky.rgb,saturate(normal.y*.5+.5+.135*skySide))*sky.a;
    if (irradianceOrigin.w>0.0) {
        float3 cell=(input.world+normal*2.0-irradianceOrigin.xyz)*irradianceInvSpacing.xyz;
        ambient+=sampleIrradianceAtlas(irradianceGrid,linearClamp,cell,irradianceCells.xyz)*
            (irradianceOrigin.w*(.74+.26*saturate(1.0-normal.y)));
    }
    float3 lit=color*ambient*orm.r*(1.0-metal);
    float nDotSun=saturate(dot(normal,sun.xyz));
    if (sun.w>0 && nDotSun+.15>0)
        lit+=lightResponse(color,normal,coatNormal,view,sun.xyz,rough,metal,coat,coatRough,pavementPool)*
            sunColor.rgb*sun.w*shadow(input,normal,nDotSun);
    if (lightGrid.x!=0u) {
        uint2 coordinate=min((uint2)input.clip.xy/lightGrid.z,lightGrid.xy-1u);
        uint slice=min((uint)log2(max(1.0,input.viewDepth)),lightGrid.w-1u);
        uint2 range=tileRanges[(slice*lightGrid.y+coordinate.y)*lightGrid.x+coordinate.x];
        float3 local=0;
        [loop] for (uint index=0;index<range.y;++index) {
            Lamp lamp=lamps[tileLights[range.x+index]];
            float3 delta=lamp.positionRadius.xyz-input.world;
            float square=dot(delta,delta);
            float extent=lamp.positionRadius.w;
            if (square>=extent*extent || square<.00001) continue;
            float3 ray=delta*rsqrt(square);
            float fade=saturate(1.0-square/(extent*extent));
            float weight=fade*fade/max(lamp.shape.w*lamp.shape.w,square);
            if (lamp.shape.z<.5) weight=fade*fade;
            weight*=lightAngularWeight((int)lamp.shape.y,-ray,lamp.directionCone.xyz,lamp.shape.x,lamp.directionCone.w);
            local+=lamp.colorIntensity.rgb*(lamp.colorIntensity.w*weight)*
                lightResponse(color,normal,coatNormal,view,ray,rough,metal,coat,coatRough,pavementPool);
        }
        lit+=local/(1.0+max(max(local.r,local.g),local.b)*.075);
    }
    float grazing=pow(1.0-saturate(dot(normal,view)),5.0);
    float3 f0=lerp(float3(.04,.04,.04),color,metal)+pane;
    float coatF=coat*(detailedFilm?pavementFresnel(dot(coatNormal,view),pavementPool):.04+.96*grazing);
    lit+=skyRadiance(reflect(-view,normal))*(f0+(1.0-f0)*grazing)*(1.0-.70*rough)*(1.0-coatF);
    lit+=skyRadiance(reflect(-view,coatNormal))*coatF*(1.0-.55*coatRough);
    float3 emitted=emission.rgb*(1.0-pane);
    if (any(emitted>0)) {
        float footprint=emission.w>0.5?distantEmissionScale(dot(fromEye,fromEye),
            max(length(ddx(input.world)),length(ddy(input.world))),viewport.w):1.0;
        if (footprint>1.0) {
            uint w,h;
            emissiveMap.GetDimensions(w,h);
            float2 size=float2(w,h);
            float2 dx=du*size,dy=dv*size;
            float lod=log2(max(.001,footprint*sqrt(max(dot(dx,dx),dot(dy,dy)))));
            emitted*=emissiveMap.SampleLevel(materialSampler,uv,lod).rgb;
        } else emitted*=emissiveMap.SampleGrad(materialSampler,uv,du,dv).rgb;
    }
    lit+=emitted;
    float fogDistance=max(0.0,distance-18.0);
    float fogAlpha=1.0-exp(-fogDistance*fog.w*exp(-max(0.0,input.world.y)*depthRange.w));
    lit=lerp(lit,fog.rgb,saturate(fogAlpha));
    float opacity=features.x>1.5?saturate(base.a+grazing*optics.w):1.0;
    return float4(min(lit,128.0),opacity);
}

struct Screen { float4 clip : SV_Position; float2 uv : TEXCOORD0; };
Screen screenVs(uint id : SV_VertexID) {
    Screen result;
    result.uv=float2((id<<1u)&2u,id&2u);
    result.clip=float4(result.uv*float2(2,-2)+float2(-1,1),0,1);
    return result;
}
float4 skyPs(Screen input) : SV_Target {
    float4 worldPoint=mul(inverseViewProjection,float4(input.uv*float2(2,-2)+float2(-1,1),.01,1));
    float3 direction=safeNormalize(worldPoint.xyz/worldPoint.w-eye.xyz,float3(0,0,1));
    float disc=smoothstep(.99985,.99995,dot(direction,sun.xyz));
    return float4(skyRadiance(direction)+sunColor.rgb*sun.w*disc*.8,1);
}
float3 toneMap(float3 value) {
    return sceneToDisplay(value,(int)tone.y,tone.x,style.y,style.x,speedOptions.z);
}
float luma(float3 c) { return dot(c,float3(.299,.587,.114)); }
float3 radiance(float2 uv) { return hdrImage.SampleLevel(linearClamp,uv,0).rgb; }
float4 resolvePs(Screen input) : SV_Target {
    float2 uv=input.uv;
    float3 center=radiance(uv);
    float2 radial=uv-float2(.5,.53);
    float amount=speedOptions.x*smoothstep(.20,.64,length(radial));
    if (protectedSubject.z>0 && protectedSubject.w>0) {
        float ellipse=length((uv-protectedSubject.xy)/protectedSubject.zw);
        amount*=smoothstep(.85,1.34,ellipse);
    }
    if (amount>.001) {
        float shift=.054*amount;
        center=(center*2.0+radiance(uv-radial*shift)+radiance(uv-radial*shift*2.0)+
            radiance(uv-radial*shift*3.0))*.2;
    }
    if (tone.w>0.0) {
        float3 bloom=bloomHighlight(center,tone.x,tone.z)*.30;
        const float2 axes[4]={float2(1,1),float2(-1,1),float2(1,-1),float2(-1,-1)};
        [unroll] for (uint i=0;i<4;++i)
            bloom+=bloomHighlight(radiance(uv+axes[i]*sourceSize.xy*3.25),tone.x,tone.z)*.175;
        if (speedOptions.w>=3.0) {
            float2 wing=float2(8.0,1.3)*sourceSize.xy;
            float3 glare=bloomHighlight(radiance(uv+wing),tone.x,tone.z)+
                bloomHighlight(radiance(uv-wing),tone.x,tone.z);
            if (speedOptions.w>=4.0) {
                // Approximate the wider Ultra shoulder in the single-pass renderer.
                float2 innerWing=float2(5.0,-0.5)*sourceSize.xy;
                float3 innerGlow=bloomHighlight(radiance(uv+innerWing),tone.x,tone.z)+
                    bloomHighlight(radiance(uv-innerWing),tone.x,tone.z);
                bloom=bloom*.89+innerGlow*.036+glare*.019;
            } else bloom=bloom*.91+glare*.045;
        }
        center+=bloom*tone.w;
    }
    float3 result=toneMap(center);
    if (style.z>.5) {
        float nw=luma(toneMap(radiance(uv+sourceSize.xy*float2(-1,-1))));
        float ne=luma(toneMap(radiance(uv+sourceSize.xy*float2(1,-1))));
        float sw=luma(toneMap(radiance(uv+sourceSize.xy*float2(-1,1))));
        float se=luma(toneMap(radiance(uv+sourceSize.xy*float2(1,1))));
        float low=min(luma(result),min(min(nw,ne),min(sw,se)));
        float high=max(luma(result),max(max(nw,ne),max(sw,se)));
        if (high-low>max(.04,high*.12)) {
            float2 direction=float2(sw+se-nw-ne,nw+sw-ne-se);
            float rate=rcp(min(abs(direction.x),abs(direction.y))+(nw+ne+sw+se)*.03125+.008);
            direction=clamp(direction*rate,-6.0,6.0)*sourceSize.xy;
            float3 inner=(toneMap(radiance(uv-direction/6.0))+toneMap(radiance(uv+direction/6.0)))*.5;
            float3 outer=inner*.5+(toneMap(radiance(uv-direction*.5))+toneMap(radiance(uv+direction*.5)))*.25;
            float l=luma(outer);
            result=l<low || l>high?inner:outer;
        }
    }
    return float4(result*(1.0-(style.w+speedOptions.y*.36)*smoothstep(.21,.72,length(radial))),1);
}

struct UiInput { float2 p : POSITION; float2 uv : TEXCOORD0; float4 tint : COLOR0; };
struct UiOutput { float4 clip : SV_Position; float2 uv : TEXCOORD0; float4 tint : COLOR0; };
UiOutput overlayVs(UiInput input) {
    UiOutput result;
    result.clip=float4(input.p/uiSize.xy*float2(2,-2)+float2(-1,1),0,1);
    result.uv=input.uv;
    result.tint=input.tint;
    return result;
}
float4 overlayPs(UiOutput input) : SV_Target {
    if (input.uv.x<0.0) return input.tint;
    if (uiSize.z<.5) return overlayImage.Sample(linearClamp,input.uv)*input.tint;
    if (input.uv.y>=2.0) return filmImage.Sample(linearClamp,input.uv-float2(0,2))*input.tint;
    float coverage=overlayImage.Sample(linearClamp,input.uv).r;
    float edge=clamp(fwidth(coverage)*.55,.017,.28);
    return float4(input.tint.rgb,input.tint.a*smoothstep(.49-edge,.49+edge,coverage));
}
