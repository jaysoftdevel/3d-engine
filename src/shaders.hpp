#pragma once
#include <string>
#include "procedural_shader.hpp"
#include "lighting_shaders.hpp"
#include "virtual_texture_shader.hpp"
#include "refraction_shader.hpp"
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
vec3 damagedPanel(vec3 point,float handle,float brittle,inout vec3 normal,out vec4 surface) {
    surface=vec4(0.,0.,0.,brittle);
    vec3 result=point;
    int first=int(-handle)-1;
    int count=int(texelFetch(panelMarks,first).x);
    for(int i=0;i<count;++i) {
        int index=first+1+3*i;
        vec4 sphere=texelFetch(panelMarks,index);
        vec3 relative=point-sphere.xyz;
        float inverseRadiusSquared=1./(sphere.w*sphere.w);
        float falloff=1.-dot(relative,relative)*inverseRadiusSquared;
        if(falloff<=0.) continue;
        vec4 impact=texelFetch(panelMarks,index+1);
        result+=impact.xyz*(falloff*falloff);
        vec3 gradient=relative*(-4.*falloff*inverseRadiusSquared);
        normal=normal*(1.+dot(gradient,impact.xyz))-gradient*dot(normal,impact.xyz);
        float coverage=impact.w*falloff;
        if(coverage>surface.z) {
            vec3 axis=texelFetch(panelMarks,index+2).xyz;
            vec3 lateral=cross(axis,impact.xyz);
            float width=length(lateral);
            lateral=width>1e-5?lateral/width:normalize(cross(axis,abs(axis.y)<.8?vec3(0,1,0):vec3(1,0,0))+vec3(.00001,0,0));
            surface.xyz=vec3(dot(relative,axis),dot(relative,lateral),coverage);
        }
    }
    return result;
}
)GLSL";
inline const char* panelScratches=R"GLSL(
float panelWear(vec4 mark,inout vec3 base,inout float rough,inout float metal,inout float opacity) {
    if(mark.z<=.001) return 0.;
    vec2 p=mark.xy;
    float mask=clamp(mark.z,0.,1.);
    if(mark.w>.5) {
        float angle=atan(p.y,p.x+.00001);
        float radius=length(p);
        float ray=abs(sin(angle*5.+sin(angle*9.)*.19+radius*3.));
        float branch=abs(sin(radius*(64.+8.*sin(angle*6.))+sin(angle*10.)*.56));
        float cracks=max(1.-smoothstep(.013,.13,ray),(1.-smoothstep(.01,.16,branch))*.57)*mask;
        base=mix(base,vec3(.62,.73,.77),min(.81,cracks*1.23));
        rough=mix(rough,.59,cracks*.86);
        opacity=max(opacity,cracks*.75);
        return cracks;
    }
    float band=p.y+.0057*sin(p.x*28.)+.0027*sin(p.x*81.);
    float fine=abs(sin(band*383.));
    float coarse=abs(sin((band-.019*sin(p.x*13.))*89.));
    float fade=1.-smoothstep(.002,.009,fwidth(band));
    float drag=smoothstep(.12,.75,.62+.32*sin(p.x*33.+band*108.));
    float scratches=max((1.-smoothstep(.04,.27,fine))*fade,(1.-smoothstep(.04,.21,coarse))*.68)*drag;
    float cut=min(abs(band+.018),min(abs(band-.007),abs(band-.038)));
    float streak=(1.-smoothstep(.0012,.0058+min(.003,fwidth(band)),cut))*
        (1.-smoothstep(.20,.66,abs(p.x)));
    scratches=max(scratches,streak*.94);
    base=mix(base,base*vec3(.34,.37,.39),mask*.61);
    base=mix(base,vec3(.44,.451,.436),scratches*mask*.98);
    rough=mix(rough,.83,mask*.78);
    metal=mix(metal,.32,scratches*mask*.75);
    return mask;
}
)GLSL";
inline const std::string meshVertex = std::string(R"GLSL(#version 330 core
layout(location=0)in vec3 position;layout(location=1)in vec3 normal;layout(location=2)in vec4 color;layout(location=3)in vec2 uv;
layout(location=4)in mat4 model;layout(location=8)in mat4 previousModel;layout(location=12)in vec4 instanceColor;
layout(location=13)in vec4 normalX;layout(location=14)in vec4 normalY;layout(location=15)in vec4 normalZ;
invariant gl_Position;uniform float windStrength,windTime;uniform vec3 windVector;uniform mat4 vp,previousVP,view,previousView;out vec3 N,P,L;out vec4 tint,currentClip,previousClip,panelSurface;out vec2 texcoord;out vec2 linearDepths;
)GLSL") + vertexWater + vertexTire + vertexPanelMarks + R"GLSL(
void main() {
    vec3 positionLocal=position,localNormal=normal;
    panelSurface=vec4(0.);
    if(normalX.w<0.) positionLocal=damagedPanel(position,normalX.w,normalY.w,localNormal,panelSurface);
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
        world.xz+=vec2(sin(dot(world.xz,vec2(.37,.21))+windTime*1.9),cos(dot(world.xz,vec2(.19,.28))+windTime*1.3))*windStrength*uv.y*uv.y;
        old.xz+=vec2(sin(dot(old.xz,vec2(.37,.21))+(windTime-.01667)*1.9),cos(dot(old.xz,vec2(.19,.28))+(windTime-.01667)*1.3))*windStrength*uv.y*uv.y;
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
    currentClip=vp*world;
    previousClip=previousVP*old;
    linearDepths=vec2(-(previousView*old).z,-(view*world).z);
    gl_Position=currentClip;
}
)GLSL";
// The depth pass applies the same world displacement as the color pass.
inline const std::string shadowVertex = std::string(R"GLSL(#version 330 core
layout(location=0)in vec3 position;layout(location=2)in vec4 color;layout(location=3)in vec2 uv;
layout(location=4)in mat4 model;layout(location=12)in vec4 instanceColor;
layout(location=13)in vec4 normalX;layout(location=14)in vec4 normalY;
invariant gl_Position;uniform mat4 vp;uniform float windStrength,windTime;out vec2 texcoord;out vec4 tint;flat out int instanceIndex;
)GLSL") + vertexWater + vertexTire + vertexPanelMarks + R"GLSL(
void main() {
    vec3 positionLocal=position,unusedNormal=vec3(0,1,0);
    vec4 unusedMark;
    if(normalX.w<0.) positionLocal=damagedPanel(position,normalX.w,normalY.w,unusedNormal,unusedMark);
    vec4 world=model*vec4(positionLocal,1);
    vec3 up;float stretch;
    if(normalX.w>0.) tireContact(world,model,normalX.w,normalY.w,up,stretch);
    if (windStrength!=0.) world.xz+=vec2(sin(dot(world.xz,vec2(.37,.21))+windTime*1.9),cos(dot(world.xz,vec2(.19,.28))+windTime*1.3))*windStrength*uv.y*uv.y;
    texcoord=uv;
    if (waterMotion!=0 && waveStrength>0.) {
        world.y+=wavesAt(world.xyz,windTime).x;
        texcoord+=waterUv(windTime);
    }
    gl_Position=vp*world;
    tint=color*instanceColor;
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
inline const std::string minimalFragment = std::string(R"GLSL(#version 330 core
in vec3 N,P;in vec4 tint,panelSurface;in vec2 texcoord;
uniform vec3 eye,sun,sunColor,skyColor,groundColor,emissive;uniform float sunIntensity,ambientIntensity,viewDistance,storm,fogDensity,roughness,metallic,textureScale,alphaCutoff,normalScale;
uniform sampler2D albedoMap,emissiveMap;uniform samplerBuffer lightData;uniform usamplerBuffer lightGrid,lightIndices;
uniform int textured,hasEmissive,textureProjection,alphaMode,doubleSided,localLightCount,lightGridWidth,physicalLighting;
layout(location=0)out vec4 color;
)GLSL") + grazingTransmission + lighting::reflectance + lighting::emitterShape + R"GLSL(
vec3 safe(vec3 v,vec3 fallback){float d=dot(v,v);return d>1e-12?v*inversesqrt(d):fallback;}
vec2 mapUV(){vec3 n=abs(N);return textureScale*(textureProjection==0?texcoord:n.y>=n.x&&n.y>=n.z?P.xz:n.x>=n.z?P.zy:P.xy);}
vec3 shade(vec3 base,vec3 n,vec3 v,vec3 l,vec3 highlight,float pr,float pm,float wrap){
 float cosine=dot(n,l);
 vec3 h=safe(v+highlight,n);
 float spec=pow(max(dot(n,h),0.),mix(8.,48.,1.-clamp(pr,0.,1.)));
 return base*mix(.31831,.18,clamp(pm,0.,1.))*wrappedDiffuse(cosine,wrap)+spec*(.025+.12*pm)*max(cosine,0.);
}
)GLSL" + proceduralSurfaceCode + panelScratches + R"GLSL(
void main(){vec2 uv=mapUV();vec4 base=tint;if(textured!=0)base*=texture(albedoMap,uv);if(alphaMode==1&&base.a<alphaCutoff)discard;vec3 n=safe(N,vec3(0,1,0));if(doubleSided!=0&&!gl_FrontFacing)n=-n;float pr=roughness,pm=metallic;if(surfaceKind!=0)proceduralSurface(base.rgb,n,pr,pm);panelWear(panelSurface,base.rgb,pr,pm,base.a);base.rgb=physicalReflectance(base.rgb,alphaMode);vec3 v=safe(eye-P,n),sunRay=safe(sun,n);vec3 lit=base.rgb*(physicalLighting!=0?vec3(0):mix(groundColor,skyColor,n.y*.5+.5)*ambientIntensity*.5)+shade(base.rgb,n,v,sunRay,sunRay,pr,pm,diffuseWrap)*sunColor*sunIntensity;
if(localLightCount>0){ivec2 tile=ivec2(gl_FragCoord.xy)/16;uvec2 range=texelFetch(lightGrid,tile.y*lightGridWidth+tile.x).rg;for(uint i=0u;i<128u;i++){if(i>=range.y)break;int index=int(texelFetch(lightIndices,int(range.x+i)).r)*lightTexels;vec4 a=texelFetch(lightData,index),b=texelFetch(lightData,index+1),c=texelFetch(lightData,index+2),d=texelFetch(lightData,index+3);vec3 delta=a.xyz-P;float dd=dot(delta,delta);if(dd>=a.w*a.w||dd<.000001)continue;float dist=sqrt(dd);vec3 l=delta/dist;float q=dd/(a.w*a.w),fall=max(1.-q*q,0.);float attenuation=d.z>.5?1./max(dd,d.w*d.w):fall*fall/(dd+1.);if(spotEmitter(d.y))attenuation*=smoothstep(c.w,d.x,dot(-l,safe(c.xyz,vec3(0,-1,0))));vec3 highlight=safe(emitterAlongRay(index,d.y,delta,reflect(-v,n)),l);lit+=shade(base.rgb,n,v,l,highlight,pr,pm,0.)*b.rgb*b.w*attenuation;}}
vec3 e=emissive*surfaceEmission();if(hasEmissive!=0)e*=texture(emissiveMap,uv).rgb;lit+=e;
float opacity=glassAlpha(base.a,alphaMode,n,v);
if(thinGlass(alphaMode)){
 vec3 ray=reflect(-v,n);
 vec3 reflected=mix(groundColor*.22,skyColor*.62,smoothstep(-.20,.29,ray.y))*ambientIntensity;
 lit=thinGlassColor(lit,reflected,clamp(base.a,0.,1.),thinGlassReflection(n,v),opacity);
}
float fog=smoothstep(viewDistance*.35,viewDistance*(1.-.55*storm),length(P-eye))*fogDensity;lit=mix(lit,mix(groundColor,skyColor,.65),clamp(fog,0.,1.));color=vec4(clamp(lit,vec3(0),vec3(60000)),alphaMode>=2?surfaceAlpha(opacity):1.);}
)GLSL";

inline const std::string sceneFragment = std::string(R"GLSL(#version 330 core
in vec3 N,P;in vec4 tint,currentClip,previousClip,panelSurface;in vec2 texcoord,linearDepths;
uniform vec3 eye,sun,sunColor,skyColor,groundColor,emissive,constantOrm;uniform float sunIntensity,ambientIntensity,roughness,metallic,viewDistance,storm,fogDensity,normalScale,alphaCutoff;
uniform sampler2D albedoMap,normalMap,ormMap,emissiveMap,brdfMap;uniform sampler2DShadow shadowPcf;uniform sampler3D materialNoise;uniform int textureProjection,lowestTextures;uniform float textureScale,macroVariation,clearcoat,clearcoatRoughness,environmentRotation,occlusionStrength;uniform samplerCube irradianceMap,environmentMap;
uniform float detailCellsPerMetre,indirectSpecular;uniform vec3 detailStrength;
uniform samplerBuffer lightData;uniform usamplerBuffer lightGrid,lightIndices;
uniform int physicalLighting,deferIndirect;
uniform int textured,hasNormal,hasOrm,hasEmissive,alphaMode,doubleSided,shadowQuality,receiveShadow,giMode,iblEnabled,localLightCount,lightGridWidth,reactive;
uniform mat4 lightVP,view;
#ifdef JSD_OIT
layout(location=0)out vec4 color;layout(location=1)out float reveal;vec4 normal,surface,motion,albedo,direct,reservoir;
#else
layout(location=0)out vec4 color;layout(location=1)out vec4 normal;layout(location=2)out vec4 surface;layout(location=3)out vec4 motion;layout(location=4)out vec4 albedo;layout(location=5)out vec4 direct;layout(location=6)out vec4 reservoir;
#endif
)GLSL") + grazingTransmission + lighting::refractedBackground + R"GLSL(
vec3 safeNormal(vec3 a,vec3 fallback){float len=dot(a,a);return len>1e-12?a*inversesqrt(len):fallback;}
vec3 brdf(vec3 base,vec3 n,vec3 v,vec3 l,float r,float metal){vec3 h=safeNormal(v+l,n);float nl=clamp(dot(n,l),0.,1.),nv=clamp(dot(n,v),.001,1.),nh=clamp(dot(n,h),0.,1.),vh=clamp(dot(v,h),0.,1.);float a=r*r,a2=a*a,d=nh*nh*(a2-1.)+1.,D=a2/max(3.14159265*d*d,1.e-10),k=(r+1.)*(r+1.)/8.;float G=nv/(nv*(1.-k)+k)*nl/max(nl*(1.-k)+k,.001);vec3 f0=mix(vec3(.04),base,metal),F=f0+(1.-f0)*pow(1.-vh,5.);return ((1.-F)*(1.-metal)*base/3.14159265+D*G*F/max(4.*nv*nl,.001))*nl;}
vec3 environmentDirection(vec3 d){float c=cos(-environmentRotation),s=sin(-environmentRotation);return vec3(c*d.x+s*d.z,d.y,-s*d.x+c*d.z);}
vec3 weights(vec3 n){vec3 w=pow(abs(n),vec3(5));return w/max(dot(w,vec3(1)),.001);}
vec4 mapped(sampler2D map){
 if(textureProjection==0)return texture(map,texcoord*textureScale);
 vec3 w=weights(normalize(N));
 if(lowestTextures!=0||max(w.x,max(w.y,w.z))>.998){
  vec2 uv=w.y>=w.x&&w.y>=w.z?P.xz:w.x>=w.z?P.zy:P.xy;
  return texture(map,uv*textureScale);
 }
 return texture(map,P.zy*textureScale)*w.x+texture(map,P.xz*textureScale)*w.y+texture(map,P.xy*textureScale)*w.z;
}
)GLSL" + virtualTextureCode + proceduralSurfaceCode + lighting::shadows + lighting::probes + lighting::ambient + lighting::surfaceFlags + lighting::reflectance + lighting::layers + lighting::emitterShape + lighting::direct + panelScratches + R"GLSL(
uniform float subsurface,subsurfaceRadius;uniform vec3 subsurfaceColor;
uniform int rtShadows;uniform sampler2D rtShadowMask;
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
 vec3 point=surfaceUV!=0?vec3(texcoord,0):surfaceWorld!=0?P:L;
 vec3 dx=dFdx(point),dy=dFdy(point);
 vec3 px=dFdx(P),py=dFdy(P);
 float coverage=1.-smoothstep(.28,.9,detailCellsPerMetre*max(length(dx),length(dy)));
 if(coverage<=0.)return;
 vec4 grain=texture(materialNoise,point*(detailCellsPerMetre/32.)+.231)-.5;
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
 vec4 baseColor=tint;
#ifdef JSD_VIRTUAL_MATERIAL
 prepareVirtualSurface(safeNormal(N,vec3(0,1,0)));
 baseColor*=virtualBlend(albedoMap,0.);
#else
 if(textured!=0)baseColor*=mapped(albedoMap);
#endif
 if(alphaMode==1&&baseColor.a<alphaCutoff)discard;
 vec3 base=baseColor.rgb,n=safeNormal(N,vec3(0,1,0));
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
 if(textureProjection!=0){
#ifdef JSD_VIRTUAL_MATERIAL
  vec3 w=vtWeights;
  vec3 nx=w.x>0.?virtualSample(normalMap,vtCoords[0],0.).xyz*2.-1.:vec3(0,0,1);
  vec3 ny=w.y>0.?virtualSample(normalMap,vtCoords[1],0.).xyz*2.-1.:vec3(0,0,1);
  vec3 nz=w.z>0.?virtualSample(normalMap,vtCoords[2],0.).xyz*2.-1.:vec3(0,0,1);
#else
  vec3 w=weights(n),nx=texture(normalMap,P.zy*textureScale).xyz*2.-1.,
       ny=texture(normalMap,P.xz*textureScale).xyz*2.-1.,nz=texture(normalMap,P.xy*textureScale).xyz*2.-1.;
#endif
  variance=max(0.,1.-dot(w,vec3(length(nx),length(ny),length(nz))));
  vec3 relief=vec3(0,nx.y,nx.x)*w.x+vec3(ny.x,0,ny.y)*w.y+vec3(nz.x,nz.y,0)*w.z;
  n=safeNormal(n+(relief-n*dot(n,relief))*normalScale,n);
 }else{
  vec3 dp1=dFdx(P),dp2=dFdy(P);vec2 duv1=dFdx(texcoord),duv2=dFdy(texcoord);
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
   vec3 sampleNormal=texture(normalMap,texcoord*textureScale).xyz*2.-1.;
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
orm.r=mix(1.,orm.r,occlusionStrength);
variance*=min(1.,normalScale*normalScale);
float r=clamp(sqrt(pow(roughness*orm.g,2.)+variance*.52),.06,1.),metal=clamp(metallic*orm.b,0.,1.);
if(surfaceKind!=0)proceduralSurface(base,n,r,metal);
applyMicroDetail(base,n,r);
materialLayers(base,r,metal,n,orm.a,variance);
coatAmount*=1.-.89*panelWear(panelSurface,base,r,metal,baseColor.a);
base=physicalReflectance(base,alphaMode);
// Pixel-sized changes in curvature can turn a specular lobe into an on/off highlight.
vec3 nx=dFdx(n),ny=dFdy(n);
float footprint=min(.082,(dot(nx,nx)+dot(ny,ny))*.23);
r=min(1.,sqrt(r*r+footprint));
coatRoughness=min(1.,sqrt(coatRoughness*coatRoughness+footprint*.76));
vec3 v=safeNormal(eye-P,n);
if(abs(anisotropy)>.001)layerFrame(n);
bool glass=thinGlass(alphaMode);
vec3 lit=glass?base*mix(groundColor,skyColor,n.y*.5+.5)*ambientIntensity*.38:
 deferIndirect!=0?vec3(0):indirectLighting(base,n,v,r,metal,P,orm.r,coatAmount,coatRoughness,indirectSpecular,false);
if(sunIntensity!=0.){
 vec3 l=normalize(sun);
 float sunVisibility=0.;

 if(dot(n,l)>-diffuseWrap){
  float visibility=shadow(geometricNormal);
  if(receiveShadow!=0 && shadowQuality==2 && visibility>.98 && linearDepths.y<16. && dot(geometricNormal,l)>.19)
   visibility=mix(contactVisibility(geometricNormal,l,.20,5),visibility,smoothstep(7.,16.,linearDepths.y));
  // Both paths describe visibility of the same emitter. Retain the darker estimate in their transition.
  if(rtShadows!=0 && receiveShadow!=0)
   visibility=min(visibility,texelFetch(rtShadowMask,ivec2(gl_FragCoord.xy),0).r);
  lit+=layeredBrdf(base,n,v,l,r,metal,diffuseWrap)*sunColor*sunIntensity*visibility;
  sunVisibility=visibility;
 }
 if(subsurface>0.){
  float facing=dot(n,l);
  // Wrap energy past the Lambert cutoff takes on the scattering tint; shadowed parts keep their terminator.
  float wrapped=max(0.,(facing+.35)/1.35)-max(facing,0.);
  vec3 scattered=subsurfaceColor*wrapped*max(sunVisibility,.15*step(.001,wrapped));
  // Light crossing a thin part leaves through the far side, attenuated more strongly in the shorter wavelengths.
  vec3 transmitted=vec3(0);
  if(facing<.2){
   float thickness=max(sunThickness(n),.004);
   transmitted=subsurfaceColor*exp(-thickness/(subsurfaceRadius*vec3(1.6,.9,.55)))*clamp(.2-facing,0.,1.);
  }
  lit+=base/3.14159265*(scattered+transmitted)*sunColor*sunIntensity*subsurface;
 }
}
vec3 local=localLighting(base,n,v,r,metal);
 // Pack the screen-space scattering parameters in the otherwise unused direct-light alpha: strength and radius, 5 bits each.
 float scatterCode=0.;
 if(subsurface>0.){float q=floor(clamp(subsurface,0.,1.)*31.+.5);if(q>0.)scatterCode=q*32.+floor(clamp(subsurfaceRadius/.25,0.,1.)*31.+.5);}
 direct=vec4(clamp(local,vec3(0),vec3(60000)),scatterCode);lit+=local;reservoir=reservoirResult;
vec3 e=emissive*surfaceEmission();if(hasEmissive!=0)e*=mapped(emissiveMap).rgb;lit+=e;
float opacity=glassAlpha(baseColor.a,alphaMode,geometricNormal,v);
vec3 refractedLight=vec3(0);bool refracted=false;
if(glass){
 vec3 ray=reflect(-v,n);
 vec3 reflected=probeSpecular(backgroundSpecular(ray,r),P,ray,r,probeWeights(P,true));
 lit=thinGlassColor(lit,reflected,clamp(baseColor.a,0.,1.),thinGlassReflection(geometricNormal,v),opacity);
 if(refraction!=0){refractedLight=refractedBackground(n,v,r);refracted=true;}
}
if(deferIndirect==0 && fogDensity>0.){
 float fog=smoothstep(viewDistance*.35,viewDistance*(1.-.55*storm),length(P-eye))*fogDensity;
 lit=mix(lit,mix(groundColor,skyColor,.65),clamp(fog,0.,1.));
}
// The snapshot already holds the scene the pane covers, so the pane replaces it instead of blending over it.
if(refracted)lit=lit*opacity+refractedLight*(1.-opacity);
color=vec4(clamp(lit,vec3(0),vec3(60000)),refracted?1.:alphaMode>=2?surfaceAlpha(opacity):1.);normal=vec4(n*.5+.5,coatRoughness);albedo=vec4(base,coatAmount);surface=vec4(r,metal,orm.r,packSurfaceFlags(indirectSpecular,reactive!=0||alphaMode>=2));motion=vec4(currentClip.xy/currentClip.w*.5-previousClip.xy/previousClip.w*.5,linearDepths);
#ifdef JSD_OIT
 {
  // Weighted blended OIT (McGuire and Bavoil 2013): depth-weighted premultiplied colour plus coverage.
  float a=clamp(color.a,0.,1.),z=max(linearDepths.y,.01);
  float weight=a*clamp(1./(1.e-5+pow(z/5.,2.)+pow(z/200.,6.)),1.e-3,30.);
  color=vec4(min(color.rgb,vec3(1024.))*a,a)*weight;reveal=a;
 }
#endif
}
)GLSL";
inline const char *shadowFragment = R"GLSL(#version 330 core
in vec2 texcoord;in vec4 tint;uniform sampler2D albedoMap;uniform int alphaMode,textured;uniform float alphaCutoff;
void main(){if(alphaMode==1){float a=tint.a;if(textured!=0)a*=texture(albedoMap,texcoord).a;if(a<alphaCutoff)discard;}}
)GLSL";
inline const char *fullscreen = R"GLSL(#version 330 core
out vec2 texcoord;void main(){texcoord=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(texcoord*2.-1.,0,1);})GLSL";
inline const char *aoFragment = R"GLSL(#version 330 core
in vec2 texcoord;out float value;uniform sampler2D depthMap,normalMap;uniform mat4 view;uniform vec4 projectionXY;uniform vec2 depthTerms;uniform int samples;uniform float radius;uniform vec4 sampleTable[48];
float viewZ(float d){return -depthTerms.y/(d*2.-1.+depthTerms.x);}
vec3 position(vec2 uv,float d){float z=viewZ(d);vec2 n=uv*2.-1.;return vec3(-z*(n.x+projectionXY.z)/projectionXY.x,-z*(n.y+projectionXY.w)/projectionXY.y,z);}
vec2 screenUV(vec3 q){return vec2(q.x*projectionXY.x+q.z*projectionXY.z,q.y*projectionXY.y+q.z*projectionXY.w)/-q.z*.5+.5;}
void main(){float d=texture(depthMap,texcoord).r;if(d>=.999999){value=1.;return;}vec3 p=position(texcoord,d),n=normalize(mat3(view)*(texture(normalMap,texcoord).xyz*2.-1.));vec3 basis=abs(n.y)<.9?vec3(0,1,0):vec3(1,0,0),t=normalize(cross(basis,n)),b=cross(n,t);float rotation=fract(sin(dot(gl_FragCoord.xy,vec2(12.9898,78.233)))*43758.5453)*6.28318,occ=0.;vec2 cs=vec2(cos(rotation),sin(rotation));for(int i=0;i<48;i++){if(i>=samples)break;vec4 e=sampleTable[i];vec3 dir=(t*cs.x+b*cs.y)*e.y+n*e.x;cs=vec2(cs.x*-.7373687228988248-cs.y*.6754904636562651,cs.y*-.7373687228988248+cs.x*.6754904636562651);vec3 q=p+dir*(radius*e.z);vec2 uv=screenUV(q);if(any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1))))continue;float actual=viewZ(texture(depthMap,uv).r);float range=smoothstep(0.,1.,radius/max(abs(p.z-actual),.001));occ+=(actual>=q.z+.025?1.:0.)*range;}value=clamp(1.-occ/float(samples)*1.5,0.,1.);})GLSL";
inline const char *aoBlur = R"GLSL(#version 330 core
in vec2 texcoord;out float value;uniform sampler2D source,depthMap;uniform vec2 direction;uniform vec2 depthTerms;
float linearDepth(vec2 uv){return depthTerms.y/(texture(depthMap,uv).r*2.-1.+depthTerms.x);}
void main(){float center=linearDepth(texcoord),sum=0.,weights=0.;for(int j=-3;j<=3;j++){vec2 uv=texcoord+direction*float(j);float weight=exp(-float(j*j)*.24)*exp(-abs(linearDepth(uv)-center)*8.);sum+=texture(source,uv).r*weight;weights+=weight;}value=sum/max(weights,.001);})GLSL";
inline const char *dofFragment = R"GLSL(#version 330 core
in vec2 texcoord;
out vec4 outputColor;
uniform sampler2D source,depthMap,focusMap;
uniform vec2 depthTerms,pixel;
uniform int autoFocus,physicalLens,samples;
uniform float focusDistance,aperture,maxBlur,lensFocalLength,lensFNumber,lensSensorHeight,imageHeight;

float depthAt(vec2 uv) {
    float deviceDepth=texture(depthMap,uv).r;
    return depthTerms.y/(deviceDepth*2.-1.+depthTerms.x);
}

void main() {
    vec3 center=texture(source,texcoord).rgb;
    float depth=depthAt(texcoord);
    float focus=autoFocus!=0?texelFetch(focusMap,ivec2(0),0).r:focusDistance;
    float difference=(depth-focus)/max(depth,.08);
    float scale=aperture*maxBlur;
    if (physicalLens!=0) {
        float denominator=max(lensFNumber*(focus-lensFocalLength)*lensSensorHeight,1e-7);
        scale=.5*lensFocalLength*lensFocalLength*imageHeight/denominator;
    }
    float radius=min(abs(difference)*scale,maxBlur);
    // In-focus pixels and subpixel circles require a single scene read.
    if (radius<.46 || samples<=0) {
        outputColor=vec4(center,1);
        return;
    }
    vec2 ray=vec2(.91,.414608);
    const mat2 turn=mat2(-.73737,.67549,-.67549,-.73737);
    float edge=max(.045,depth*.027);
    float nearBlur=float(difference<0.);
    float taps=float(samples);
    vec3 sum=center;
    float total=1.;
    for (int i=0;i<32;++i) {
        if (i>=samples) break;
        float ring=sqrt((float(i)+.5)/taps);
        vec2 uv=clamp(texcoord+ray*pixel*(radius*ring),pixel*.5,vec2(1)-pixel*.5);
        ray=turn*ray;
        float delta=depthAt(uv)-depth;
        float weight=smoothstep(-edge,-edge*.22,delta);
        // A strongly defocused foreground can soften its edge. A far blur
        // never borrows color from a nearer focused object.
        float across=mix(.44,.82,nearBlur*smoothstep(.65,2.7,radius));
        weight*=mix(1.,across,smoothstep(edge,edge*3.,delta));
        weight*=1.-.32*ring;
        sum+=texture(source,uv).rgb*weight;
        total+=weight;
    }
    outputColor=vec4(mix(center,sum/total,smoothstep(.46,.94,radius)),1);
})GLSL";
// Read the depth footprint once per vertex of the fullscreen triangle.
inline const char *tonemapVertex = R"GLSL(#version 330 core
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
inline const char *tonemapFragment = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 outputColor;uniform sampler2D source,depthMap,normalMap,bloomMap,exposureMap,luminanceMap;uniform vec2 pixel;uniform float fusion,bloomStrength,exposureEV,contrast,saturation,temperature,vignette,localExposure;uniform int toneMapper,autoExposure;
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
vec3 filmicCurve(vec3 x){const float A=.15,B=.50,C=.10,D=.20,E=.02,F=.30;return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F))-E/F;}
vec3 tonemap(vec3 x){if(toneMapper==3){const float whitePoint=11.2;return clamp(filmicCurve(x*2.)/filmicCurve(vec3(whitePoint)),0.,1.);}if(toneMapper==1)return x/(1.+x);if(toneMapper==2){float start=.76,desaturation=.15;float mn=min(x.r,min(x.g,x.b)),offset=mn<.08?mn-6.25*mn*mn:.04;x-=offset;float peak=max(x.r,max(x.g,x.b));if(peak<start)return x;float d=1.-start,newPeak=1.-d*d/(peak+d-start);x*=newPeak/peak;float g=1.-1./(desaturation*(peak-newPeak)+1.);return mix(x,vec3(newPeak),g);}return clamp((x*(2.51*x+.03))/(x*(2.43*x+.59)+.14),0.,1.);}
void main(){vec3 color=texture(source,texcoord).rgb;if(fusion>0.){float d=texture(depthMap,texcoord).r;vec3 n=texture(normalMap,texcoord).xyz*2.-1.;vec3 sum=color;float weights=1.;for(int i=0;i<4;i++){vec2 uv=texcoord+vec2(i==0?1:i==1?-1:0,i==2?1:i==3?-1:0)*pixel;float delta=abs(texture(depthMap,uv).r-d);vec3 nn=texture(normalMap,uv).xyz*2.-1.;float w=clamp(1.-dot(n,nn),0.,1.)*exp(-delta*4000.)*fusion;sum+=texture(source,uv).rgb*w;weights+=w;}color=sum/weights;}
if(bloomStrength>0.)color+=texture(bloomMap,texcoord).rgb*bloomStrength;
if(lensFlareCount>0)color+=lensArtifacts(texcoord);
float exposure=exp2(exposureEV)*(autoExposure!=0?texture(exposureMap,vec2(.5)).r:1.);if(localExposure>0.){
 vec2 globalMeter=textureLod(luminanceMap,vec2(.5),7.).rg;float globalLog=globalMeter.x/max(globalMeter.y,.00001),localLog=0.,weights=0.;
 float depth=texture(depthMap,texcoord).r,linearDepth=1./max(.00001,1.-depth);
 for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){
  vec2 uv=clamp(texcoord+vec2(x,y)/32.,vec2(0),vec2(1)),meter=textureLod(luminanceMap,uv,2.).rg;
  float other=texture(depthMap,uv).r,otherDepth=1./max(.00001,1.-other);
  float w=exp(-float(x*x+y*y)*.5-abs(otherDepth-linearDepth)/max(1.,linearDepth*.08));
  localLog+=meter.x/max(meter.y,.00001)*w;weights+=w;
 }
 float correction=clamp((globalLog-localLog/max(weights,.00001))*1.442695,-2.,2.);exposure*=exp2(correction*localExposure);
}color*=exposure*vec3(1.+temperature*.12,1.,1.-temperature*.12);color=tonemap(max(color,vec3(0)));float l=dot(color,vec3(.2126,.7152,.0722));color=mix(vec3(l),color,saturation);color=(color-.18)*contrast+.18;color*=1.-vignette*smoothstep(.15,.75,length(texcoord-.5));outputColor=vec4(pow(clamp(color,0.,1.),vec3(1./2.2)),1);}
)GLSL";
inline const char *copyFragment = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;void main(){color=texture(source,texcoord);})GLSL";
inline const char *fxaaFragment = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;uniform vec2 pixel;
void main(){vec3 nw=texture(source,texcoord+vec2(-1,-1)*pixel).rgb,ne=texture(source,texcoord+vec2(1,-1)*pixel).rgb,sw=texture(source,texcoord+vec2(-1,1)*pixel).rgb,se=texture(source,texcoord+vec2(1,1)*pixel).rgb,m=texture(source,texcoord).rgb;vec3 lum=vec3(.299,.587,.114);float a=dot(nw,lum),b=dot(ne,lum),c=dot(sw,lum),d=dot(se,lum),e=dot(m,lum);float lo=min(e,min(min(a,b),min(c,d))),hi=max(e,max(max(a,b),max(c,d)));if(hi-lo<max(.0312,hi*.125)){color=vec4(m,1);return;}vec2 dir=vec2(-((a+b)-(c+d)),(a+c)-(b+d));float reduce=max((a+b+c+d)*.03125,.0078125);float reciprocal=1./(min(abs(dir.x),abs(dir.y))+reduce);dir=clamp(dir*reciprocal,vec2(-8),vec2(8))*pixel;vec3 A=.5*(texture(source,texcoord+dir*(1./3.-.5)).rgb+texture(source,texcoord+dir*(2./3.-.5)).rgb);vec3 B=A*.5+.25*(texture(source,texcoord+dir*-.5).rgb+texture(source,texcoord+dir*.5).rgb);float l=dot(B,lum);color=vec4(l<lo||l>hi?A:B,1);})GLSL";
inline const char *uiVertex = R"GLSL(#version 330 core
layout(location=0)in vec2 position;layout(location=1)in vec4 color;out vec4 tint;void main(){gl_Position=vec4(position.x/640.-1.,1.-position.y/360.,0,1);tint=color;})GLSL";
inline const char *uiFragment = R"GLSL(#version 330 core
in vec4 tint;out vec4 color;void main(){color=tint;})GLSL";
inline const char *tessVertex = R"GLSL(#version 400 core
layout(location=0)in vec3 position;void main(){gl_Position=vec4(position,1);})GLSL";
inline const char *tessControl = R"GLSL(#version 400 core
layout(vertices=4)out;uniform float tessLevel;uniform vec2 tileOrigin,cameraXZ;float level(vec2 p){return max(1.,round(tessLevel/(1.+length(p+tileOrigin-cameraXZ)/90.)));}void main(){gl_out[gl_InvocationID].gl_Position=gl_in[gl_InvocationID].gl_Position;if(gl_InvocationID==0){vec2 a=gl_in[0].gl_Position.xz,b=gl_in[1].gl_Position.xz,c=gl_in[2].gl_Position.xz,d=gl_in[3].gl_Position.xz;gl_TessLevelOuter[0]=level((a+d)*.5);gl_TessLevelOuter[1]=level((a+b)*.5);gl_TessLevelOuter[2]=level((b+c)*.5);gl_TessLevelOuter[3]=level((d+c)*.5);gl_TessLevelInner[0]=max(gl_TessLevelOuter[1],gl_TessLevelOuter[3]);gl_TessLevelInner[1]=max(gl_TessLevelOuter[0],gl_TessLevelOuter[2]);}})GLSL";
inline const char *tessEvaluation = R"GLSL(#version 400 core
invariant gl_Position;layout(quads,equal_spacing,ccw)in;uniform float windStrength,windTime;uniform vec3 windVector;uniform mat4 vp,previousVP,view,previousView;uniform sampler2D heightMap;uniform vec2 tileOrigin;uniform vec4 terrainTint;out vec3 N;out vec3 P,L;out vec4 tint;out vec2 texcoord;out vec4 currentClip,previousClip,panelSurface;out vec2 linearDepths;
float height(vec2 local){vec2 size=vec2(textureSize(heightMap,0));vec2 uv=(clamp(local/32.,vec2(0),vec2(1))*(size-1.)+.5)/size;return textureLod(heightMap,uv,0.).r;}
void main(){vec2 a=mix(gl_in[0].gl_Position.xz,gl_in[1].gl_Position.xz,gl_TessCoord.x),b=mix(gl_in[3].gl_Position.xz,gl_in[2].gl_Position.xz,gl_TessCoord.x),local=mix(a,b,gl_TessCoord.y);float h=height(local);L=P=vec3(tileOrigin.x+local.x,h,tileOrigin.y+local.y);float dx=height(local+vec2(.25,0))-height(local-vec2(.25,0)),dz=height(local+vec2(0,.25))-height(local-vec2(0,.25));N=normalize(vec3(-dx,.5,-dz));texcoord=P.xz*.125;tint=terrainTint;panelSurface=vec4(0);currentClip=vp*vec4(P,1);previousClip=previousVP*vec4(P,1);linearDepths=vec2(-(previousView*vec4(P,1)).z,-(view*vec4(P,1)).z);gl_Position=currentClip;})GLSL";
} // namespace rf::gfx::shader
