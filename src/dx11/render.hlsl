cbuffer Frame : register(b0) {
    float4x4 viewProjection, inverseViewProjection, sunProjection;
    float4 eye, sun, sunColor, sky, ground, fog, viewport;
    uint4 lightGrid;
    float4 depthRange;
    float4 irradianceOrigin, irradianceInvSpacing;
    uint4 irradianceCells; // xyz volume dimensions, w InspectionStage
    float4 horizonLight,horizonDirection;
    float4 atmosphere,cloudLayer,moonDirectionRadius,celestialOptions;
    float4 starBasisX,starBasisY,starBasisZ;
    float4 daylightGrade;
};
cbuffer Instance : register(b1) {
    float4x4 model, normalModel;
    float4 albedo, emission, finish, features, options, car, movement, optics, weather, scatterTint, refinish;
};
cbuffer Resolve : register(b2) {
    float4 sourceSize, tone, style, speedOptions, protectedSubject;
    float4 resolveLens, reverseDepth;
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
struct Lamp { float4 positionRadius, colorIntensity, directionCone, shape, emitter, emitterCross; };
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
float3 damagePosition(float3 origin, inout float3 normal) {
    // A draw without damage has the identity deformation and normal matrix.
    [branch] if ((uint)car.x == 0u) return origin;
    float3 position = origin;
    float3 x = float3(1, 0, 0), y = float3(0, 1, 0), z = float3(0, 0, 1);
    [loop] for (uint j = 0; j < (uint)car.x; ++j) {
        DamageMark mark = damageMarks[j];
        float3 relative = origin - mark.centerRadius.xyz;
        float radius = mark.centerRadius.w;
        float rangeSquared = dot(relative, relative) / max(1e-12, radius * radius);
        if (rangeSquared >= 2.9) continue;
        float3 offset = mark.offsetAbrasion.xyz;
        float4 bend = panelBend(relative, radius, offset, mark.travelCrumple, max(0.0, 1.0 - rangeSquared));
        position += offset * bend.w;
        x += offset * bend.x;
        y += offset * bend.y;
        z += offset * bend.z;
    }
    float3 bentNormal = cross(y, z) * normal.x + cross(z, x) * normal.y + cross(x, y) * normal.z;
    if (dot(bentNormal, bentNormal) > 1e-10) normal = bentNormal;
    return position;
}

Surface worldVertex(Vertex input) {
    Surface result;
    result.local=input.position;
    float3 localNormal=input.normal;
    float3 deformed=damagePosition(input.position,localNormal);
    result.world=mul(model,float4(deformed,1)).xyz;
    if (car.z>0 && car.w>0) {
        float3 hub=mul(model,float4(0,0,0,1)).xyz;
        float3 axle=mul((float3x3)model,float3(1,0,0));
        float3 vertical=normalize(float3(0,1,0)-axle*(axle.y/max(1e-8,dot(axle,axle))));
        result.world+=vertical*max(0.0,car.w-car.z-dot(result.world-hub,vertical));
    }
    result.normal=mul((float3x3)normalModel,localNormal);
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
    Surface result;
    [branch] if (irradianceCells.w<3u) {
        result=(Surface)0;
        result.clip=mul(viewProjection,mul(model,float4(input.position,1)));
    } else result=worldVertex(input);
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
    // Four paired bilinear comparisons keep bridge and roof edges centred.
    uint shadowWidth,shadowHeight;
    shadowMap.GetDimensions(shadowWidth,shadowHeight);
    float2 texel=rcp(max(float2(shadowWidth,shadowHeight),1.0));
    float2 a=float2(.65,.27)*texel,b=float2(-.27,.65)*texel;
    float visibility=.25*(shadowMap.SampleCmpLevelZero(shadowSampler,uv+a,refDepth)
                         +shadowMap.SampleCmpLevelZero(shadowSampler,uv-a,refDepth)
                         +shadowMap.SampleCmpLevelZero(shadowSampler,uv+b,refDepth)
                         +shadowMap.SampleCmpLevelZero(shadowSampler,uv-b,refDepth));
    return lerp(visibility,1.0,smoothstep(.84,1.0,edge));
}
float3 skyRadiance(float3 direction) {
    float horizon=saturate(direction.y*.75+.38);
    float3 upper=sky.rgb*lerp(.64,1.25,horizon);
    float3 horizonTint=lerp(ground.rgb,sky.rgb,smoothstep(-.30,.26,direction.y));
    return lerp(horizonTint,upper,smoothstep(-.18,.52,direction.y)) +
        horizonRadiance(direction,horizonDirection.xyz,horizonLight.rgb);
}
float3 lightResponse(float3 base,float3 normal,float3 coatNormal,float3 towardEye,float3 towardLight,float3 highlight,
                     float rough,float metal,float coat,float coatRough,float pavementPool) {
    float wrap=finish.w;
    float diffuse=saturate((dot(normal,towardLight)+wrap)/(1.0+wrap));
    float3 halfway=safeNormalize(towardEye+highlight,normal);
    float gloss=pow(saturate(dot(normal,halfway)),lerp(104.0,3.0,rough));
    float3 f0=lerp(float3(.04,.04,.04),base,metal);
    [branch] if (pavementPool>=0.0) {
        float fresnel=coat*pavementFresnel(dot(halfway,towardEye),pavementPool);
        float through=1.0-fresnel;
        float top=fresnel*pavementSpecular(coatNormal,towardEye,highlight,halfway,coatRough*coatRough,pavementPool);
        return (base*(1.0-metal)*.76+f0*gloss*lerp(2.2,.3,rough)*through)*(through*diffuse)+top;
    }
    float fresnel=coat*(.04+.96*pow(1.0-saturate(dot(halfway,towardEye)),5.0));
    float lobe=pow(saturate(dot(coatNormal,halfway)),lerp(340.0,7.0,coatRough));
    return diffuse*((base*(1.0-metal)*.76+f0*gloss*lerp(2.2,.3,rough))*(1.0-fresnel)+
        fresnel*lobe*lerp(9.0,1.3,coatRough));
}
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

float panelWear(bool brittle, float3 localPoint, inout float4 base, inout float rough, inout float metal) {
    [branch] if ((uint)car.x == 0) return 0.0;
    float3 dx = ddx(localPoint), dy = ddy(localPoint);
    float3 plane=cross(dx,dy);
    float plane2=dot(plane,plane);
    plane*=rsqrt(max(plane2,1e-30));
    float4 wear = 0.0;
    float cracks = 0.0;
    [loop] for (uint i = 0; i < (uint)car.x; ++i) {
        DamageMark mark = damageMarks[i];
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
        float3 travel=mark.travelCrumple.xyz;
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
            if(brittle)
                cracks=max(cracks,fracturedGlass(p,contact,seed,length(dx)+length(dy)));
            else
                wear=max(wear,float4(.84,.55,.44,.17)*contact);
        } else {
            float halfWidth=min(.013+.034*impact.w,sphere.w*.48);
            if(abs(p.y)>=halfWidth) continue;
            coverage*=1.-smoothstep(.28,1.,abs(p.y)/halfWidth);
            float4 cut=paintLayers(p,sphere.w,impact.w,coverage,seed,footprint);
            if(brittle) cracks=max(cracks,cut.z*.65);
            else wear=max(wear,cut);
        }
    }
    if (brittle) {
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

float4 scenePs(Surface input,bool front : SV_IsFrontFace) : SV_Target {
    [branch] if (irradianceCells.w<3u) return float4(emission.rgb,1);
    [branch] if (irradianceCells.w==3u) return float4(.5+.5*safeNormalize(input.normal,float3(0,1,0)),1);
    if (features.x==4.0) return float4(0,0,0,saturate(input.color.a));
    if (car.y>0.5) {
        // Spark UVs occupy U=[2,3] inside the existing additive mesh.
        if (input.uv.x>1.5) {
            float2 streak=(input.uv-float2(2.0,0.0))*2.0-1.0;
            float2 pixel=fwidth(streak);
            return float4(input.color.rgb,input.color.a*sparkProfile(streak.y,streak.x,pixel.y,pixel.x));
        }
        float radius=length(input.uv*2.0-1.0);
        float coverage=1.0-smoothstep(car.y>1.5?.03:.24,.99,radius);
        return float4(input.color.rgb,input.color.a*coverage*coverage);
    }
    float3 geometric=safeNormalize(input.normal,float3(0,1,0));
    if (!front) geometric=-geometric;
    float3 normal=geometric;
    float2 uv=coordinates(input,normal);
    float wetFootprint=max(length(ddx(input.world)),length(ddy(input.world)))*viewport.w;
    float retained=0.0,depression=-1.0;
    [branch] if (options.w>1.5) {
        PavingField paving=pavingField(input.world,input.uv.x,input.uv.y,options.w<2.5,wetFootprint);
        uv=options.w<2.5?float2(paving.u,paving.v)*options.x:input.uv;
        input.color.rgb*=paving.tone;
        retained=paving.retention;
        depression=paving.depression;
    }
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
    orm.a=saturate(orm.a+retained);
    float dryRough=finish.x*saturate(orm.g-.22*retained);
    float metal=saturate(finish.y*orm.b);
    float resin=optics.x,resinRough=optics.y;
    if (refinish.w>0.0)
        refinishSurface(refinish.xyz,refinish.w,dot(normal,view),input.color.a,color,dryRough,metal,resin,resinRough);
    float drainage=lerp(.74,1.0,smoothstep(.45,.96,abs(geometric.y)));
    if (weather.x>.5 && features.x<.5) {
        orm.a = pavementRetention(orm.a, input.color.a);
        dryRough = clamp(dryRough * (1.0 - 0.115 * smoothstep(0.71,0.95,input.color.a) *
            (1.0-smoothstep(0.975,1.0,input.color.a))), 0.06, 1.0);
        base.a = 1.0;
    }
    float wet=saturate(finish.z*lerp(1.0,orm.a*drainage,optics.z));
    WaterFilm film={0.0,wet*.20,max(resin,wet*.68),resinRough};
    bool pavedFilm=weather.x>.5 && finish.z>.001;
    bool detailedFilm=pavedFilm && weather.x>1.5;
    [branch] if (detailedFilm)
        film=detailedPavement(input.world,finish.z,orm.a,geometric.y,horizonLight.w,resin,resinRough,wetFootprint,sun.y,depression);
    else if (pavedFilm) film=layeredWater(input.world,finish.z,orm.a,geometric.y,horizonLight.w,resin,resinRough,depression);
    float pavementPool=detailedFilm?film.pooling:-1.0;
    float coat=film.coat;
    float coatRough=sqrt(saturate(film.roughness*film.roughness+variance*(.32-.22*film.pooling)));
    float leveling=pavedFilm?max(wet*.46,film.pooling*.91):max(resin*.60,wet*.66);
    if (detailedFilm) leveling=pavementLeveling(wet,film.pooling);
    float3 coatNormal=safeNormalize(lerp(normal,geometric,leveling),normal);
    if (pavedFilm) {
        float impact=film.pooling*horizonLight.w;
        float3 tilt=rainFilmSlope(input.world,eye.w,wetFootprint,impact);
        if (detailedFilm) tilt=.53*tilt+pavementSlope(input.world,eye.w,wetFootprint,impact);
        coatNormal=safeNormalize(coatNormal-tilt,coatNormal);
    }
    float rough=sqrt(saturate(pow(clamp(dryRough*(1.0-.47*wet),.095,1.0),2.0)+variance));
    color*=1.0-film.darkening;
    float4 damagedBase=float4(color,base.a);
    coat*=1.0-.91*panelWear(car.y<-.5,input.local,damagedBase,rough,metal);
    color=damagedBase.rgb;
    base.a=damagedBase.a;
    [branch] if (irradianceCells.w==4u)
        return float4(color*orm.r*(.82+.12*rough+.06*metal)+.035*(normal*.5+.5)+.01*coat,1);
    float pane=max(0.0,weather.y-.04)*orm.a*(1.0-metal);
    color=layeredPigment(color,metal,min(resin,coat),rough,dot(normal,view))*(1.0-pane);
    float skySide=dot(normal.xz,sun.xz)*saturate(sun.w);
    float3 ambient=lerp(ground.rgb,sky.rgb,saturate(normal.y*.5+.5+.135*skySide))*sky.a;
    if (irradianceOrigin.w>0.0) {
        float3 cell=(input.world+normal*2.0-irradianceOrigin.xyz)*irradianceInvSpacing.xyz;
        float cover=overheadCover(irradianceGrid,linearClamp,input.world,irradianceOrigin.xyz,
            irradianceInvSpacing,irradianceCells.xyz);
        ambient*=1.0-cover*.64;
        ambient+=sampleIrradianceAtlas(irradianceGrid,linearClamp,cell,irradianceCells.xyz,irradianceInvSpacing.w)*
            (1.0-cover*.22)*
            (irradianceOrigin.w*(.74+.26*saturate(1.0-normal.y)));
    }
    float3 lit=color*ambient*orm.r*(1.0-metal);
    float nDotSun=dot(normal,sun.xyz);
    if (sun.w>0 && (nDotSun+finish.w>0 || scatterTint.a>0)) {
        float glint=solarGlint(normal,coatNormal,view,sun.xyz,rough*rough,metal,
            coat,coatRough*coatRough,pane,starBasisZ.w);
        float3 response=lightResponse(color,normal,coatNormal,view,sun.xyz,sun.xyz,rough,metal,coat,coatRough,pavementPool)+glint;
        if (scatterTint.a>0) {
            float path=.0032/(max(.0005,weather.w)*max(.28,abs(nDotSun)));
            float wrap=saturate((nDotSun+.35)/1.35)-saturate(nDotSun);
            float back=saturate(.2-nDotSun)*(.48+.52*smoothstep(.02,.92,dot(-sun.xyz,view)));
            response+=scatterTint.rgb*scatterTint.a*color*(1.0-metal)*.31831*
                (wrap+back*exp(-path/float3(1.6,.9,.55)));
        }
        if (movement.z==1.0)
            response+=shallowCaustic(input.world,view,sun.xyz,eye.w,wetFootprint,movement.w);
        lit+=response*sunColor.rgb*sun.w*shadow(input,geometric,saturate(dot(geometric,sun.xyz)));
    }
    if (lightGrid.x!=0u) {
        uint2 coordinate=min((uint2)input.clip.xy/lightGrid.z,lightGrid.xy-1u);
        uint slice=min((uint)log2(max(1.0,input.viewDepth)),lightGrid.w-1u);
        uint2 range=tileRanges[(slice*lightGrid.y+coordinate.y)*lightGrid.x+coordinate.x];
        float3 local=0;
        [loop] for (uint index=0;index<range.y;++index) {
            Lamp lamp=lamps[tileLights[range.x+index]];
            int shape=(int)lamp.shape.y;
            float3 centerRay=receiverToLight(shape,lamp.positionRadius.xyz-input.world,lamp.directionCone.xyz);
            float3 delta=centerRay;
            float correction=1.0;
            [branch] if (isRibbonLight(shape))
                delta=ribbonReceiverVector(shape,centerRay,lamp.directionCone.xyz,lamp.emitter.xyz,lamp.emitterCross.xyz,correction);
            float square=dot(delta,delta);
            float extent=lamp.positionRadius.w;
            if ((extent>0 && square>=extent*extent) || square<=0.0) continue;
            float3 ray=delta*rsqrt(square);
            float weight;
            if ((shape&32)!=0) weight=correction*punctualAttenuation(shape,square,extent);
            else {
                float radialRatio=square/(extent*extent);
                int pattern=(shape>>2)&3;
                if (pattern==1 || pattern==2) radialRatio*=radialRatio;
                float fade=saturate(1.0-radialRatio);
                weight=fade*fade/max(lamp.shape.w*lamp.shape.w,square);
                if (lamp.shape.z<.5) weight=fade*fade;
            }
            weight*=lightAngularWeight((int)lamp.shape.y,-ray,lamp.directionCone.xyz,lamp.shape.x,lamp.directionCone.w,square,extent);
            if (weight<=0.0) continue;
            float3 highlight=ray;
            [branch] if ((shape&2)!=0) {
                float3 mirror=reflect(-view,detailedFilm?coatNormal:normal);
                float3 source=emitterHighlight(centerRay,mirror,lamp.emitter.xyz,lamp.emitterCross.xyz);
                float3 towardsMirror=mirror*max(0.0,dot(source,mirror))-source;
                highlight=safeNormalize(source+towardsMirror*min(1.0,lamp.shape.w/max(length(towardsMirror),.001)),ray);
            }
            local+=lamp.colorIntensity.rgb*(lamp.colorIntensity.w*weight)*
                lightResponse(color,normal,coatNormal,view,ray,highlight,rough,metal,coat,coatRough,pavementPool);
        }
        lit+=local/(1.0+max(max(local.r,local.g),local.b)*.075);
    }
    float grazing=pow(1.0-saturate(dot(normal,view)),5.0);
    float3 f0=lerp(float3(.04,.04,.04),color,metal)+pane;
    float coatF=coat*(detailedFilm?pavementFresnel(dot(coatNormal,view),pavementPool):.04+.96*grazing);
    float environmentResponse=detailedFilm?pavementReflection(finish.z,film.pooling):1.0;
    // Occlude indirect reflections inside cavities without suppressing
    // direct lamps or emissive trim. Smooth wet coats bridge small pores.
    float cavity=saturate(orm.r);
    float specularAO=saturate(pow(max(.0001,saturate(dot(normal,view))+cavity),
                                  exp2(-16.0*rough-1.0))-1.0+cavity);
    environmentResponse*=lerp(specularAO,1.0,saturate(coat*(1.0-coatRough)));
    // A sky reflection is the fallback where scene ray tracing is unavailable.
    float3 reflectedBase=normal,reflectedCoat=coatNormal;
    if (movement.z==1.0) {
        float flatten=.25+.60*smoothstep(.015,.15,wetFootprint);
        reflectedBase=safeNormalize(lerp(normal,float3(0,1,0),flatten),normal);
        reflectedCoat=safeNormalize(lerp(coatNormal,float3(0,1,0),flatten),coatNormal);
    }
    lit+=skyRadiance(reflect(-view,reflectedBase))*(f0+(1.0-f0)*grazing)*(1.0-.70*rough)*(1.0-coatF)*environmentResponse;
    lit+=skyRadiance(reflect(-view,reflectedCoat))*coatF*(1.0-.55*coatRough)*environmentResponse;
    lit+=ambient*skyRim(dot(normal,view),metal,resin,rough)*orm.r;
    float3 emitted=emission.rgb*(1.0-pane);
    if (emission.w>=0.0 && any(emitted>0)) {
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
        emitted*=displayTransmission(dot(geometric,view),emission.w>0.5?1.0:0.0);
    }
    if (weather.z>.5) {
    float3 inkBase=color;
    float inkKey=dot(lit,float3(.2126,.7152,.0722))/max(.05,dot(inkBase,float3(.2126,.7152,.0722)))+0.0;
    float inkFace=abs(dot(normal,view));
    float band=.22+.40*smoothstep(.22,.27,inkKey)+.49*smoothstep(.66,.73,inkKey)+.22*smoothstep(1.34,1.42,inkKey);
    float contour=smoothstep(.175,.275,inkFace);
    float3 tintBand=lerp(float3(.56,.59,.85),float3(1.13,1.01,.92),smoothstep(.20,.75,inkKey));
    lit=inkBase*tintBand*band*(.065+.935*contour)+float3(.014,.02,.055)*(1.-contour);
}
    lit+=emitted;
    [branch] if (irradianceCells.w<6u) return float4(min(lit,128.0),1);
    float fogDistance=max(0.0,distance-18.0);
    // Integrate height density along the visible path after the near
    // exclusion. Below sea level use constant density, including tunnels.
    float startHeight=lerp(input.world.y,eye.y,fogDistance/max(.001,distance));
    float low=min(startHeight,input.world.y)*depthRange.w;
    float high=max(startHeight,input.world.y)*depthRange.w;
    float span=high-low;
    float groundSpan=min(span,max(0.0,-low));
    float airColumn=exp(-max(0.0,low))-exp(-max(0.0,high));
    float meanDensity=span<.005?exp(-max(0.0,.5*(low+high))):(groundSpan+airColumn)/max(.005,span);
    float fogAlpha=1.0-exp(-fogDistance*fog.w*meanDensity);
    lit=lerp(lit,fog.rgb,saturate(fogAlpha));
    float opacity=features.x>1.5?saturate(base.a+grazing*optics.w):1.0;
    return float4(min(lit,128.0),opacity);
}

struct Screen {
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation float3 solarLens : TEXCOORD1;
};
Screen screenVs(uint id : SV_VertexID) {
    Screen result;
    result.uv=float2((id<<1u)&2u,id&2u);
    result.clip=float4(result.uv*float2(2,-2)+float2(-1,1),0,1);
    result.solarLens=0.0;
    return result;
}
float solarTap(int2 pixel) {
    // VS t4 is the reversed scene depth during resolve. Compare before
    // filtering so a bright foreground surface can never serve as the sun.
    int3 texel=int3(clamp(pixel,int2(0,0),int2(viewport.xy)-1),0);
    if (shadowMap.Load(texel)>0.0) return 0.0;
    float3 light=hdrImage.Load(texel).rgb;
    return smoothstep(1.4,7.5,max(light.r,max(light.g,light.b)));
}
Screen resolveVs(uint id : SV_VertexID) {
    Screen result=screenVs(id);
    float4 projected=mul(viewProjection,float4(sun.xyz,0));
    if (projected.w<=.1) return result;
    float2 center=.5+projected.xy*float2(.5,-.5)/projected.w;
    float2 edge=min(center,1.0-center);
    float fade=smoothstep(0.0,.045,min(edge.x,edge.y))*saturate(sun.w*2.0)*saturate(sun.y*50.0);
    if (fade<=0.0) return result;
    // Integrate the disc in source pixels once per fullscreen vertex. HDR
    // radiance fades the effect as weather moves in front of the sun.
    float radius=.5*viewport.y*length(viewProjection[1].xyz)*min(.00465,starBasisZ.w)/projected.w;
    float visibility=0.0;
    [loop] for (int y=-1;y<=1;++y) {
        [loop] for (int x=-1;x<=1;++x) {
            float2 tap=center*viewport.xy-.5+float2(x,y)*(.61*radius);
            int2 p=int2(floor(tap));
            float2 f=frac(tap);
            float top=lerp(solarTap(p),solarTap(p+int2(1,0)),f.x);
            float bottom=lerp(solarTap(p+int2(0,1)),solarTap(p+int2(1,1)),f.x);
            visibility+=lerp(top,bottom,f.y);
        }
    }
    result.solarLens=float3(center,fade*smoothstep(0.0,.86,visibility/9.0));
    return result;
}
float4 skyPs(Screen input) : SV_Target {
    float4 worldPoint=mul(inverseViewProjection,float4(input.uv*float2(2,-2)+float2(-1,1),.01,1));
    float3 direction=safeNormalize(worldPoint.xyz/worldPoint.w-eye.xyz,float3(0,0,1));
    float pixelAngle=max(.00001,.5*(length(ddx(direction))+length(ddy(direction))));
    float3 glow=horizonRadiance(direction,horizonDirection.xyz,horizonLight.rgb);
    float3 color;
    if (atmosphere.x>.5)
        color=skyScattering(direction,sun.xyz,sky.rgb,starBasisX.w,atmosphere.z)+glow;
    else if (celestialOptions.y>.5)
        color=sky.rgb*lerp(.077,.4,smoothstep(-.2,.12,sun.y))+glow;
    else color=skyRadiance(direction);
    color+=solarRadiance(direction,sun.xyz,sunColor.rgb*sun.w,starBasisZ.w,pixelAngle,atmosphere.z);
    if (atmosphere.w>0.0) {
        float3 starRay=safeNormalize(float3(dot(direction,starBasisX.xyz),dot(direction,starBasisY.xyz),
            dot(direction,starBasisZ.xyz)),direction);
        color+=stellarRadiance(starRay,pixelAngle,uint(celestialOptions.z))
            *atmosphere.w*smoothstep(.035,.31,direction.y);
    }
    color=lunarRadiance(color,direction,sun.xyz,moonDirectionRadius.xyz,moonDirectionRadius.w,
        celestialOptions.x,pixelAngle);
    if (atmosphere.x>.5)
        color=skyClouds(color,direction,sun.xyz,sunColor.rgb,glow,moonDirectionRadius.xyz,celestialOptions.x,
            eye,cloudLayer,atmosphere.z,celestialOptions.w,starBasisY.w,pixelAngle);
    return float4(max(color,0.0),1);
}
float3 toneMap(float3 value) {
    [branch] if (irradianceCells.w<8u) return value;
    return sceneToDisplay(value,(int)tone.y,tone.x,style.y,style.x,speedOptions.z,daylightGrade.xyz,daylightGrade.w);
}
float luma(float3 c) { return dot(c,float3(.299,.587,.114)); }
float3 radiance(float2 uv) { return hdrImage.SampleLevel(linearClamp,uv,0).rgb; }
float edgeLuma(float3 radianceValue) {
    [branch] if (irradianceCells.w<8u) return luma(radianceValue);
    float linearValue=max(0.0, dot(radianceValue,float3(.2126,.7152,.0722))*tone.x);
    return sqrt(displayContrast(displayTone(linearValue,(int)tone.y),style.y));
}
float3 lensGlare(float2 uv,float3 lens) {
    float2 scale=float2(sourceSize.z/sourceSize.w,1.0);
    float2 axis=(lens.xy-.5)*scale;
    float2 p=(uv-.5)*scale;
    float2 d=p-axis;
    float r2=dot(d,d);
    float veil=3.8/(1.0+2250.0*r2)+.58/(1.0+84.0*r2);
    float streak=1.6/(1.0+62.0*d.x*d.x+32000.0*d.y*d.y);
    float2 ghost=p+.57*axis;
    float disc=(1.0-smoothstep(.00009,.00055,dot(ghost,ghost)))*smoothstep(.004,.061,dot(axis,axis));
    return sunColor.rgb*(veil+streak+float3(.085,.26,.24)*disc)*(lens.z*tone.w/(.5+.5*tone.x));
}
float lensDepth(float2 uv) {
    int2 p=clamp(int2(uv*sourceSize.zw),int2(0,0),int2(sourceSize.zw)-1);
    return reverseDepth.y/max(.0000001,shadowMap.Load(int3(p,0))+reverseDepth.x);
}
float3 resolveFocus(float2 uv,float3 center) {
    [branch] if (resolveLens.z<=.58) return center;
    float metres=lensDepth(uv);
    float radius=abs(1.0-resolveLens.x/max(.08,metres))*resolveLens.y;
    radius=min(resolveLens.z,max(radius,resolveLens.w*smoothstep(95.0,410.0,metres)));
    [branch] if (radius<=.58) return center;
    const float2 disk[4]={float2(.72,.31),float2(-.31,.72),float2(-.72,-.31),float2(.31,-.72)};
    float3 sum=center;
    float count=1.0;
    [unroll] for (int i=0;i<4;++i) {
        float2 at=saturate(uv+disk[i]*radius*sourceSize.xy);
        float gap=abs(lensDepth(at)-metres)/max(.08,metres);
        float w=1.0-smoothstep(.04,.18,gap);
        sum+=radiance(at)*w;
        count+=w;
    }
    return lerp(center,sum/count,smoothstep(.58,1.05,radius));
}
float3 displaySample(float2 uv,float3 center,float3 lens) {
    float3 result=toneMap(center+lens);
    if (style.z>.5) {
        float nw=edgeLuma(radiance(uv+sourceSize.xy*float2(-1,-1))+lens);
        float ne=edgeLuma(radiance(uv+sourceSize.xy*float2(1,-1))+lens);
        float sw=edgeLuma(radiance(uv+sourceSize.xy*float2(-1,1))+lens);
        float se=edgeLuma(radiance(uv+sourceSize.xy*float2(1,1))+lens);
        float centerEdge=edgeLuma(center+lens);
        float low=min(centerEdge,min(min(nw,ne),min(sw,se)));
        float high=max(centerEdge,max(max(nw,ne),max(sw,se)));
        float threshold=max(.024,high*.105);
        float edgeWeight=smoothstep(.70*threshold,1.35*threshold,high-low);
        if (edgeWeight>0.0) {
            float2 direction=float2(sw+se-nw-ne,nw+sw-ne-se);
            float rate=rcp(min(abs(direction.x),abs(direction.y))+(nw+ne+sw+se)*.03125+.008);
            direction=clamp(direction*rate,-6.0,6.0)*sourceSize.xy;
            float3 inner=(toneMap(radiance(uv-direction/6.0)+lens)+toneMap(radiance(uv+direction/6.0)+lens))*.5;
            float3 outer=inner*.5+(toneMap(radiance(uv-direction*.5)+lens)+toneMap(radiance(uv+direction*.5)+lens))*.25;
            float l=luma(outer);
            result=lerp(result,l<low || l>high?inner:outer,edgeWeight);
        }
    }
    return result;
}
float4 resolvePs(Screen input) : SV_Target {
    float2 uv=input.uv;
    [branch] if (irradianceCells.w<8u) {
        float3 raw=radiance(uv);
        [branch] if (irradianceCells.w==7u && style.z>.5)
            raw=displaySample(uv,raw,float3(0,0,0));
        return float4(raw,1);
    }
    float3 center=resolveFocus(uv,radiance(uv));
    // The compatibility path has no separate spatial upscaler. Cover
    // discontinuous seams in this pass only when magnifying the scene.
    float scale=abs(ddx(uv.x))*sourceSize.z;
    [branch] if (style.z<.5 && scale<.999 && resolveLens.z<=0.0) {
        float3 l=radiance(uv-float2(sourceSize.x,0)),r=radiance(uv+float2(sourceSize.x,0));
        float3 t=radiance(uv-float2(0,sourceSize.y)),b=radiance(uv+float2(0,sourceSize.y));
        float3 average=(l+r+t+b)*.25;
        float lo=min(luma(center),min(min(luma(l),luma(r)),min(luma(b),luma(t))));
        float hi=max(luma(center),max(max(luma(l),luma(r)),max(luma(b),luma(t))));
        float span=(hi-lo)*tone.x;
        float y=max(0.0,luma(center)*tone.x),a=max(0.0,luma(average)*tone.x);
        float edge=smoothstep(.12,.62,span/max(.10,a));
        float2 slope=abs(float2(luma(l-r),luma(t-b)))*tone.x;
        float diagonal=min(slope.x,slope.y)/(.02+max(slope.x,slope.y));
        float impulse=smoothstep(.50*span,.94*span+.001,abs(y-a));
        float weight=edge*max(.52*min(1.,1.6*diagonal),.48*impulse);
        // Bound energy transfer from HDR lamps before applying the tone curve.
        center=lerp(center,average,weight*(1.+y)/(1.+lerp(a,y,weight)));
    }
    float2 radial=uv-.5;
    float2 p=radial*float2(2.0,1.72);
    float edge=smoothstep(.06,1.06,dot(p,p));
    bool protect=protectedSubject.z>0 && protectedSubject.w>0;
    float2 invRadius=rcp(max(protectedSubject.zw,.01));
    float ground=smoothstep(.04,.44,radial.y);
    float closeRange=0.0;
    [branch] if (speedOptions.x>.001)
        closeRange=1.0-smoothstep(12.0,40.0,lensDepth(uv));
    float amount=speedOptions.x*closeRange*saturate(edge+.63*ground);
    if (protect) amount*=smoothstep(1.0,1.24,length((uv-protectedSubject.xy)*invRadius));
    [branch] if (amount>.001) {
        // This backend has no motion vectors. Trace towards the focus
        // inside the display resolve and reject taps on the bodywork.
        float2 span=radial*((.136+.092*ground)*amount);
        float3 sum=center;
        float weight=1.0;
        [unroll] for (int i=1;i<=8;++i) {
            float t=(float(i)-.28)/8.0;
            float2 tap=uv-span*t;
            float2 q=(tap-protectedSubject.xy)*invRadius;
            float w=(1.0-smoothstep(12.0,40.0,lensDepth(tap)))*(1.0-.65*t)*(protect?smoothstep(1.0,1.54,dot(q,q)):1.0);
            float3 sampleLight=radiance(tap);
            w*=1.0+.64*smoothstep(.70,2.50,max(sampleLight.r,max(sampleLight.g,sampleLight.b)));
            sum+=sampleLight*w;
            weight+=w;
        }
        center=lerp(center,sum/weight,smoothstep(.0,.28,amount));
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
    // Apply the same low-frequency optical contribution to FXAA neighbours.
    float3 lens=0.0;
    [branch] if (input.solarLens.z>0.0) lens=lensGlare(uv,input.solarLens);
    float3 result=displaySample(uv,center,lens);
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
