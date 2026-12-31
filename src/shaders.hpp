#pragma once
#include <string>
#include "procedural_shader.hpp"
#include "lighting_shaders.hpp"
#include "virtual_texture_shader.hpp"
#include "refraction_shader.hpp"
#include "fog_shader.hpp"
namespace rf::gfx::shader {
inline const char *vertexWater = R"GLSL(
uniform int waterMotion;
uniform float waveStrength,waveStep;
uniform vec3 eye;
vec3 wave(vec2 p,float time,vec2 direction,float wavelength,float amplitude) {
    float k=6.2831853/wavelength;
    float phase=dot(p,direction)*k-mod(time*sqrt(9.81*k),6.2831853);
    return vec3(amplitude*sin(phase),direction*(amplitude*k*cos(phase)));
}
vec3 wavesAt(vec3 point,float time) {
    vec3 offset=point-eye;
    float limit=waterMotion==1?220.:88.;
    float squared=dot(offset,offset);
    if (squared>=limit*limit) return vec3(0);
    float fade=1.-smoothstep(.58*limit*limit,limit*limit,squared);
    vec3 waves=waterMotion==1?
        wave(point.xz,time,vec2(.68,.733),20.3,.073)+
        wave(point.xz,time,vec2(-.21,.977),12.14,.037)+
        wave(point.xz,time,vec2(.91,.415),7.4,.017):
        wave(point.xz,time,vec2(.83,.558),.92,.0017)+
        wave(point.xz,time,vec2(-.51,.86),.451,.0011)+
        wave(point.xz,time,vec2(.3,.954),.257,.0009);
    return waves*(waveStrength*fade);
}
vec2 waterUv(float time) {
    float drift=mod(time,29.)*(6.2831853/29.);
    return vec2(.072*sin(drift),.054*cos(drift));
}
)GLSL";
inline const char *vertexTire = R"GLSL(
// Smoothly join the lower shoulder to the contact plane without squashing the crown.
void tireContact(inout vec4 point,mat4 basis,float radius,float compression,
                 out vec3 contactUp,out float stretch) {
    contactUp=vec3(0,1,0);
    stretch=1.;
    if (compression<=0.) return;
    vec3 axle=basis[0].xyz;
    vec3 up=contactUp-axle*(axle.y/max(dot(axle,axle),1e-8));
    float squared=dot(up,up);
    if (squared<1e-5) return;
    contactUp=up*inversesqrt(squared);
    float penetration=compression-radius-dot(point.xyz-basis[3].xyz,contactUp);
    float shoulder=max(.001,compression*.44);
    float blend=clamp(.5+.5*penetration/shoulder,0.,1.);
    float lift=blend*blend*shoulder+max(0.,penetration-shoulder);
    point.xyz+=contactUp*lift;
    stretch=max(.035,1.-blend);
}
)GLSL";
inline const char* vertexPanelMarks=R"GLSL(
uniform samplerBuffer panelMarks;
// The return vector holds the weight gradient and the displacement weight.
vec4 panelBend(vec3 relative,float radius,vec3 displacement,vec4 travel,float narrow) {
    float inverseRadiusSquared=1./max(1e-12,radius*radius);
    float depthSquared=dot(displacement,displacement);
    vec3 narrowGradient=relative*(-4.*narrow*inverseRadiusSquared);
    vec4 local=vec4(narrowGradient,narrow*narrow);
    if (travel.w<=0. || depthSquared<1e-10) return local;

    vec3 inward=displacement*inversesqrt(depthSquared);
    vec3 tangent=travel.xyz-inward*dot(travel.xyz,inward);
    float tangentSquared=dot(tangent,tangent);
    if (tangentSquared<1e-6) return local;
    tangent*=inversesqrt(tangentSquared);
    vec3 across=cross(inward,tangent);
    float span=dot(relative,across);
    // A pressure ridge bows along the loaded panel. Material folds
    // either side of the ridge. The gradient also bends the specular
    // normal, including on adjacent draws with duplicated seam vertices.
    float along=dot(relative,tangent);
    vec3 metric=relative-.51*along*tangent-.30*span*across-.40*dot(relative,inward)*inward;
    float broad=max(0.,1.-dot(relative,metric)*inverseRadiusSquared);
    float stripe=(span+.12*along*along/radius)/(.44*radius);
    float crease=max(0.,1.-stripe*stripe);
    float shoulder=(stripe*stripe-1.10)*1.12;
    float fold=max(0.,1.-shoulder*shoulder);
    float ridge=.84+.44*crease*crease-.18*fold*fold;
    float slope=stripe*(-1.76*crease+1.6128*fold*shoulder);
    vec3 creaseGradient=(across+tangent*(.24*along/radius))*(slope/(.44*radius));
    vec3 broadGradient=metric*(-4.*broad*inverseRadiusSquared);
    return mix(local,vec4(broadGradient*ridge+creaseGradient*broad*broad,broad*broad*ridge),travel.w);
}
vec3 damagedPanel(vec3 point,int first,inout vec3 normal) {
    vec3 result=point;
    mat3 jacobian=mat3(1.);
    int count=int(texelFetch(panelMarks,first).x);
    for(int i=0;i<count;++i) {
        int index=first+1+3*i;
        vec4 sphere=texelFetch(panelMarks,index);
        vec3 relative=point-sphere.xyz;
        float rangeSquared=dot(relative,relative)/max(1e-12,sphere.w*sphere.w);
        // A conservative early out for the broad field.
        if(rangeSquared>=2.9) continue;
        float narrow=max(0.,1.-rangeSquared);
        vec4 impact=texelFetch(panelMarks,index+1);
        vec4 travel=texelFetch(panelMarks,index+2);
        vec4 bend=panelBend(relative,sphere.w,impact.xyz,travel,narrow);
        result+=impact.xyz*bend.w;
        jacobian[0]+=impact.xyz*bend.x;
        jacobian[1]+=impact.xyz*bend.y;
        jacobian[2]+=impact.xyz*bend.z;
    }
    // Refitting to the combined field keeps specular highlights on a buckle
    // consistent across parts and avoids order-dependent normals at overlapping dents.
    vec3 bentNormal=cross(jacobian[1],jacobian[2])*normal.x+
                    cross(jacobian[2],jacobian[0])*normal.y+
                    cross(jacobian[0],jacobian[1])*normal.z;
    if (dot(bentNormal,bentNormal)>1e-10) normal=bentNormal;
    return result;
}
)GLSL";
inline const char* panelScratches=R"GLSL(
uniform samplerBuffer panelMarks;
vec3 wearUnit(vec3 value,vec3 fallback) {
    float squared=dot(value,value);
    return squared>1e-10?value*inversesqrt(squared):fallback;
}
float filteredCut(float distance,float width,float footprint) {
    footprint=max(.0004,footprint);
    return (1.-smoothstep(max(0.,width-.5*footprint),width+.5*footprint,distance))*
        min(1.,2.*width/footprint);
}
// A measured stroke has a leading edge and a feathered exit. Keep the
// middle groove on the sampled path even for a very short contact.
vec4 paintLayers(vec2 p,float radius,float abrasion,float coverage,float seed,float footprint) {
    float run=p.x/max(.001,radius);
    float taper=smoothstep(-1.,-.78,run)*(1.-smoothstep(.45,1.,run));
    float across=p.y+.00115*sin(p.x*39.+seed*6.)+.00055*sin(p.x*94.+seed*13.);
    float pitch=.008+.006*abrasion;
    float lane=floor(across/pitch+.5);
    float grain=fract(abs(lane)*.579+lane*.219+seed*.739);
    float wander=clamp(abs(lane),0.,1.)*(grain-.5)*pitch*.48;
    float gap=abs(across-lane*pitch-wander);
    float width=(.0011+.0016*abrasion)*(.75+.60*grain)*(1.-.28*run);
    // Once several grooves occupy a pixel, keep their mean coverage.
    // A hard sub-pixel test makes the scratches vanish in the chase view.
    float resolved=filteredCut(gap,width,footprint);
    float scratch=mix(resolved,min(1.,2.*width/pitch),smoothstep(.48,1.,footprint/pitch));
    float grainFade=1.-smoothstep(.003,.016,footprint);
    float grainLine=sin(p.x*55.+across*81.+seed*11.);
    float streak=coverage*taper*(.83+.17*grainFade*grainLine);
    float scuff=streak*(.47+.48*scratch);
    float transfer=streak*(.43+.42*scratch)*(.8+.2*grainLine*grainFade);
    float primer=streak*(.18+.82*scratch)*smoothstep(.14,.55,abrasion);
    float substrate=streak*scratch*smoothstep(.42,.85,abrasion)*(.50+.50*grain);
    return vec4(scuff,transfer,primer,substrate);
}
float fracturedGlass(vec2 p,float coverage,float seed,float footprint) {
    float radius=length(p);
    float angle=atan(p.y,p.x+.00001);
    float spokes=abs(sin(angle*6.+.23*sin(angle*11.+seed*6.)))*radius*.166667;
    float spacing=.034+.015*seed;
    float ring=abs(fract((radius+.006*sin(angle*7.))/spacing+seed)-.5)*spacing;
    float branches=filteredCut(ring,.0016,footprint)*(.26+.36*sin(angle*9.+radius*31.));
    return coverage*max(filteredCut(spokes,.0014,footprint),branches);
}
float panelWear(ivec2 damage,vec3 point,inout vec3 base,inout float rough,inout float metal,inout float opacity) {
    if(damage.x<0) return 0.;
    vec3 dx=dFdx(point),dy=dFdy(point);
    vec3 plane=cross(dx,dy);
    float plane2=dot(plane,plane);
    plane*=inversesqrt(max(plane2,1e-30));
    vec4 wear=vec4(0.);
    float cracks=0.;
    int count=int(texelFetch(panelMarks,damage.x).x);
    for(int i=0;i<count;++i) {
        int index=damage.x+1+3*i;
        vec4 sphere=texelFetch(panelMarks,index);
        vec3 delta=point-sphere.xyz;
        vec4 impact=texelFetch(panelMarks,index+1);
        float depth2=dot(impact.xyz,impact.xyz);
        if(impact.w<=.001 || depth2<1e-10 || dot(delta,delta)>sphere.w*sphere.w) continue;
        vec3 inward=impact.xyz*inversesqrt(depth2);
        // Reject perpendicular seams and other layers behind the contacted skin.
        float facing=abs(dot(plane,inward));
        float thickness=abs(dot(delta,inward));
        if(facing<=.32 || thickness>=.048) continue;
        float coverage=impact.w*smoothstep(.32,.68,facing)*(1.-smoothstep(.012,.048,thickness));
        vec3 travel=texelFetch(panelMarks,index+2).xyz;
        vec3 projected=travel-inward*dot(travel,inward);
        if(dot(projected,projected)<1e-6) continue;
        vec3 axis=normalize(projected);
        vec3 across=cross(axis,inward);
        vec2 p=vec2(dot(delta,axis),dot(delta,across));
        float seed=fract(dot(sphere.xyz,vec3(.697,.271,.459))+.324);
        float footprint=abs(dot(dx,across))+abs(dot(dy,across));
        // A crush has a small pressure patch. Only paint-depth grooves
        // carry a sliding track. A secondary buckle has no abrasion.
        if(depth2>1e-6) {
            float patchWidth=min(.136,sphere.w*.20);
            float chipped=sin(p.x*129.+seed*21.)*sin(p.y*165.-seed*3.);
            float contact=coverage*(1.-smoothstep(.15,1.,length(p)/patchWidth+.12*chipped));
            if(damage.y!=0)
                cracks=max(cracks,fracturedGlass(p,contact,seed,length(dx)+length(dy)));
            else
                wear=max(wear,vec4(.84,.55,.44,.17)*contact);
        } else {
            float halfWidth=min(.013+.034*impact.w,sphere.w*.48);
            if(abs(p.y)>=halfWidth) continue;
            coverage*=1.-smoothstep(.28,1.,abs(p.y)/halfWidth);
            vec4 cut=paintLayers(p,sphere.w,impact.w,coverage,seed,footprint);
            if(damage.y!=0) cracks=max(cracks,cut.z*.65);
            else wear=max(wear,cut);
        }
    }
    if(damage.y!=0) {
        base=mix(base,vec3(.70,.77,.81),min(.87,cracks*1.34));
        rough=mix(rough,.68,cracks);
        opacity+=max(0.,1.-opacity)*cracks*.78;
        return cracks;
    }
    base=mix(base,base*vec3(.50,.54,.58),wear.x);
    base=mix(base,vec3(.068,.063,.056),wear.y*.92);
    base=mix(base,vec3(.45,.44,.41),wear.z*.97);
    base=mix(base,vec3(.71,.74,.78),wear.w*.96);
    rough=mix(rough,.86,max(wear.x*.78,wear.z));
    metal=mix(mix(metal,.05,wear.z*.86),.83,wear.w);
    return clamp(max(wear.x*.82,wear.z+wear.w*.28),0.,1.);
}
)GLSL";
inline constexpr char overlayDepth[]=R"GLSL(
uniform float overlayBias,overlayNear;
uniform vec3 cameraDepthPlane;
vec4 offsetOverlay(vec4 clip){
    if(cameraDepthPlane.z>0.)clip.z=fma(clip.w,cameraDepthPlane.x,cameraDepthPlane.y);
    float bias=clamp(overlayBias,0.,4.);
    // Bound a D24-sized offset by the projected depth of a physical gap.
    float w=max(clip.w,.001);
    clip.z-=bias*min(w*1.1920929e-7,.006*overlayNear/w);
    return clip;
}
)GLSL";
// Only clip-space position, instance transform and depth bias are needed
// for the first two layers. No previous-position or material varyings.
inline const std::string inspectionVertex=std::string(R"GLSL(#version 460 core
layout(location=0) in vec3 position;
layout(location=4) in mat4 model;
uniform mat4 vp;
invariant gl_Position;
)GLSL")+overlayDepth+R"GLSL(
void main(){ gl_Position=offsetOverlay(vp*(model*vec4(position,1.))); }
)GLSL";
inline constexpr char inspectionFlat[]=R"GLSL(#version 460 core
layout(location=0) out vec4 color;
uniform vec3 diagnosticTint;
void main(){ color=vec4(diagnosticTint,1.); }
)GLSL";
inline constexpr char inspectionNormals[]=R"GLSL(#version 460 core
layout(location=0) out vec4 color;
in vec3 N;
void main(){ color=vec4(.5+.5*normalize(N),1.); }
)GLSL";
inline const std::string meshVertex = std::string(R"GLSL(#version 460 core
layout(location=0)in vec3 position;layout(location=1)in vec3 normal;layout(location=2)in vec4 color;layout(location=3)in vec2 uv;
layout(location=4)in mat4 model;layout(location=8)in mat4 previousModel;layout(location=12)in vec4 instanceColor;
layout(location=13)in vec4 normalX;layout(location=14)in vec4 normalY;layout(location=15)in vec4 normalZ;
invariant gl_Position;uniform float windStrength,windTime;uniform int windWeightFromAlpha;uniform vec3 windVector;uniform mat4 vp,previousVP,view,previousView;out vec3 N,P,L;out vec4 tint,currentClip,previousClip;out vec2 texcoord;out vec2 linearDepths;flat out ivec2 panelDamage;
)GLSL") + vertexWater + vertexTire + vertexPanelMarks + overlayDepth + R"GLSL(
void main() {
    vec3 positionLocal=position,localNormal=normal;
    panelDamage=ivec2(-1,0);
    if(normalX.w<0.) {
        panelDamage=ivec2(int(-normalX.w)-1,int(normalY.w>.5));
        positionLocal=damagedPanel(position,panelDamage.x,localNormal);
    }
    vec4 world=model*vec4(positionLocal,1),old=previousModel*vec4(positionLocal,1);
    vec3 surfaceNormal=mat3(normalX.xyz,normalY.xyz,normalZ.xyz)*localNormal;
    if (normalX.w>0. && normalY.w>0.) {
        vec3 up;float stretch;
        tireContact(world,model,normalX.w,normalY.w,up,stretch);
        surfaceNormal=surfaceNormal*stretch+up*(dot(surfaceNormal,up)*(1.-stretch));
    }
    if (normalZ.w>0.) {
        vec3 up;float stretch;
        tireContact(old,previousModel,normalX.w,normalZ.w,up,stretch);
    }
    if (windStrength!=0.) {
        float weight=windWeightFromAlpha!=0?clamp(color.a,0.,1.):uv.y;
        world.xz+=vec2(sin(dot(world.xz,vec2(.37,.21))+windTime*1.9),cos(dot(world.xz,vec2(.19,.28))+windTime*1.3))*windStrength*weight*weight;
        old.xz+=vec2(sin(dot(old.xz,vec2(.37,.21))+(windTime-.01667)*1.9),cos(dot(old.xz,vec2(.19,.28))+(windTime-.01667)*1.3))*windStrength*weight*weight;
    }
    vec4 surfaceColor=color;
    texcoord=uv;
    if (waterMotion!=0 && waveStrength>0.) {
        vec3 water=wavesAt(world.xyz,windTime);
        world.y+=water.x;
        old.y+=wavesAt(old.xyz,windTime-waveStep).x;
        surfaceNormal.xz-=water.yz;
        texcoord+=waterUv(windTime);
        if (waterMotion==1)
            surfaceColor=mix(color,vec4(1.15,1.28,1.33,1),smoothstep(.071,.131,water.x)*.32);
    }
    P=world.xyz;
    L=position;
    N=normalize(surfaceNormal);
    tint=surfaceColor*instanceColor;
    if (windWeightFromAlpha!=0) tint.a=instanceColor.a;
    currentClip=vp*world;
    previousClip=previousVP*old;
    linearDepths=vec2(-(previousView*old).z,-(view*world).z);
    gl_Position=offsetOverlay(currentClip);
}
)GLSL";
// The depth pass applies the same world displacement as the color pass.
inline const std::string shadowVertex = std::string(R"GLSL(#version 460 core
layout(location=0)in vec3 position;layout(location=2)in vec4 color;layout(location=3)in vec2 uv;
layout(location=4)in mat4 model;layout(location=12)in vec4 instanceColor;
layout(location=13)in vec4 normalX;layout(location=14)in vec4 normalY;
invariant gl_Position;uniform mat4 vp;uniform float windStrength,windTime;uniform int windWeightFromAlpha;out vec2 texcoord;out vec4 tint;flat out int instanceIndex;
)GLSL") + vertexWater + vertexTire + vertexPanelMarks + overlayDepth + R"GLSL(
void main() {
    vec3 positionLocal=position,unusedNormal=vec3(0,1,0);
    if(normalX.w<0.) positionLocal=damagedPanel(position,int(-normalX.w)-1,unusedNormal);
    vec4 world=model*vec4(positionLocal,1);
    vec3 up;float stretch;
    if(normalX.w>0.) tireContact(world,model,normalX.w,normalY.w,up,stretch);
    if (windStrength!=0.) {
        float weight=windWeightFromAlpha!=0?clamp(color.a,0.,1.):uv.y;
        world.xz+=vec2(sin(dot(world.xz,vec2(.37,.21))+windTime*1.9),cos(dot(world.xz,vec2(.19,.28))+windTime*1.3))*windStrength*weight*weight;
    }
    texcoord=uv;
    if (waterMotion!=0 && waveStrength>0.) {
        world.y+=wavesAt(world.xyz,windTime).x;
        texcoord+=waterUv(windTime);
    }
    gl_Position=offsetOverlay(vp*world);
    tint=color*instanceColor;
    if (windWeightFromAlpha!=0) tint.a=instanceColor.a;
    instanceIndex=gl_InstanceID;
}
)GLSL";
inline const char *grazingTransmission = R"GLSL(
uniform float grazingOpacity,glassIOR,glassReflectance;
bool thinGlass(int mode){return mode==2&&glassIOR>=1.;}
float thinGlassReflection(vec3 normal,vec3 toEye){
 float cosine=clamp(abs(dot(normal,toEye)),0.,1.);
 float f0=(glassIOR-1.)/(glassIOR+1.);f0=max(f0*f0,glassReflectance);
 return f0+(1.-f0)*pow(1.-cosine,5.);
}
vec3 thinGlassColor(vec3 surface,vec3 reflection,float opacity,float f,out float coverage){
 coverage=f+(1.-f)*opacity;
 return (reflection*f+surface*((1.-f)*opacity))/max(.00001,coverage);
}
float glassAlpha(float alpha,int mode,vec3 normal,vec3 toEye){
 if(mode!=2||grazingOpacity==0.)return alpha;
 float cosine=clamp(abs(dot(normal,toEye)),0.,1.);
 return mix(alpha,1.,grazingOpacity*pow(1.-cosine,2.8));
}
)GLSL";
#define JSD_EMISSION_TEXT(...) #__VA_ARGS__
inline constexpr char emissionFilter[] =
#include "dx12/shaders/emission_filter.inc"
;
#undef JSD_EMISSION_TEXT

inline constexpr char isotropicEmission[] = R"GLSL(
uniform float emissionPresentationScale;
float emissionFootprint(vec3 position, vec3 eye) {
    vec3 delta=position-eye;
    return distantEmissionScale(dot(delta,delta),max(length(dFdx(position)),length(dFdy(position))),
        emissionPresentationScale);
}
vec4 footprintSample(sampler2D image, vec2 uv, vec2 dx, vec2 dy, float footprint) {
    if (footprint<=1.) return textureGrad(image,uv,dx,dy);
    vec2 resolution=vec2(textureSize(image,0));
    vec2 x=dx*resolution, y=dy*resolution;
    float width=footprint*sqrt(max(dot(x,x),dot(y,y)));
    return textureLod(image,uv,log2(max(.001,width)));
}
)GLSL";

inline const std::string minimalFragment = std::string(R"GLSL(#version 460 core
in vec3 N,P;in vec4 tint;in vec2 texcoord;flat in ivec2 panelDamage;
uniform vec3 paintData;uniform float paintFlags;
uniform vec3 eye,sun,sunColor,skyColor,groundColor,emissive;uniform float sunIntensity,ambientIntensity,viewDistance,storm,fogDensity,roughness,metallic,textureScale,alphaCutoff,normalScale;
uniform sampler2D albedoMap,emissiveMap;uniform samplerBuffer lightData;
uniform int textured,hasEmissive,textureProjection,doubleSided,localLightCount;
#ifdef JSD_COMPACT_OPAQUE
layout(early_fragment_tests) in;
const int alphaMode=0;
#else
uniform int alphaMode;
#endif
uniform int celShaded;
uniform int waterMotion;uniform float waveStrength;
uniform float compactClearcoat,wetness,indirectSpecular,clearcoatRoughness,rainIntensity,rainFilmTime;
uniform samplerCube environmentMap;
uniform int iblEnabled;
uniform float iblWeight,environmentRotation;
uniform int surfaceWaterFilm;
uniform int filterDistantEmission;
layout(location=0)out vec4 color;
)GLSL") + surfaceWeather + emissionFilter + isotropicEmission + grazingTransmission + lighting::reflectance + lighting::emitterShape + lighting::lightClusters + lighting::layerFog + R"GLSL(
vec3 safe(vec3 v,vec3 fallback){float d=dot(v,v);return d>1e-12?v*inversesqrt(d):fallback;}
// Reuse the prefiltered panorama already bound by the scene. The sky
// fades out after dusk, leaving the street lights and ground bounce.
vec3 compactReflection(vec3 ray,float rough){
 float sky=smoothstep(-.22,.19,ray.y);
 vec3 value=mix(groundColor*.26,skyColor*(.48+.38*max(0.,ray.y)),sky);
 if(iblEnabled!=0){
  float c=cos(-environmentRotation),s=sin(-environmentRotation);
  vec3 direction=vec3(c*ray.x+s*ray.z,ray.y,-s*ray.x+c*ray.z);
  vec3 panorama=textureLod(environmentMap,direction,clamp(rough*7.,.85,7.)).rgb;
  value=mix(value,panorama,iblWeight);
 }
 return value*ambientIntensity;
}
vec2 mapUV(){vec3 n=abs(N);return textureScale*(textureProjection==0?texcoord:n.y>=n.x&&n.y>=n.z?P.xz:n.x>=n.z?P.zy:P.xy);}
vec3 shade(vec3 base,vec3 n,vec3 v,vec3 l,vec3 highlight,float pr,float pm,float wrap){
 float cosine=dot(n,l);
 vec3 h=safe(v+highlight,n);
 float spec=pow(max(dot(n,h),0.),mix(8.,48.,1.-clamp(pr,0.,1.)));
 return base*mix(.31831,.18,clamp(pm,0.,1.))*wrappedDiffuse(cosine,wrap)+spec*(.025+.12*pm)*max(cosine,0.);
}
)GLSL" + proceduralSurfaceCode + panelScratches + R"GLSL(
void main(){
 if(alphaMode==4){color=vec4(0.,0.,0.,clamp(tint.a,0.,1.));return;}
 vec2 uv=mapUV();
 vec4 base=tint;
 float retained=0.,depression=-1.;
 if(textureProjection>=2){
  PavingField paving=pavingField(P,texcoord.x,texcoord.y,textureProjection==2,max(length(dFdx(P)),length(dFdy(P))));
  uv=vec2(paving.u,paving.v)*textureScale;
  base.rgb*=paving.tone;
  retained=paving.retention;
  depression=paving.depression;
 }
 if(textured!=0)base*=texture(albedoMap,uv);
 if(alphaMode==1&&base.a<alphaCutoff)discard;
 vec3 n=safe(N,vec3(0,1,0));
 if(doubleSided!=0&&!gl_FrontFacing)n=-n;
 float pr=clamp(roughness-.22*retained,.06,1.),pm=metallic;
 float resin=compactClearcoat,coatRough=clearcoatRoughness;
 if(paintFlags>0.)refinishSurface(paintData,paintFlags,dot(n,safe(eye-P,n)),tint.a,base.rgb,pr,pm,resin,coatRough);
 if(surfaceKind!=0)proceduralSurface(base.rgb,n,pr,pm);
 float wear=panelWear(panelDamage,L,base.rgb,pr,pm,base.a);
 base.rgb=physicalReflectance(base.rgb,alphaMode);
 vec3 v=safe(eye-P,n),sunRay=safe(sun,n);
 // The compact pass has no later GI resolve. Use the same hemispherical
 // fill as the forward renderers, including when a physical sun is set.
 float skySide=dot(n.xz,sunRay.xz)*clamp(sunIntensity,0.,1.);
 vec3 hemiLight=mix(groundColor,skyColor,clamp(n.y*.5+.5+.135*skySide,0.,1.))*ambientIntensity;
 float film=0.,coat=resin*(1.-.91*wear);
 if(surfaceWaterFilm!=0 && wetness>.001){
  // Opaque road alpha carries drainage. Keep this pass free of extra
  // material maps by deriving small-scale retention from aggregate color.
  float retention=clamp(.95-2.7*base.g+retained,.24,.98);
  if(alphaMode==0)retention=pavementRetention(retention,tint.a);
  WaterFilm water=layeredWater(P,wetness,retention,n.y,rainIntensity,coat,coatRough,depression);
  film=water.pooling;
  coat=water.coat;
  coatRough=water.roughness;
  base.rgb*=1.-water.darkening;
  pr=mix(pr,.19,.68*film);
  if(rainIntensity>.001) {
   float footprint=max(length(dFdx(P)),length(dFdy(P)));
   n=safe(n-rainFilmSlope(P,rainFilmTime,footprint,film*rainIntensity),n);
  }
 }
 base.rgb=layeredPigment(base.rgb,pm,min(coat,resin),pr,dot(n,v));
 vec3 lit=base.rgb*hemiLight*(1.-.47*pm);
 float waterPixel=max(length(dFdx(P)),length(dFdy(P)));
 if(waterMotion==1 && sunIntensity>0.)
  lit+=shallowCaustic(P,v,sunRay,rainFilmTime,waterPixel,waveStrength)*sunColor*sunIntensity;
 if(sunIntensity>0.)lit+=shade(base.rgb,n,v,sunRay,sunRay,pr,pm,diffuseWrap)*sunColor*sunIntensity;
if(localLightCount>0){
 uvec2 range=clusterLights(1./gl_FragCoord.w);
 vec3 reflected=reflect(-v,n);
 for(uint i=0u;i<range.y;i++){
  int index=int(texelFetch(lightIndices,int(range.x+i)).r)*lightTexels;
  vec4 a=texelFetch(lightData,index);
  vec4 c=texelFetch(lightData,index+2),d=texelFetch(lightData,index+3);
  int shape=int(d.y);
  vec3 centerRay=receiverToLight(shape,a.xyz-P,c.xyz);
  float correction;
  vec3 delta=localLightRay(index,shape,centerRay,c.xyz,correction);
  float dd=dot(delta,delta);
  if((a.w>0. && dd>=a.w*a.w)||dd<=0.||dot(n,delta)<=0.)continue;
  vec3 l=delta/sqrt(dd);
  float angular=lightAngularWeight(shape,-l,c.xyz,d.x,c.w,dd,a.w);
  if(angular<=0.)continue;
  float attenuation;
  if((shape&32)!=0)attenuation=correction*punctualAttenuation(shape,dd,a.w);
  else{
   float q=dd/(a.w*a.w),fall=max(1.-q*q,0.);
   attenuation=fall*fall/(d.z>.5?max(dd,d.w*d.w):dd+1.);
  }
  attenuation*=angular;
  vec4 b=texelFetch(lightData,index+1);
  vec3 highlight=safe(emitterAlongRay(index,d.y,centerRay,reflected),l);
  vec3 response=shade(base.rgb,n,v,l,highlight,pr,pm,0.);
  if(coat>.001){
   // A narrow source across the road and a broader slope distribution
   // along the view give passing light pools a continuous reflection.
   vec3 halfRay=safe(v+highlight,n);
   float nh=clamp(dot(n,halfRay),0.,1.);
   vec3 slope=cross(n,v);
   float lateral=dot(halfRay,slope);
   float spread=.012+.16*coatRough*coatRough;
   float lobe=spread/(spread+max(0.,1.-nh*nh)+2.4*film*lateral*lateral);
   float grazing=1.-clamp(dot(v,halfRay),0.,1.);
   float fresnel=.04+.96*grazing*grazing*grazing*grazing*grazing;
   float visibility=clamp(dot(n,l)*4.,0.,1.);
   response+=coat*lobe*lobe*visibility*fresnel*(.20/spread);
  }
  lit+=response*b.rgb*b.w*attenuation;
 }
}
vec3 e=emissive*surfaceEmission();
if(hasEmissive!=0){
 float footprint=filterDistantEmission!=0?emissionFootprint(P,eye):1.;
 e*=footprintSample(emissiveMap,uv,dFdx(uv),dFdy(uv),footprint).rgb;
 e*=displayTransmission(dot(n,v),filterDistantEmission!=0?1.:0.);
}
lit+=e;
// Single-pass environment response for lacquer, glazing and shallow water.
if(alphaMode<2 && (coat>.001 || pm>.12)){
 vec3 ray=reflect(-v,n);
 float f=1.-clamp(dot(n,v),0.,1.);
 float fresnel=.04+.96*f*f*f*f*f;
 float gloss=1.-clamp(pr,0.,1.);
 float metal=pm*gloss*gloss;
 vec3 hemi=compactReflection(ray,mix(pr,coatRough,coat));
 float weight=clamp((coat*indirectSpecular)*fresnel+metal*(.18+.48*fresnel),0.,.83);
 float rim=skyRim(dot(n,v),pm,resin,pr)*clamp(indirectSpecular,0.,1.);
 lit=mix(lit,hemi,weight+(1.-weight)*rim);
}
if(celShaded!=0){
    vec3 inkBase=base.rgb;
    float inkKey=dot(lit,vec3(.2126,.7152,.0722))/max(.05,dot(inkBase,vec3(.2126,.7152,.0722)))+0.;
    float inkFace=abs(dot(n,v));
    float band=.22+.40*smoothstep(.22,.27,inkKey)+.49*smoothstep(.66,.73,inkKey)+.22*smoothstep(1.34,1.42,inkKey);
    float contour=smoothstep(.175,.275,inkFace);
    vec3 tintBand=mix(vec3(.56,.59,.85),vec3(1.13,1.01,.92),smoothstep(.20,.75,inkKey));
    lit=inkBase*tintBand*band*(.065+.935*contour)+vec3(.014,.02,.055)*(1.-contour);
}
float opacity=glassAlpha(base.a,alphaMode,n,v);
if(thinGlass(alphaMode)){
 vec3 ray=reflect(-v,n);
 vec3 reflected=compactReflection(ray,pr);
 lit=thinGlassColor(lit,reflected,clamp(base.a,0.,1.),thinGlassReflection(n,v),opacity);
}
if(alphaMode>=2)lit=fogLayer(lit,P-eye,eye.y,alphaMode==3);
else if(fogDensity>0.){
 float fog=smoothstep(viewDistance*.35,viewDistance*(1.-.55*storm),length(P-eye))*fogDensity;
 lit=mix(lit,mix(groundColor,skyColor,.65),clamp(fog,0.,1.));
}
color=vec4(clamp(lit,vec3(0),vec3(60000)),alphaMode>=2?surfaceAlpha(opacity):1.);}
)GLSL";

inline const std::string sceneFragment = std::string(R"GLSL(#version 460 core
in vec3 N,P;in vec4 tint,currentClip,previousClip;in vec2 texcoord,linearDepths;flat in ivec2 panelDamage;
uniform vec3 paintData;uniform float paintFlags;
uniform vec3 eye,sun,sunColor,skyColor,groundColor,emissive,constantOrm;uniform float sunIntensity,ambientIntensity,roughness,metallic,viewDistance,storm,fogDensity,normalScale,alphaCutoff;
uniform sampler2D albedoMap,normalMap,ormMap,emissiveMap,brdfMap;uniform sampler2DShadow shadowPcf;uniform sampler3D materialNoise;uniform int textureProjection,lowestTextures;uniform float textureScale,macroVariation,clearcoat,clearcoatRoughness,environmentRotation,occlusionStrength;uniform samplerCube irradianceMap,environmentMap;
uniform float detailCellsPerMetre,indirectSpecular;uniform vec3 detailStrength;
uniform float parallaxDepthMetres,shadingFootprint;
uniform int tireDecalOffset;
uniform int probeReflectionsOnly,filterDistantEmission;
uniform float interiorDepth;uniform int planarSurface;
uniform samplerBuffer lightData;
uniform int celShaded,physicalLighting,deferIndirect;
uniform int textured,hasNormal,hasOrm,hasEmissive,alphaMode,doubleSided,shadowQuality,receiveShadow,giMode,iblEnabled,localLightCount,reactive,bc5Normal;
uniform mat4 lightVP,view;
#ifdef JSD_OIT
layout(location=0)out vec4 color;layout(location=1)out float reveal;layout(location=2)out vec4 surface;vec4 normal,motion,albedo,direct,reservoir;
#else
layout(location=0)out vec4 color;layout(location=1)out vec4 normal;layout(location=2)out vec4 surface;layout(location=3)out vec4 motion;layout(location=4)out vec4 albedo;layout(location=5)out vec4 direct;layout(location=6)out vec4 reservoir;
#endif
)GLSL") + emissionFilter + isotropicEmission + grazingTransmission + lighting::refractedBackground + lighting::layerFog + R"GLSL(
vec3 safeNormal(vec3 a,vec3 fallback){float len=dot(a,a);return len>1e-12?a*inversesqrt(len):fallback;}
vec3 brdf(vec3 base,vec3 n,vec3 v,vec3 l,float r,float metal){vec3 h=safeNormal(v+l,n);float nl=clamp(dot(n,l),0.,1.),nv=clamp(dot(n,v),.001,1.),nh=clamp(dot(n,h),0.,1.),vh=clamp(dot(v,h),0.,1.);float a=r*r,a2=a*a,d=nh*nh*(a2-1.)+1.,D=a2/max(3.14159265*d*d,1.e-10),k=(r+1.)*(r+1.)/8.;float G=nv/(nv*(1.-k)+k)*nl/max(nl*(1.-k)+k,.001);vec3 f0=mix(vec3(.04),base,metal),F=f0+(1.-f0)*pow(1.-vh,5.);return ((1.-F)*(1.-metal)*base/3.14159265+D*G*F/max(4.*nv*nl,.001))*nl;}
vec3 environmentDirection(vec3 d){float c=cos(-environmentRotation),s=sin(-environmentRotation);return vec3(c*d.x+s*d.z,d.y,-s*d.x+c*d.z);}
vec3 weights(vec3 n){
 vec3 w=pow(abs(n),vec3(5));
 // Fade sub-percent planes before skipping both color and normal taps.
 w=max(w-vec3(.0015),vec3(0));
 return w/max(dot(w,vec3(1)),.001);
}
vec2 roomUV,materialUV;
uniform float travelBlur;
float travelFootprint;
float roomShade;
float roadRelief;
void sampleRoom() {
 roomUV=materialUV*textureScale;
 roomShade=1.;
 if(interiorDepth<=0.||textureProjection!=0)return;
 vec3 dx=dFdx(P),dy=dFdy(P),n=normalize(N);
 vec3 u=cross(dy,n),v=cross(n,dx);
 vec2 gx=dFdx(roomUV),gy=dFdy(roomUV);
 float area=dot(dx,u);
 vec3 ray=P-eye;
 float facing=-dot(ray,n);
 if(abs(area)<1.e-10||facing<=.001)return;
 // Intersect a virtual room behind the real window frame. Gradients convert
 // the sightline to UV metres independently of each window's dimensions.
 vec2 travel=(gx*dot(ray,u)+gy*dot(ray,v))*(interiorDepth/(area*facing));
 vec2 remaining=mix(roomUV,1.-roomUV,greaterThan(travel,vec2(0)));
 vec2 wall=remaining/max(abs(travel),vec2(.0001));
 float hit=clamp(min(wall.x,wall.y),0.,1.);
 roomUV=clamp(roomUV+travel*hit,vec2(.009),vec2(.991));
 if(hit<1.){
  if(wall.x<wall.y)roomUV.x=.15+.16*hit;
  else roomUV.y=travel.y<0.?.08+.17*hit:.91-.16*hit;
  roomShade=mix(wall.x<wall.y?.36:.52,1.,smoothstep(.72,1.,hit));
 }
}
float crackDepth(vec2 p) {
 p*=vec2(.93,1.08);
 float a=abs(fract(p.x+.21*sin(p.y*2.7+.13*p.x)+.05*sin(p.y*7.9)*cos(p.x*3.1))-.5);
 float b=abs(fract(p.y*.78+.23*cos(p.x*3.3-.16*p.y)+.07*sin(p.x*9.1))-.5);
 float aOpen=smoothstep(-.30,.42,sin(p.y*2.9+p.x*.72));
 float bOpen=smoothstep(.04,.67,cos(p.x*3.7-p.y*.95));
 return max((1.-smoothstep(.007,.036,a))*aOpen,(1.-smoothstep(.006,.026,b))*bOpen*.78);
}
void sampleRelief() {
 roadRelief=0.;
 if(parallaxDepthMetres<=0.||textureProjection!=0)return;
 vec3 dx=dFdx(P),dy=dFdy(P);
 vec2 gx=dFdx(materialUV)*textureScale,gy=dFdy(materialUV)*textureScale;
 float footprint=max(length(dx),length(dy))*shadingFootprint;
 float fade=1.-smoothstep(.016,.052,footprint);
 vec3 n=safeNormal(N,vec3(0,1,0)),ray=safeNormal(eye-P,n);
 float facing=dot(ray,n);
 fade*=smoothstep(.42,.91,n.y)*smoothstep(.07,.20,facing);
 if(fade<=0.)return;
 vec3 a=cross(dy,n),b=cross(n,dx);
 float area=dot(a,dx);
 if(abs(area)<1.e-10)return;
 vec3 travel=-(ray-n*facing)*(parallaxDepthMetres*fade/max(.14,facing));
 vec2 point=P.xz;
 float previousDepth=crackDepth(point),depth=previousDepth;
 if(depth<=0.)return;
 float layer=0.,stepSize=.125;
 for(int i=0;i<8;i++){
  if(layer>=depth)break;
  previousDepth=depth;
  layer+=stepSize;
  depth=crackDepth(point+travel.xz*layer);
 }
 float before=max(0.,previousDepth-layer+stepSize),after=max(0.,layer-depth);
 float hit=layer-stepSize*after/max(1.e-6,before+after);
 roomUV+=(gx*dot(a,travel)+gy*dot(b,travel))*(hit/area);
 roadRelief=crackDepth(point+travel.xz*hit)*fade;
}
vec4 mappedFiltered(sampler2D map,float footprint){
 float gradientScale=textureScale*travelFootprint;
 if(textureProjection!=1){
  if(interiorDepth>0.||parallaxDepthMetres>0.||footprint>1.||travelBlur>0.)
   return footprintSample(map,roomUV,dFdx(materialUV)*gradientScale,dFdy(materialUV)*gradientScale,footprint);
  return texture(map,materialUV*textureScale);
 }
 vec3 w=weights(normalize(N));
 vec3 p=P*textureScale,dx=dFdx(p)*travelFootprint,dy=dFdy(p)*travelFootprint;
 if(lowestTextures!=0||max(w.x,max(w.y,w.z))>.998){
  if(w.y>=w.x&&w.y>=w.z)return footprintSample(map,p.xz,dx.xz,dy.xz,footprint);
  if(w.x>=w.z)return footprintSample(map,p.zy,dx.zy,dy.zy,footprint);
  return footprintSample(map,p.xy,dx.xy,dy.xy,footprint);
 }
 vec4 sampleSum=vec4(0);
 if(w.x>0.)sampleSum+=footprintSample(map,p.zy,dx.zy,dy.zy,footprint)*w.x;
 if(w.y>0.)sampleSum+=footprintSample(map,p.xz,dx.xz,dy.xz,footprint)*w.y;
 if(w.z>0.)sampleSum+=footprintSample(map,p.xy,dx.xy,dy.xy,footprint)*w.z;
 return sampleSum;
}
vec4 mapped(sampler2D map){return mappedFiltered(map,1.);}
)GLSL" + virtualTextureCode + proceduralSurfaceCode + lighting::shadows + lighting::probes + lighting::ambient + lighting::surfaceFlags + lighting::reflectance + lighting::layers + lighting::emitterShape + lighting::lightClusters + lighting::direct + panelScratches + R"GLSL(
uniform int waterMotion;uniform float waveStrength;
uniform float subsurface,subsurfaceRadius;uniform vec3 subsurfaceColor;
uniform int rtShadows;uniform sampler2D rtShadowMask;
float treadDecal(vec3 n) {
 if(tireDecalOffset<0)return 0.;
 float footprint=max(length(dFdx(P.xz)),length(dFdy(P.xz)))*shadingFootprint;
 float fade=(1.-smoothstep(.055,.175,footprint))*smoothstep(.46,.79,n.y)*
  (1.-smoothstep(42.,60.,length(P.xz-eye.xz)));
 if(fade<=0.)return 0.;
 vec4 grid=texelFetch(panelMarks,tireDecalOffset);
 vec2 gridPosition=(P.xz-grid.xy)/grid.w;
 ivec2 ij=ivec2(floor(gridPosition));
 int side=int(grid.z);
 if(any(lessThan(ij,ivec2(0)))||any(greaterThanEqual(ij,ivec2(side))))return 0.;
 vec4 tile=texelFetch(panelMarks,tireDecalOffset+3*(1+ij.y*side+ij.x));
 if(tile.y<=0.)return 0.;
 ivec2 subtile=ivec2(fract(gridPosition)*4.);
 if((int(tile.z)&(1<<(subtile.y*4+subtile.x)))==0)return 0.;
 float result=0.;
 for(int i=0;i<int(tile.y);++i){
  int index=tireDecalOffset+3*(int(tile.x)+i);
  vec4 a=texelFetch(panelMarks,index),b=texelFetch(panelMarks,index+1),data=texelFetch(panelMarks,index+2);
  vec2 axis=b.xz-a.xz,from=P.xz-a.xz;
  float q=clamp(dot(axis,from)/dot(axis,axis),0.,1.);
  float height=abs(P.y-mix(a.y,b.y,q));
  float width=mix(data.x,data.y,q),edge=length(from-axis*q);
  if(edge>width+.075||height>=.15)continue;
  float across=clamp(edge/width,0.,1.);
  float run=length(axis)*q+data.z;
  float grain=1.-.24*pow(.5+.5*cos(across*12.5663706),5.);
  grain*=.87+.13*sin(run*19.6+across*4.8);
  grain=mix(grain,.85,smoothstep(.011,.035,footprint));
  float shape=1.-smoothstep(width*.70-footprint*.23,width+footprint*.42,edge);
  float opacity=mix(a.w,b.w,q)*shape*grain*(1.-smoothstep(.055,.15,height));
  result=max(opacity,result);
 }
 return result*fade;
}
vec3 decodeMappedNormal(vec4 encoded){
 vec3 n=encoded.xyz*2.-1.;
 if(bc5Normal!=0)n.z=sqrt(max(0.,1.-dot(n.xy,n.xy)));
 return n;
}
// Distance in metres from this point to the sun-facing blocker in the shadow map, or zero when none is found.
float sunThickness(vec3 n){
 if(shadowQuality==0||receiveShadow==0||cascadeCount==0)return 0.;
 float z=-(view*vec4(P,1.)).z;
 if(z>=shadowSplits[cascadeCount-1])return 0.;
 int cascade=min(int(z>shadowSplits.x)+int(z>shadowSplits.y)+int(z>shadowSplits.z),cascadeCount-1);
 SunSample s=sunSample(n,cascade,vec2(textureSize(shadowPcf,0)));
 return s.visible?blockerDepth(s,s.texel*2.):0.;
}
void applyMicroDetail(inout vec3 base,inout vec3 n,inout float rough){
 if(detailCellsPerMetre==0.)return;
 vec3 point=surfaceUV!=0?vec3(materialUV,0):surfaceWorld!=0?P:L;
 vec3 dx=dFdx(point),dy=dFdy(point);
 vec3 px=dFdx(P),py=dFdy(P);
 float coverage=1.-smoothstep(.28,.9,detailCellsPerMetre*max(length(dx),length(dy))*shadingFootprint*travelFootprint);
 if(coverage<=0.)return;
 float frequency=detailCellsPerMetre/32.;
 vec4 grain=textureGrad(materialNoise,point*frequency+.231,dx*frequency,dy*frequency)-.5;
 base*=1.+grain.x*detailStrength.x*coverage;
 rough=clamp(rough+grain.z*detailStrength.z*coverage*.28,.06,1.);
 if(detailStrength.y==0.)return;
 vec3 a=cross(py,n),b=cross(n,px);
 float determinant=dot(px,a);
 if(abs(determinant)>1.e-12){
  vec3 slope=(a*dot(dx,grain.yzw)+b*dot(dy,grain.yzw))/determinant;
  n=safeNormal(n+slope*(detailStrength.y*coverage*.55),n);
 }
}
void main(){
#ifndef JSD_OIT
 // Camera-only coverage after opaque lighting and reflections. Leave the
 // background motion intact and mark only the affected temporal samples.
 if(alphaMode==4){
  float a=clamp(tint.a,0.,1.);
  color=vec4(0.,0.,0.,a);
  surface=vec4(0.,0.,0.,a<.001?0.:.5+.5*min(1.,a*1.18));
  return;
 }
#endif
 // Speed filtering is confined to nearby peripheral geometry.
 // Masked foliage keeps the same alpha coverage as the depth and shadow pass.
 vec2 lens=currentClip.xy/max(.001,currentClip.w);
 travelFootprint=1.+(alphaMode==0?travelBlur:0.)*(1.-smoothstep(12.,40.,currentClip.w))*
     smoothstep(.0324,.70,dot(lens,lens));
 materialUV=texcoord;
 float pavingTone=1.,retained=0.,depression=-1.;
 if(textureProjection>=2){
  PavingField paving=pavingField(P,texcoord.x,texcoord.y,textureProjection==2,
      max(length(dFdx(P)),length(dFdy(P)))*shadingFootprint*travelFootprint);
  materialUV=vec2(paving.u,paving.v);
  pavingTone=paving.tone;
  retained=paving.retention;
  depression=paving.depression;
 }
 sampleRoom();
 sampleRelief();
 vec4 baseColor=tint;
#ifdef JSD_VIRTUAL_MATERIAL
 prepareVirtualSurface(safeNormal(N,vec3(0,1,0)));
 baseColor*=virtualBlend(albedoMap,0.);
#else
 if(textured!=0)baseColor*=mapped(albedoMap);
#endif
 if(alphaMode==1&&baseColor.a<alphaCutoff)discard;
 vec3 base=baseColor.rgb*pavingTone*roomShade*(1.-.33*roadRelief),n=safeNormal(N,vec3(0,1,0));
 if(doubleSided!=0&&!gl_FrontFacing)n=-n;
 geometricNormal=n;
 float variance=0.;
if(surfaceKind==0&&macroVariation>0.){
 vec3 position=surfaceWorld!=0?P:L;
 float broad=texture(materialNoise,position*.038+vec3(.27,.13,.71)).r;
 float patches=texture(materialNoise,position*vec3(.127,.164,.086)+vec3(.13,.74,.43)).g;
 float wear=smoothstep(.19,.83,broad*.63+patches*.37);
 base*=1.+(wear-.5)*.58*macroVariation;
}
if(hasNormal!=0){
 if(textureProjection==1){
#ifdef JSD_VIRTUAL_MATERIAL
  vec3 w=vtWeights;
  vec3 nx=w.x>0.?virtualSample(normalMap,vtCoords[0],0.).xyz*2.-1.:vec3(0,0,1);
  vec3 ny=w.y>0.?virtualSample(normalMap,vtCoords[1],0.).xyz*2.-1.:vec3(0,0,1);
  vec3 nz=w.z>0.?virtualSample(normalMap,vtCoords[2],0.).xyz*2.-1.:vec3(0,0,1);
#else
  vec3 w=weights(n),p=P*textureScale;
  vec3 dx=dFdx(p)*travelFootprint,dy=dFdy(p)*travelFootprint;
  vec3 nx=w.x>0.?decodeMappedNormal(textureGrad(normalMap,p.zy,dx.zy,dy.zy)):vec3(0,0,1),
       ny=w.y>0.?decodeMappedNormal(textureGrad(normalMap,p.xz,dx.xz,dy.xz)):vec3(0,0,1),
       nz=w.z>0.?decodeMappedNormal(textureGrad(normalMap,p.xy,dx.xy,dy.xy)):vec3(0,0,1);
#endif
  variance=max(0.,1.-dot(w,vec3(length(nx),length(ny),length(nz))));
  vec3 relief=vec3(0,nx.y,nx.x)*w.x+vec3(ny.x,0,ny.y)*w.y+vec3(nz.x,nz.y,0)*w.z;
  n=safeNormal(n+(relief-n*dot(n,relief))*normalScale,n);
 }else{
  vec3 dp1=dFdx(P),dp2=dFdy(P);vec2 duv1=dFdx(materialUV),duv2=dFdy(materialUV);
  float determinant=duv1.x*duv2.y-duv1.y*duv2.x;
  if(abs(determinant)>1.e-9){
   vec3 fallbackT=safeNormal(cross(abs(n.y)<.9?vec3(0,1,0):vec3(1,0,0),n),vec3(1,0,0));
   vec3 rawT=(dp1*duv2.y-dp2*duv1.y)/determinant;
   vec3 T=safeNormal(rawT-n*dot(n,rawT),fallbackT);
   vec3 rawB=(-dp1*duv2.x+dp2*duv1.x)/determinant;
   vec3 B=cross(n,T)*(dot(cross(n,T),rawB)<0.?-1.:1.);
#ifdef JSD_VIRTUAL_MATERIAL
   vec3 sampleNormal=virtualSample(normalMap,vtCoords[0],0.).xyz*2.-1.;
#else
   vec3 sampleNormal=decodeMappedNormal(parallaxDepthMetres>0.?mapped(normalMap):
      textureGrad(normalMap,materialUV*textureScale,duv1*(textureScale*travelFootprint),duv2*(textureScale*travelFootprint)));
#endif
   variance=max(0.,1.-length(sampleNormal));
   sampleNormal.xy*=normalScale;n=safeNormal(mat3(T,B,n)*sampleNormal,n);
  }
 }
}
#ifdef JSD_VIRTUAL_MATERIAL
vec4 orm=virtualBlend(normalMap,.5);
#else
vec4 orm=hasOrm!=0?mapped(ormMap):lowestTextures!=0?vec4(constantOrm,1):vec4(1);
#endif
if(textureProjection>=2){
 orm.g=clamp(orm.g-.22*retained,.06,1.);
 orm.a=clamp(orm.a+retained,0.,1.);
}
orm.r=mix(1.,orm.r,occlusionStrength);
variance*=min(1.,normalScale*normalScale);
float r=clamp(sqrt(pow(roughness*orm.g,2.)+variance*.52),.06,1.),metal=clamp(metallic*orm.b,0.,1.);
float resin=clearcoat,resinRough=clearcoatRoughness;
if(paintFlags>0.)refinishSurface(paintData,paintFlags,dot(n,safeNormal(eye-P,n)),tint.a,base,r,metal,resin,resinRough);
if(surfaceKind!=0)proceduralSurface(base,n,r,metal);
applyMicroDetail(base,n,r);
if(surfaceWaterFilm!=0 && alphaMode==0){
 orm.a=pavementRetention(orm.a,tint.a);
 r=clamp(r*(1.-.115*smoothstep(.71,.95,tint.a)*(1.-smoothstep(.975,1.,tint.a))),.06,1.);
 baseColor.a=1.;
}
materialLayers(base,r,metal,n,orm.a,variance,depression,resin,resinRough);
float environmentResponse=indirectSpecular;
if(pavementPool>=0.)environmentResponse*=pavementReflection(wetness,pavementPool);
coatAmount*=1.-.91*panelWear(panelDamage,L,base,r,metal,baseColor.a);
#ifdef JSD_INSPECTION_SURFACE
// Keep all authored surface channels live without evaluating any lights.
color=vec4(base*orm.r*(.82+.12*r+.06*metal)+.035*(n*.5+.5)+.01*coatAmount,1.);
#else
float tread=treadDecal(geometricNormal);
base*=1.-tread*.79;
r=mix(r,max(r,.82),tread*.52);
coatAmount*=1.-tread*.68;
 r=mix(r,max(r,.94),.29*roadRelief);
base=physicalReflectance(base,alphaMode);
// Pixel-sized changes in curvature can turn a specular lobe into an on/off highlight.
vec3 nx=dFdx(n),ny=dFdy(n);
float roughSpan=abs(dFdx(r))+abs(dFdy(r));
float footprint=min(.12,((dot(nx,nx)+dot(ny,ny))*.23+roughSpan*roughSpan*.42)*shadingFootprint*shadingFootprint);
r=min(1.,sqrt(r*r+footprint));
vec3 coatDx=dFdx(coatNormal),coatDy=dFdy(coatNormal);
float coatSpan=abs(dFdx(coatRoughness))+abs(dFdy(coatRoughness));
float coatFootprint=min(.10,((dot(coatDx,coatDx)+dot(coatDy,coatDy))*.175+
 coatSpan*coatSpan*.38)*shadingFootprint*shadingFootprint);
coatRoughness=min(1.,sqrt(coatRoughness*coatRoughness+coatFootprint));
float coatDominance=smoothstep(.13,.74,coatAmount)*(1.-smoothstep(.20,.63,coatRoughness));
vec3 reflectionNormal=safeNormal(mix(n,coatNormal,coatDominance),n);
vec3 v=safeNormal(eye-P,n);
if(abs(anisotropy)>.001)layerFrame(n);
bool glass=thinGlass(alphaMode);
// Opaque window arrays retain depth, occlusion and instancing. Filtered coverage
// keeps the coating on the glass even when several panes fit into one texel.
float pane=alphaMode==0 && hasOrm!=0 && glassReflectance>.04 ?
   orm.a*(glassReflectance-.04)*(1.-metal):0.;
// Shade the room behind the opaque atlas, keeping exterior reflections
// independent of its interior parallax and walls.
base=layeredPigment(base,metal,min(resin,coatAmount),r,dot(n,v));
base*=glazingTransmission(pane,clamp(dot(reflectionNormal,v),0.,1.));
vec3 lit=glass?base*mix(groundColor,skyColor,n.y*.5+.5)*ambientIntensity*.38:
 deferIndirect!=0?vec3(0):indirectLighting(base,reflectionNormal,v,r,metal,P,orm.r,coatAmount,coatRoughness,environmentResponse,false,probeReflectionsOnly!=0);
// Evaluate derivatives before the material-dependent branch.
float waterPixel=max(length(dFdx(P)),length(dFdy(P)))*shadingFootprint;
if(!glass){
 float rim=skyRim(dot(reflectionNormal,v),metal,resin,r);
 lit+=skyColor*ambientIntensity*(rim*clamp(indirectSpecular*orm.r,0.,1.)*clamp(.65+.35*reflectionNormal.y,0.,1.));
}
if(sunIntensity!=0.){
 vec3 l=normalize(sun);
 float sunVisibility=0.;

 if(dot(n,l)>-diffuseWrap){
  float nearWeight;
  float visibility=shadow(geometricNormal,nearWeight);
  // Where the near map covers the road, keep jittered screen-depth samples
  // from drawing a second, unstable silhouette around the tyres.
  float contactWeight=1.-nearWeight*smoothstep(.57,.82,geometricNormal.y);
  if(receiveShadow!=0 && shadowQuality==2 && contactWeight>0. && visibility>.98 && linearDepths.y<16. && dot(geometricNormal,l)>.19)
   visibility=min(visibility,mix(1.,contactVisibility(geometricNormal,l,.20,5),contactWeight*(1.-smoothstep(7.,16.,linearDepths.y))));
  // Both paths describe visibility of the same emitter. Retain the darker estimate in their transition.
  if(rtShadows!=0 && receiveShadow!=0)
   visibility=min(visibility,texelFetch(rtShadowMask,ivec2(gl_FragCoord.xy),0).r);
  float glint=solarGlint(n,coatNormal,v,l,r*r,metal,coatAmount,coatRoughness*coatRoughness,
                         glass?1.:pane,sunAngularRadius);
  lit+=(layeredBrdf(base,n,v,l,r,metal,diffuseWrap,.46*sunAngularRadius)+glint)*sunColor*sunIntensity*visibility;
  if(waterMotion==1)
   lit+=shallowCaustic(P,v,l,rainFilmTime,waterPixel,waveStrength)*sunColor*sunIntensity*visibility;
  sunVisibility=visibility;
 }
 if(subsurface>0.){
  float facing=dot(n,l);
  // Wrap energy past the Lambert cutoff takes on the scattering tint; shadowed parts keep their terminator.
  float wrapped=max(0.,(facing+.35)/1.35)-max(facing,0.);
  vec3 scattered=subsurfaceColor*wrapped*sunVisibility;
  // Light crossing a thin part leaves through the far side, attenuated more strongly in the shorter wavelengths.
  vec3 transmitted=vec3(0);
  if(facing<.2){
   float thickness=max(sunThickness(n),.004);
   float backLight=smoothstep(.02,.92,dot(-l,v));
   float opticalPath=thickness/max(.0005,subsurfaceRadius);
   transmitted=subsurfaceColor*exp(-opticalPath/vec3(1.6,.9,.55))*clamp(.2-facing,0.,1.)*
    (.48+.52*backLight);
  }
  lit+=base/3.14159265*(scattered+transmitted)*sunColor*sunIntensity*subsurface*(1.-metal);
 }
}
vec3 local=localLighting(base,n,v,r,metal);
 // Pack the screen-space scattering parameters in the otherwise unused direct-light alpha: strength and radius, 5 bits each.
 float scatterCode=0.;
 if(subsurface>0.){float q=floor(clamp(subsurface,0.,1.)*31.+.5);if(q>0.)scatterCode=q*32.+floor(clamp(subsurfaceRadius/.25,0.,1.)*31.+.5);}
 direct=vec4(clamp(local,vec3(0),vec3(60000)),scatterCode);lit+=local;reservoir=reservoirResult;
// The standard BRDF already contributes dielectric F0 (including SSR).
// Only the extra coating energy is resolved against the stable local environment.
if(pane>0. && indirectSpecular>0.){
 vec3 ray=reflect(-v,reflectionNormal);
 vec3 incoming=probeSpecular(backgroundSpecular(ray,r),P,ray,r,probeWeights(P,true));
 float facing=clamp(dot(reflectionNormal,v),0.,1.);
 // Extra F0 contributes only the scale term of the split sum. The
 // substrate's reflection already supplies the common grazing bias.
 lit+=incoming*(pane*orm.r*indirectSpecular*materialDfg(facing,r).x);
}
vec3 e=emissive*surfaceEmission()*roomShade*(1.-pane);
if(hasEmissive!=0){
 float footprint=filterDistantEmission!=0?emissionFootprint(P,eye):1.;
 e*=mappedFiltered(emissiveMap,footprint).rgb;
 e*=displayTransmission(dot(geometricNormal,v),filterDistantEmission!=0?1.:0.);
}
if(celShaded!=0){
    vec3 inkBase=base;
    float inkKey=dot(lit,vec3(.2126,.7152,.0722))/max(.05,dot(inkBase,vec3(.2126,.7152,.0722)))+(deferIndirect!=0?.29*ambientIntensity:0.);
    float inkFace=abs(dot(geometricNormal,v));
    float band=.22+.40*smoothstep(.22,.27,inkKey)+.49*smoothstep(.66,.73,inkKey)+.22*smoothstep(1.34,1.42,inkKey);
    float contour=smoothstep(.175,.275,inkFace);
    vec3 tintBand=mix(vec3(.56,.59,.85),vec3(1.13,1.01,.92),smoothstep(.20,.75,inkKey));
    lit=inkBase*tintBand*band*(.065+.935*contour)+vec3(.014,.02,.055)*(1.-contour);
}
lit+=e;
float opacity=glassAlpha(baseColor.a,alphaMode,geometricNormal,v);
vec3 refractedLight=vec3(0);bool refracted=false;
if(glass){
 vec3 ray=reflect(-v,n);
 vec3 reflected=probeSpecular(backgroundSpecular(ray,r),P,ray,r,probeWeights(P,true),probeReflectionsOnly!=0?.62:1.);
 lit=thinGlassColor(lit,reflected,clamp(baseColor.a,0.,1.),thinGlassReflection(geometricNormal,v),opacity);
 if(refraction!=0){refractedLight=refractedBackground(n,v,r);refracted=true;}
}
if(alphaMode>=2)lit=fogLayer(lit,P-eye,eye.y,alphaMode==3);
else if(deferIndirect==0 && fogDensity>0.){
 float fog=smoothstep(viewDistance*.35,viewDistance*(1.-.55*storm),length(P-eye))*fogDensity;
 lit=mix(lit,mix(groundColor,skyColor,.65),clamp(fog,0.,1.));
}
// The snapshot already holds the scene the pane covers, so the pane replaces it instead of blending over it.
if(refracted)lit=lit*opacity+refractedLight*(1.-opacity);
color=vec4(clamp(lit,vec3(0),vec3(60000)),refracted?1.:alphaMode>=2?surfaceAlpha(opacity):1.);
normal=vec4(reflectionNormal*.5+.5,packCoatRoughness(coatRoughness,probeReflectionsOnly!=0));albedo=vec4(celShaded!=0?vec3(0):base,coatAmount);
// A transparent fragment shares its coverage with the temporal mask.
// Only alpha is enabled for this attachment during transparency.
float flags=alphaMode>=2?(opacity<.001?0.:.5+.5*clamp(opacity*(alphaMode==3?1.8:1.18),0.,1.)):
    packSurfaceFlags(environmentResponse,reactive!=0,planarSurface!=0);
surface=vec4(r,metal,orm.r,flags);
motion=vec4(currentClip.xy/currentClip.w*.5-previousClip.xy/previousClip.w*.5,linearDepths);
#ifdef JSD_OIT
 {
  // Weighted blended OIT (McGuire and Bavoil 2013): depth-weighted premultiplied colour plus coverage.
  float a=clamp(color.a,0.,1.),z=max(linearDepths.y,.01);
  float weight=a*clamp(1./(1.e-5+pow(z/5.,2.)+pow(z/200.,6.)),1.e-3,30.);
  color=vec4(min(color.rgb,vec3(1024.))*a,a)*weight;reveal=a;
 }
#endif
#endif
}
)GLSL";
inline const char *shadowFragment = R"GLSL(#version 460 core
in vec2 texcoord;in vec4 tint;uniform sampler2D albedoMap;uniform int alphaMode,textured;uniform float alphaCutoff;
void main(){if(alphaMode==1){float a=tint.a;if(textured!=0)a*=texture(albedoMap,texcoord).a;if(a<alphaCutoff)discard;}}
)GLSL";
inline const char *fullscreen = R"GLSL(#version 460 core
out vec2 texcoord;void main(){texcoord=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(texcoord*2.-1.,0,1);})GLSL";
inline const char *aoFragment = R"GLSL(#version 460 core
in vec2 texcoord;out float value;
uniform sampler2D depthMap,normalMap;
uniform mat4 view;
uniform vec4 projectionXY;
uniform vec2 depthTerms;
uniform int directions,steps;
uniform float radius;
float viewZ(float d){return -depthTerms.y/(d*2.-1.+depthTerms.x);}
vec3 position(vec2 uv,float d){float z=viewZ(d);vec2 n=uv*2.-1.;return vec3(-z*(n.x+projectionXY.z)/projectionXY.x,-z*(n.y+projectionXY.w)/projectionXY.y,z);}
void main(){
 // Reconstruct from the actual source texel, including fractional render scales.
 ivec2 size=textureSize(depthMap,0);
 ivec2 pixel=clamp(ivec2(texcoord*vec2(size)),ivec2(0),size-1);
 vec2 center=(vec2(pixel)+.5)/vec2(size);
 float d=texelFetch(depthMap,pixel,0).r;
 if(d>=.999999){value=1.;return;}
 vec3 p=position(center,d),n=normalize(mat3(view)*(texelFetch(normalMap,pixel,0).xyz*2.-1.));
 if(-p.z>=75.){value=1.;return;}
 vec2 footprint=.5*projectionXY.xy*(radius/max(-p.z,.65));
 // Resolve tyre and sill contacts close up. Increase the normal offset
 // with the projected footprint of a depth texel to reject distant acne.
 float aoBias=clamp(.006+radius*.42/max(2.,footprint.y*float(size.y)),.008,.032);
 // GTAO integrates the visible cosine arc between two signed horizons.
 vec3 viewDir=normalize(-p);
 if(dot(n,viewDir)<0.)n=-n;
 // Cover all four angle and distance strata in each 2x2 quad and all
 // sixteen pairs in 4x4. Keep them stationary and matched to aoBlur.
 vec2 cell=mod(floor(gl_FragCoord.xy),4.);
 vec2 bins=mod(cell+2.*cell.yx,4.);
 float rot=(4.*bins.x+bins.y+.5)/16.;
 float radial=(4.*bins.y+3.5-bins.x)/16.;
 int slices=max(2,directions/2);
 float obscurity=0.;
 for(int i=0;i<4;i++){
  if(i>=slices)break;
  float angle=3.14159265*(float(i)+rot)/float(slices);
  vec2 axis=vec2(cos(angle),sin(angle));
  vec3 plane=normalize(cross(viewDir,vec3(axis,0)));
  vec3 tangent=cross(plane,viewDir);
  float ca=max(.00001,dot(n,viewDir)),sa=dot(n,tangent);
  vec2 horizons=vec2(-1.);
  float phase=fract(radial+float(i)*.618034);
  vec2 stratum=.08+.84*vec2(phase,1.-phase);
  vec2 stride=axis*footprint;
  for(int j=0;j<5;j++){
   if(j>=steps)break;
   vec2 t=(float(j)+stratum)/float(steps);
   vec2 distanceUv=.026+.974*t*t;
   for(int k=0;k<2;k++){
    vec2 uv=center+stride*(k==0?distanceUv.x:-distanceUv.y);
    if(any(lessThanEqual(uv,vec2(0)))||any(greaterThanEqual(uv,vec2(1))))continue;
    ivec2 tap=ivec2(uv*vec2(size));
    float sd=texelFetch(depthMap,tap,0).r;
    if(sd>=.999999)continue;
    vec3 dp=position((vec2(tap)+.5)/vec2(size),sd)-p-n*aoBias;
    if(dot(dp,n)<=0.)continue;
    float dist=length(dp);
    float h=dot(dp,viewDir)/max(.001,dist);
    // Fade distant samples back to the local tangent horizon. Fading
    // toward -1 erases valid contact shadows before the radius cutoff.
    float baseHorizon=(k==0?-sa:sa)/length(vec2(ca,sa));
    horizons[k]=max(horizons[k],mix(h,baseHorizon,smoothstep(.23*radius,radius,dist)));
   }
  }
  if(all(lessThanEqual(horizons,vec2(-1.))))continue;
  float tilt=atan(sa,ca);
  vec2 h=min(acos(clamp(horizons,vec2(-1),vec2(1))),vec2(1.57079633)+vec2(tilt,-tilt));
  h.y=-h.y;
  vec2 arc=vec2(ca)-length(vec2(ca,sa))*cos(2.*h-tilt)+2.*h*sa;
  // Subtract from the unobstructed arc of this same view slice.
  obscurity+=max(0.,ca+sa*tilt-.25*(arc.x+arc.y));
 }
 value=1.-min(1.18*obscurity/float(slices),.62)*(1.-smoothstep(35.,75.,-p.z));
})GLSL";
inline const char *aoBlur = R"GLSL(#version 460 core
in vec2 texcoord;out float value;uniform sampler2D source,depthMap,normalMap;uniform vec2 direction;uniform vec2 depthTerms;
float linearDepth(vec2 uv){return depthTerms.y/(texture(depthMap,uv).r*2.-1.+depthTerms.x);}
void main(){
 float center=linearDepth(texcoord),sum=0.,weights=0.;
 vec3 n=normalize(texture(normalMap,texcoord).xyz*2.-1.);
 for(int j=-2;j<=2;j++){
  vec2 uv=texcoord+direction*float(j);
  vec3 other=normalize(texture(normalMap,uv).xyz*2.-1.);
  // A centred four-sample box has weights 1:2:2:2:1. Every phase
  // contributes equally on a smooth receiver. Break the filter at
  // silhouettes and creases, never on a small change of panel slope.
  float tolerance=max(.024,center*.006);
  float weight=abs(j)==2?.5:1.;
  weight*=1.-smoothstep(tolerance,3.*tolerance,abs(linearDepth(uv)-center));
  weight*=smoothstep(.76,.985,dot(n,other));
  sum+=texture(source,uv).r*weight;weights+=weight;
 }
 value=sum/max(weights,.001);
})GLSL";
inline const std::string lensKernel=R"GLSL(
uniform vec2 depthTerms;
uniform int samples;
uniform float maxBlur;
uniform float distantBlur;
float lensCircle(float physical,float depth) {
    if (distantBlur>0. && depth>95.)
        physical=max(physical,distantBlur*smoothstep(95.,410.,depth));
    return clamp(physical,-maxBlur,maxBlur);
}
float depthAt(vec2 uv) {
    ivec2 size=textureSize(depthMap,0);
    ivec2 at=clamp(ivec2(floor((uv+sceneJitter)*vec2(size))),ivec2(0),size-1);
    float deviceDepth=texelFetch(depthMap,at,0).r;
    return depthTerms.y/(deviceDepth*2.-1.+depthTerms.x);
}

vec3 gatherLens(vec3 center,float depth,float focus,float scale){
    float difference=1.-focus/max(depth,.08);
    float signedCircle=lensCircle(difference*scale,depth);
    float radius=abs(signedCircle);
    // In-focus pixels and subpixel circles require a single scene read.
    if (radius<.52 || samples<=0) {
        return center;
    }
    vec2 ray=vec2(.91,.414608);
    const mat2 turn=mat2(-.73737,.67549,-.67549,-.73737);
    float edge=max(.04,depth*.021);
    // Fix the first eight directions and fade in the outer sample set.
    // Tiny discs do not warrant the full Ultra kernel.
    float refine=(distantBlur>0. && depth>95.)?0.:smoothstep(1.2,3.1,radius);
    vec3 sum=center;
    float total=1.;
    for (int i=0;i<32;++i) {
        bool inner=i<8;
        if (i>=samples || (!inner && refine<=0.)) break;
        float ring=inner?sqrt((float(i)+.5)*.125):
            sqrt((float(i-8)+.5)/float(max(1,samples-8)));
        vec2 uv=clamp(texcoord+ray*pixel*(radius*ring),pixel*.5,vec2(1)-pixel*.5);
        ray=turn*ray;
        float tapDepth=depthAt(uv),delta=tapDepth-depth;
        float tapCircle=lensCircle((1.-focus/max(tapDepth,.08))*scale,tapDepth);
        // A sharp or differently focused surface cannot spill into a blurred silhouette.
        float overlap=smoothstep(radius*ring*.42,max(.54,radius*ring*.87),abs(tapCircle));
        float compatible=smoothstep(-edge*1.35,-edge*.24,delta)*
            (1.-.68*smoothstep(edge,edge*4.,delta));
        float weight=overlap*compatible*float(tapCircle*signedCircle>0.)*(1.-.34*ring)*(inner?1.:refine);
        if(weight<.003) continue;
        ivec2 at=ivec2(floor(uv/pixel));
        vec3 tap=mix(texelFetch(source,at,0).rgb,textureLod(source,uv,0.).rgb,
            (1.-smoothstep(edge*.35,edge*1.9,abs(delta)))*overlap);
        sum+=tap*weight;
        total+=weight;
    }
    return mix(center,sum/total,smoothstep(.52,1.14,radius));
}
)GLSL";
inline std::string dofFragment = std::string(R"GLSL(#version 460 core
in vec2 texcoord;
out vec4 outputColor;
uniform sampler2D source,depthMap,focusMap;
uniform vec2 pixel,sceneJitter;
uniform int autoFocus,physicalLens;
uniform float focusDistance,aperture,lensFocalLength,lensFNumber,lensSensorHeight,imageHeight;

)GLSL")+lensKernel+R"GLSL(
void main() {
    vec3 center=texture(source,texcoord).rgb;
    float depth=depthAt(texcoord);
    float focus=max(.08,autoFocus!=0?texelFetch(focusMap,ivec2(0),0).r:focusDistance);
    float scale=aperture*maxBlur;
    if (physicalLens!=0) {
        float denominator=max(lensFNumber*(focus-lensFocalLength)*lensSensorHeight,1e-7);
        scale=.5*lensFocalLength*lensFocalLength*imageHeight/denominator;
    }
    outputColor=vec4(gatherLens(center,depth,focus,scale),1);
})GLSL";
// Read the depth footprint once per vertex of the fullscreen triangle.
inline const char *tonemapVertex = R"GLSL(#version 460 core
const int MaxFlares=6;
uniform sampler2D depthMap;
uniform int lensFlareCount;
uniform vec4 flareSamples[MaxFlares];
uniform vec2 pixel,flareJitter;
uniform float flareAspect;
out vec2 texcoord;
flat out float flareVisibility[MaxFlares];
void main(){
    texcoord=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
    gl_Position=vec4(texcoord*2.-1.,0.,1.);
    for(int i=0;i<lensFlareCount;++i){
        vec4 spot=flareSamples[i];
        vec2 uv=spot.xy+flareJitter;
        vec2 radius=max(pixel,vec2(spot.w/flareAspect,spot.w)*.44);
        float visible=step(spot.z,textureLod(depthMap,uv,0.).r)*.40;
        for(int j=0;j<4;++j){
            vec2 tap=vec2(j==0?1.:j==1?-1.:0.,j==2?1.:j==3?-1.:0.);
            visible+=step(spot.z,textureLod(depthMap,uv+tap*radius,0.).r)*.15;
        }
        flareVisibility[i]=visible;
    }
}
)GLSL";
inline const std::string tonemapFragment = std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 outputColor;uniform sampler2D source,depthMap,normalMap,bloomMap,exposureMap,luminanceMap;uniform vec2 pixel,sceneJitter;uniform float fusion,bloomStrength,exposureEV,contrast,saturation,temperature,vignette,localExposure;uniform int toneMapper,autoExposure,refinedMeter;
uniform vec2 fixedLens;
)GLSL")+lensKernel+R"GLSL(
const int MaxFlares=6;
uniform int lensFlareCount;
uniform vec4 flareSamples[MaxFlares],flareColor[MaxFlares];
uniform float flareAspect;
flat in float flareVisibility[MaxFlares];
vec3 lensArtifacts(vec2 image){
    vec3 result=vec3(0.);
    for(int i=0;i<lensFlareCount;++i){
        float gain=flareColor[i].a*flareVisibility[i];
        if(gain<=0.)continue;
        vec4 spot=flareSamples[i];
        vec2 scale=vec2(flareAspect,1.);
        vec2 p=(image-spot.xy)*scale;
        float size=.028+spot.w*.78;
        float distance=length(p);
        if(distance<size*5.2){
            float d=distance/size;
            float halo=exp(-d*d*1.75)*.76+exp(-d*d*.23)*.10;
            float streak=exp(-abs(p.y)/(size*.085)-abs(p.x)/(size*1.1))*.29;
            result+=(halo+streak)*gain*flareColor[i].rgb;
        }
        vec2 axis=spot.xy-vec2(.5);
        float first=length((image-(.5-axis*.39))*scale);
        float second=length((image-(.5-axis*.96))*scale);
        float spread=smoothstep(.04,.18,length(axis));
        if(first<size*1.7)
            result+=vec3(.39,.66,1.)*gain*spread*.102*(1.-smoothstep(size*.27,size*1.7,first));
        if(second<size*1.34)
            result+=vec3(1.,.55,.29)*gain*spread*.12*exp(-abs(second/size-.61)*8.);
    }
    return result;
}
uniform vec4 windshieldOptions, windshieldUpper, windshieldLower;
uniform float windshieldWiper;

float windshieldHash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

float glassEdge(vec2 uv, vec2 a, vec2 b) {
    vec2 edge = b - a, offset = uv - a;
    return (edge.x * offset.y - edge.y * offset.x) / max(length(edge), 1e-4);
}

vec3 windshieldDrops(vec2 p, vec2 scale, float coverage, float stretch) {
    vec2 grid = p * scale;
    vec2 cell = floor(grid);
    vec2 tiled = cell - floor(cell / 64.0) * 64.0;
    float seed = windshieldHash(vec3(tiled, 0.36));
    if (seed >= coverage) return vec3(0.0);
    vec2 center = 0.34 + 0.32 * vec2(windshieldHash(vec3(tiled, 1.74)), windshieldHash(vec3(tiled, 7.13)));
    vec2 local = (fract(grid) - center) * vec2(1.0, 1.0 / stretch);
    float radius = 0.15 + 0.09 * windshieldHash(vec3(tiled, 3.28));
    vec2 normal = local / radius;
    float shape = 1.0 - smoothstep(0.28, 1.0, dot(normal, normal));
    return vec3(normal * shape / scale, shape);
}

// XY is optical displacement, Z is drop coverage and W is the wiper blade.
vec4 windshieldFlow(vec2 uv) {
    vec2 a = windshieldUpper.xy, b = windshieldUpper.zw;
    vec2 c = windshieldLower.zw, d = windshieldLower.xy;
    float pane = min(min(glassEdge(uv, a, b), glassEdge(uv, c, d)),
                     min(glassEdge(uv, b, c), glassEdge(uv, d, a)));
    if (pane <= 0.0) return vec4(0.0);
    float inset = smoothstep(0.0, 0.018, pane);
    vec2 lo = min(a, d), hi = max(b, c);
    vec2 p = (uv - lo) / max(hi - lo, 0.001);
    vec2 fromPivot = (p - vec2(0.60, 1.045)) * vec2(1.38, 1.0);
    float radius = length(fromPivot);
    float angle = atan(-fromPivot.y, fromPivot.x);
    const float sweepDuration = 0.84, firstAngle = 0.12, angleSpan = 2.64;
    float wiperPhase = windshieldWiper;
    float clearing = 1.0, blade = 0.0;
    if (wiperPhase >= 0.0) {
        float sweptAngle = clamp((angle - firstAngle) / angleSpan, 0.0, 1.0);
        float passTime = acos(1.0 - sweptAngle * 2.0) * (sweepDuration / (6.28318530718));
        float sincePass = min(fract(wiperPhase - passTime), fract(wiperPhase - sweepDuration + passTime));
        float arc = smoothstep(firstAngle, firstAngle + 0.05, angle) *
                    (1.0 - smoothstep(firstAngle + angleSpan - 0.05, firstAngle + angleSpan, angle));
        float span = smoothstep(0.13, 0.21, radius) * (1.0 - smoothstep(0.92, 0.99, radius));
        clearing -= arc * span * (1.0 - smoothstep(0.11, 0.51, sincePass));
        float phase = clamp(wiperPhase / sweepDuration, 0.0, 1.0);
        float arm = firstAngle + angleSpan * (0.5 - 0.5 * cos(6.28318530718 * phase));
        blade = (1.0 - smoothstep(0.006, 0.023, abs(angle - arm) * radius)) *
                smoothstep(0.08, 0.14, radius) * (1.0 - smoothstep(0.94, 1.0, radius));
    }

    vec4 rain = windshieldOptions;
    vec3 beads = windshieldDrops(p, vec2(37.0, 24.0), rain.x * 0.48, 1.02);
    vec2 flow = p + vec2(-p.y * rain.z * 0.31, rain.y / 20.0);
    vec3 streaks = windshieldDrops(flow, vec2(31.0, 20.0), rain.x * 0.46, 1.37 + rain.w * 1.39);
    vec3 drops = beads + streaks * (0.62 + rain.w * 0.27);
    return vec4(drops.xy * (hi - lo) * (0.52 * clearing * inset),
                  clamp(drops.z, 0.0, 1.0) * clearing * inset, blade * inset);
}

#define JSD_DISPLAY_RGB vec3
)GLSL"
#define JSD_DISPLAY_TEXT(...) #__VA_ARGS__
#include "dx12/shaders/display_transfer.inc"
#undef JSD_DISPLAY_TEXT
R"GLSL(
#undef JSD_DISPLAY_RGB
#define JSD_LENS_COLOR vec3
#define JSD_LENS_UV vec2
#define JSD_LENS_SOURCE
#define JSD_LENS_TAP(at) textureLod(bloomMap, at, 0.).rgb
)GLSL"
#define JSD_DIFFUSION_TEXT(...) #__VA_ARGS__
#include "dx12/shaders/lens_diffusion.inc"
#undef JSD_DIFFUSION_TEXT
R"GLSL(
#undef JSD_LENS_COLOR
#undef JSD_LENS_UV
#undef JSD_LENS_SOURCE
#undef JSD_LENS_TAP
uniform float bloomTier;
uniform vec4 daylightGrade;

void main(){vec3 color=texture(source,texcoord).rgb;
if(fusion>0.){float d=texture(depthMap,texcoord+sceneJitter).r;vec3 n=texture(normalMap,texcoord+sceneJitter).xyz*2.-1.;vec3 sum=color;float weights=1.;for(int i=0;i<4;i++){vec2 uv=texcoord+vec2(i==0?1:i==1?-1:0,i==2?1:i==3?-1:0)*pixel;float delta=abs(texture(depthMap,uv+sceneJitter).r-d);vec3 nn=texture(normalMap,uv+sceneJitter).xyz*2.-1.;float w=clamp(1.-dot(n,nn),0.,1.)*exp(-delta*4000.)*fusion;sum+=texture(source,uv).rgb*w;weights+=w;}color=sum/weights;}
if(fixedLens.y>0.)color=gatherLens(color,depthAt(texcoord),fixedLens.x,fixedLens.y);
if (windshieldOptions.x > 0.001 || windshieldWiper >= 0.0) {
    vec4 wet = windshieldFlow(vec2(texcoord.x, 1.0 - texcoord.y));
    if (wet.z > 0.001) {
        vec3 direct = textureLod(source, texcoord, 0.0).rgb;
        vec3 refracted = textureLod(source, texcoord - wet.xy * vec2(1.0, -1.0), 0.0).rgb;
        color = max(vec3(0.0), color + (refracted - direct) * min(0.86, wet.z));
        color *= 1.0 - wet.z * 0.035;
    }
    color *= 1.0 - 0.86 * wet.w;
}
if(bloomStrength>0.){
 vec2 radius=pixel*max(.75,1./(1080.*pixel.y));
 color+=lensDiffusion(texcoord,radius,bloomTier)*bloomStrength;
}
if(lensFlareCount>0)color+=lensArtifacts(texcoord);
float exposure=exp2(exposureEV)*(autoExposure!=0?texture(exposureMap,vec2(.5)).r:1.);if(localExposure>0.){
 // Each mip-2 tap already integrates a tile. Reuse the center and
 // use four wider taps to match the second moment of the old 3x3 filter.
 vec2 globalMeter=textureLod(luminanceMap,vec2(.5),7.).rg;
 vec2 centerMeter=textureLod(luminanceMap,texcoord,2.).rg;
 float globalLog=globalMeter.x/max(globalMeter.y,.00001);
 float localLog=centerMeter.x/max(centerMeter.y,.00001),weights=1.;
 float depth=texture(depthMap,texcoord+sceneJitter).r,linearDepth=1./max(.00001,1.-depth);
 float falloff=1./max(1.,linearDepth*.08);
 const vec2 taps[4]=vec2[](vec2(1,0),vec2(-1,0),vec2(0,1),vec2(0,-1));
 for(int i=0;i<4;i++){
  vec2 uv=clamp(texcoord+taps[i]*(1.174/32.),vec2(0),vec2(1));
  vec2 meter=textureLod(luminanceMap,uv,2.).rg;
  float other=texture(depthMap,uv+sceneJitter).r,otherDepth=1./max(.00001,1.-other);
  float w=.9744*exp(-abs(otherDepth-linearDepth)*falloff);
  localLog+=meter.x/max(meter.y,.00001)*w;weights+=w;
 }
 float deltaEV=(globalLog-localLog/max(weights,.00001))*1.442695;
 float correction=clamp(deltaEV,-2.,2.);
 if(refinedMeter!=0){
  // Let local adaptation open midtone shadows, without lifting blacks,
  // dimming neon cores or imprinting the sky onto dark windows.
  float y=exposure*dot(color,vec3(.2126,.7152,.0722));
  float response=smoothstep(.001,.016,y)*(1.-smoothstep(.22,1.65,y));
  correction=clamp(deltaEV,-.55,1.36)*response;
 }
 exposure*=exp2(correction*localExposure);
}
float lensTransmission=1.-vignette*smoothstep(.26,.70,length(texcoord-.5));
outputColor=vec4(sceneToDisplay(color*lensTransmission,toneMapper,exposure,contrast,saturation,temperature,daylightGrade.xyz,daylightGrade.w),1.0);
}
)GLSL";
inline const char *copyFragment = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;void main(){color=texture(source,texcoord);})GLSL";
inline const char *fxaaFragment = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;uniform vec2 pixel;
void main(){
 vec3 nw=texture(source,texcoord+vec2(-1,-1)*pixel).rgb;
 vec3 ne=texture(source,texcoord+vec2(1,-1)*pixel).rgb;
 vec3 sw=texture(source,texcoord+vec2(-1,1)*pixel).rgb;
 vec3 se=texture(source,texcoord+vec2(1,1)*pixel).rgb;
 vec3 m=texture(source,texcoord).rgb;
 const vec3 lum=vec3(.299,.587,.114);
 float a=dot(nw,lum),b=dot(ne,lum),c=dot(sw,lum),d=dot(se,lum),e=dot(m,lum);
 float lo=min(e,min(min(a,b),min(c,d))),hi=max(e,max(max(a,b),max(c,d)));
 float threshold=max(.024,hi*.105);
 float weight=smoothstep(.70*threshold,1.35*threshold,hi-lo);
 if(weight<=0.){color=vec4(m,1);return;}
 vec2 slope=vec2(c+d-a-b,a+c-b-d);
 float reduce=max((a+b+c+d)*.03125,.0078125);
 vec2 dir=clamp(slope/(min(abs(slope.x),abs(slope.y))+reduce),vec2(-8),vec2(8))*pixel;
 vec3 A=.5*(texture(source,texcoord-dir/6.).rgb+texture(source,texcoord+dir/6.).rgb);
 vec3 B=A*.5+.25*(texture(source,texcoord-dir*.5).rgb+texture(source,texcoord+dir*.5).rgb);
 float l=dot(B,lum);
 vec3 filtered=l<lo||l>hi?A:B;
 // Only soften stair steps. Preserve axis-aligned silhouettes and thin
 // lines with opposing gradients, using the existing four corner samples.
 float diagonal=min(abs(slope.x),abs(slope.y))/(.02+max(abs(slope.x),abs(slope.y)));
 float stair=smoothstep(.18,.64,diagonal)*smoothstep(.20,.53,abs(.25*(a+b+c+d)-e)/(hi-lo));
 filtered=mix(filtered,.25*(nw+ne+sw+se),.18*stair);
 color=vec4(mix(m,filtered,weight),1);
}
)GLSL";
inline const char *uiVertex = R"GLSL(#version 460 core
layout(location=0)in vec2 position;layout(location=1)in vec4 color;out vec4 tint;void main(){gl_Position=vec4(position.x/640.-1.,1.-position.y/360.,0,1);tint=color;})GLSL";
inline const char *uiFragment = R"GLSL(#version 460 core
in vec4 tint;out vec4 color;void main(){color=tint;})GLSL";
inline const char *tessVertex = R"GLSL(#version 460 core
layout(location=0)in vec3 position;void main(){gl_Position=vec4(position,1);})GLSL";
inline const char *tessControl = R"GLSL(#version 460 core
layout(vertices=4)out;uniform float tessLevel;uniform vec2 tileOrigin,cameraXZ;float level(vec2 p){return max(1.,round(tessLevel/(1.+length(p+tileOrigin-cameraXZ)/90.)));}void main(){gl_out[gl_InvocationID].gl_Position=gl_in[gl_InvocationID].gl_Position;if(gl_InvocationID==0){vec2 a=gl_in[0].gl_Position.xz,b=gl_in[1].gl_Position.xz,c=gl_in[2].gl_Position.xz,d=gl_in[3].gl_Position.xz;gl_TessLevelOuter[0]=level((a+d)*.5);gl_TessLevelOuter[1]=level((a+b)*.5);gl_TessLevelOuter[2]=level((b+c)*.5);gl_TessLevelOuter[3]=level((d+c)*.5);gl_TessLevelInner[0]=max(gl_TessLevelOuter[1],gl_TessLevelOuter[3]);gl_TessLevelInner[1]=max(gl_TessLevelOuter[0],gl_TessLevelOuter[2]);}})GLSL";
inline const char *tessEvaluation = R"GLSL(#version 460 core
uniform vec3 cameraDepthPlane;
invariant gl_Position;layout(quads,equal_spacing,ccw)in;uniform float windStrength,windTime;uniform vec3 windVector;uniform mat4 vp,previousVP,view,previousView;uniform sampler2D heightMap;uniform vec2 tileOrigin;uniform vec4 terrainTint;out vec3 N;out vec3 P,L;out vec4 tint;out vec2 texcoord;out vec4 currentClip,previousClip;out vec2 linearDepths;flat out ivec2 panelDamage;
float height(vec2 local){vec2 size=vec2(textureSize(heightMap,0));vec2 uv=(clamp(local/32.,vec2(0),vec2(1))*(size-1.)+.5)/size;return textureLod(heightMap,uv,0.).r;}
void main(){vec2 a=mix(gl_in[0].gl_Position.xz,gl_in[1].gl_Position.xz,gl_TessCoord.x),b=mix(gl_in[3].gl_Position.xz,gl_in[2].gl_Position.xz,gl_TessCoord.x),local=mix(a,b,gl_TessCoord.y);float h=height(local);L=P=vec3(tileOrigin.x+local.x,h,tileOrigin.y+local.y);float dx=height(local+vec2(.25,0))-height(local-vec2(.25,0)),dz=height(local+vec2(0,.25))-height(local-vec2(0,.25));N=normalize(vec3(-dx,.5,-dz));texcoord=P.xz*.125;tint=terrainTint;panelDamage=ivec2(-1,0);currentClip=vp*vec4(P,1);previousClip=previousVP*vec4(P,1);linearDepths=vec2(-(previousView*vec4(P,1)).z,-(view*vec4(P,1)).z);gl_Position=currentClip;
if(cameraDepthPlane.z>0.)gl_Position.z=fma(currentClip.w,cameraDepthPlane.x,cameraDepthPlane.y);
})GLSL";
} // namespace rf::gfx::shader
