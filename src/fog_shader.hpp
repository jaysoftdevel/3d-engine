#pragma once
#include <string>
#include "shadow_sampling.hpp"
#include "light_distribution_shader.hpp"
namespace rf::gfx::lighting {
inline constexpr char heightDensity[]=R"GLSL(
float heightPrimitive(float x){
 return exp(clamp(x,-12.,4.))+exp(-12.)*min(x+12.,0.)+exp(4.)*max(x-4.,0.);
}
float averageHeightDensity(float start,float end){
 float span=start-end;
 return abs(span)<.005?exp(clamp((start+end)*.5,-12.,4.)):
  max(0.,(heightPrimitive(start)-heightPrimitive(end))/span);
}
// The long column above the road picks up pale marine haze. Higher
// rooflines receive bluer molecular light. The short forward lobe is
// independent of opacity so even a wet street keeps its local contrast.
vec3 aerialRadiance(vec3 ray,vec3 solar,vec3 horizonColor,vec3 lightColor){
 float low=1.-smoothstep(.015,.32,abs(ray.y));
 float mu=clamp(dot(ray,solar),-1.,1.);
 float forward=1./(1.+11.*(1.-mu));
 float day=smoothstep(-.14,.24,solar.y);
 float twilight=1.-smoothstep(.09,.40,solar.y);
 vec3 veil=mix(vec3(.84,.98,1.10),vec3(1.43,1.20,1.11),low);
 vec3 sky=horizonColor*mix(vec3(1.05,1.13,1.19),veil,day);
 return sky+lightColor*(.055+forward*(.37+.24*low+.13*twilight));
}
)GLSL";
// Transparent surfaces are evaluated at their own world position. Additive emitters only lose transmission.
inline const std::string layerFog=std::string(R"GLSL(
uniform int layerFogMode;
uniform vec2 layerHazeRange;
uniform float layerHazeDensity;
uniform vec4 layerAir; // extinction, reference height, inverse scale height, aerial extension
uniform vec3 layerHazeColor,layerNearFogColor,layerNearSunColor,layerHorizon,layerSun,layerSunColor;
)GLSL")+heightDensity+R"GLSL(
vec3 fogLayer(vec3 radiance,vec3 delta,float eyeHeight,bool additive){
 if(layerFogMode==0)return radiance;
 float distance=length(delta);
 if(layerFogMode==1){
  float opacity=clamp(smoothstep(layerHazeRange.x,layerHazeRange.y,distance)*layerHazeDensity,0.,1.);
  return radiance*(1.-opacity)+(additive?vec3(0):layerHazeColor*opacity);
 }
 if(distance<.0001)return radiance;
 float start=(layerAir.y-eyeHeight)*layerAir.z, travel=delta.y*layerAir.z;
 float nearDistance=layerFogMode==3?min(distance,160.):0.;
 float middle=start-travel*(nearDistance/distance);
 float farDistance=distance-nearDistance;
 if(layerAir.w>0. && farDistance>0.){
  float opacity=1.-exp(-clamp(layerAir.x*farDistance*averageHeightDensity(middle,start-travel),0.,12.));
  vec3 scatter=aerialRadiance(delta/distance,layerSun,layerHorizon,layerSunColor);
  radiance=radiance*(1.-opacity)+(additive?vec3(0):scatter*opacity);
 }
 if(nearDistance>0.){
  float opacity=1.-exp(-clamp(layerAir.x*nearDistance*averageHeightDensity(start,middle),0.,12.));
  float phase=.9375/(12.56637*pow(max(.01,1.0625-.5*dot(delta/distance,layerSun)),1.5));
  radiance=radiance*(1.-opacity)+(additive?vec3(0):(layerNearFogColor+layerNearSunColor*phase)*opacity);
 }
 return radiance;
}
)GLSL";
inline const std::string volumeFog=std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D depthMap;uniform sampler2DShadow fogShadowPcf;
uniform mat4 invVP,shadowMatrices[4];uniform vec3 eye,sun,sunColor,ambientColor,airAlbedo;
uniform float density,falloff,intensity,time;uniform int steps,cascadeCount,volumeCount,lightCount;
uniform vec4 shadowSplits,shadowBlendStarts;uniform vec3 cameraForward;
uniform float fogReferenceHeight;
uniform vec4 volumePosition[8],volumeExtent[8],volumeColor[8],volumeEmission[8],volumeVelocity[8];
uniform vec4 fogLightPosition[12],fogLightColor[12],fogLightDirection[12],fogLightCone[12];
uniform vec3 fogLightSpan[12],fogLightCrossSpan[12];
uniform mat4 localShadowMatrices[4];uniform int fogLightShadow[12];uniform vec4 localShadowBlend;
)GLSL")+heightDensity+shadowAtlasAddressing+lightDistribution+R"GLSL(
float lampVisibility(int j,vec3 p){int slot=fogLightShadow[j];if(slot<0)return 1.;
 vec4 q=localShadowMatrices[slot]*vec4(p,1);
 if(q.w<=0.)return 1.;
 vec3 uv=q.xyz/q.w*.5+.5;
 vec2 atlasSize=vec2(textureSize(fogShadowPcf,0));
 float margin=shadowTileMargin(uv.xy,atlasSize);
 if(margin<=1.5||uv.z<=0.||uv.z>=1.)return 1.;
 vec2 tile=shadowTileOrigin(slot+4),sampleUV=shadowTileTap(tile+uv.xy*shadowTileExtent,tile,1./atlasSize);
 float farPlane=fogLightPosition[j].w,nearPlane=.05;
 float depthBias=.025*nearPlane*farPlane/(max(farPlane-nearPlane,.001)*max(q.w*q.w,.0025));
 float visible=texture(fogShadowPcf,vec3(sampleUV,uv.z-depthBias));
 return mix(1.,visible,localShadowBlend[slot]*smoothstep(1.5,4.,margin));
}
float hash(ivec3 p){uvec3 q=uvec3(p)*1664525u+1013904223u;q.x+=q.y*q.z;q.y+=q.z*q.x;q.z+=q.x*q.y;q^=q>>16u;return float((q.x^q.y^q.z)>>8u)/16777216.;}
float field(vec3 p){ivec3 c=ivec3(floor(p));vec3 f=fract(p);f=f*f*(3.-2.*f);float a=mix(hash(c),hash(c+ivec3(1,0,0)),f.x),b=mix(hash(c+ivec3(0,1,0)),hash(c+ivec3(1,1,0)),f.x),d=mix(hash(c+ivec3(0,0,1)),hash(c+ivec3(1,0,1)),f.x),e=mix(hash(c+ivec3(0,1,1)),hash(c+ivec3(1,1,1)),f.x);return mix(mix(a,b,f.y),mix(d,e,f.y),f.z);}
float phase(float cosine,float g){return (1.-g*g)/(12.56637*pow(max(.01,1.+g*g-2.*g*cosine),1.5));}
bool sunFogSample(int c,vec3 p,out float visible,out float margin){
 vec4 q=shadowMatrices[c]*vec4(p,1);vec3 uv=q.xyz/q.w*.5+.5;
 vec2 atlasSize=vec2(textureSize(fogShadowPcf,0));
 margin=shadowTileMargin(uv.xy,atlasSize);
 if(margin<=1.5||uv.z<=.001||uv.z>=.999)return false;
 vec2 tile=shadowTileOrigin(c),sampleUV=shadowTileTap(tile+uv.xy*shadowTileExtent,tile,1./atlasSize);
 mat4 m=shadowMatrices[c];
 float depthBias=.055*.5*length(vec3(m[0].z,m[1].z,m[2].z));
 visible=mix(.03,1.,texture(fogShadowPcf,vec3(sampleUV,uv.z-depthBias)));
 return true;
}
float visibility(vec3 p){
 if(cascadeCount==0)return 1.;
 float depth=dot(p-eye,cameraForward);
 for(int c=0;c<cascadeCount;c++){
  if(depth>=shadowSplits[c])continue;
  float visible,margin;
  if(!sunFogSample(c,p,visible,margin))continue;
  float blend=smoothstep(shadowBlendStarts[c],shadowSplits[c],depth);
  blend=max(blend,1.-smoothstep(1.5,4.,margin));
  if(blend>0.){
   if(c==cascadeCount-1)return mix(visible,1.,blend);
   float farther,farMargin;
   if(sunFogSample(c+1,p,farther,farMargin))visible=mix(visible,farther,blend);
  }
  return visible;
 }
 return 1.;
}
void main(){float depth=texture(depthMap,texcoord).r;vec4 q=invVP*vec4(texcoord*2.-1.,depth*2.-1.,1);
 vec3 delta=q.xyz/q.w-eye;float distance=min(length(delta),160.),stepSize=distance/float(steps);vec3 ray=normalize(delta),sum=vec3(0);float trans=1.;
 vec3 invRay=(vec3(greaterThanEqual(ray,vec3(0.)))*2.-1.)/max(abs(ray),vec3(.000001));
 float solarCosine=dot(ray,normalize(sun));
 float forwardPhase=phase(solarCosine,.76);
 float aerosol=.20+.11*(1.-smoothstep(.035,.46,sun.y));
 vec2 intersections[8];
 for(int j=0;j<8;j++){if(j>=volumeCount)break;
  vec3 offset=volumePosition[j].xyz-eye,extent=volumeExtent[j].xyz;
  vec3 lo=(offset-extent)*invRay,hi=(offset+extent)*invRay;
  vec3 entry=min(lo,hi),exit=max(lo,hi);
  intersections[j]=vec2(max(entry.x,max(entry.y,entry.z)),min(exit.x,min(exit.y,exit.z)));
 }
 for(int i=0;i<64;i++){if(i>=steps||trans<.004)break;
  float from=float(i)*stepSize,to=from+stepSize,mid=(from+to)*.5;
  vec3 p=eye+ray*mid;
  float start=(fogReferenceHeight-eye.y-from*ray.y)*falloff;
  float end=(fogReferenceHeight-eye.y-to*ray.y)*falloff;
  float sigma=density*averageHeightDensity(start,end);vec3 tint=airAlbedo*sigma,emission=vec3(0);float g=.25,weightedG=g*sigma;
  float evaluatedAt=sigma*mid;
  for(int j=0;j<8;j++){if(j>=volumeCount)break;
   float enter=max(from,intersections[j].x),leave=min(to,intersections[j].y);
   if(leave<=enter)continue;
   float sampleDistance=(enter+leave)*.5;
   vec3 samplePoint=eye+ray*sampleDistance;
   vec3 offset=abs((samplePoint-volumePosition[j].xyz)/volumeExtent[j].xyz);
   float edge=smoothstep(0.,.25,min(1.-offset.x,min(1.-offset.y,1.-offset.z)));if(edge<=0.)continue;
   vec3 samplePosition=(samplePoint-volumeVelocity[j].xyz*time)*volumeEmission[j].w;
   float turbulent=.3+.9*field(samplePosition)+.3*field(samplePosition*2.13+vec3(29,7,43));
   float amount=volumeExtent[j].w*edge*turbulent*(leave-enter)/stepSize;
   sigma+=amount;tint+=volumeColor[j].rgb*amount;evaluatedAt+=sampleDistance*amount;
   emission+=volumeEmission[j].rgb*amount;weightedG+=volumeColor[j].w*amount;
  }
  if(sigma<=.0000001)continue;vec3 albedo=tint/sigma;g=clamp(weightedG/sigma,-.85,.85);
  p=eye+ray*(evaluatedAt/sigma);
  vec3 incoming=ambientColor;
  if(intensity>0.)incoming+=sunColor*intensity*mix(phase(solarCosine,g),forwardPhase,aerosol)*visibility(p);
  for(int j=0;j<12;j++){if(j>=lightCount)break;vec4 a=fogLightPosition[j],b=fogLightColor[j],c=fogLightDirection[j],d=fogLightCone[j];int shape=int(d.y);
   vec3 l=receiverToLight(shape,a.xyz-p,c.xyz);float correction=1.;
   if(isRibbonLight(shape))l=ribbonReceiverVector(shape,l,c.xyz,fogLightSpan[j],fogLightCrossSpan[j],correction);
   float dd=dot(l,l);
   if((a.w>0. && dd>=a.w*a.w)||dd<=0.)continue;
   float dist=sqrt(dd),attenuation;
   if((shape&32)!=0)attenuation=correction*punctualAttenuation(shape,dd,a.w);
   else{
    float range=max(1.-pow(dist/a.w,4.),0.);
    attenuation=d.z>.5?range*range/max(dd,d.w*d.w):range*range/(dd+1.);
   }
   attenuation*=lightAngularWeight(shape,-l/dist,c.xyz,d.x,c.w,dd,a.w);
   if(attenuation<=0.)continue;
   incoming+=b.rgb*b.w*attenuation*phase(dot(ray,l/dist),g)*lampVisibility(j,p);
  }
  // Keep the low-density end of a lit mist plume when 1-exp(-x)
  // would suffer cancellation over a short ray segment.
  float optical=min(20.,sigma*stepSize);
  float opacity=optical<.01?optical*(1.-optical*(.5-optical/6.)):1.-exp(-optical);
  sum+=trans*opacity*(albedo*incoming+emission/sigma);
  trans*=1.-opacity;
 }color=vec4(clamp(sum,vec3(0),vec3(60000)),trans);
})GLSL";
inline const std::string aerialCode=std::string(R"GLSL(
uniform mat4 aerialInvVP;
uniform vec3 aerialEye,aerialHorizon,aerialSun,aerialSunColor;
uniform float extinction,referenceHeight,scaleHeight,aerialStart,skyInfluence;
)GLSL")+heightDensity+R"GLSL(
vec3 aerialPerspective(vec3 source,vec2 uv,float depth){
 if(extinction<=0.)return source;
 vec4 world=aerialInvVP*vec4(uv*2.-1.,depth*2.-1.,1.);
 vec3 delta=world.xyz/world.w-aerialEye;
 float distance=length(delta);
 if(distance<=aerialStart)return source;
 vec3 direction=delta/distance;
 float startHeight=aerialEye.y+aerialStart*direction.y;
 float endOffset=(distance-aerialStart)*direction.y/scaleHeight;
 float start=(referenceHeight-startHeight)/scaleHeight,end=start-endOffset;
 float column=averageHeightDensity(start,end)*(distance-aerialStart);
 float opacity=1.-exp(-clamp(extinction*column,0.,12.));
 if(depth>=.999999)opacity*=skyInfluence;
 return mix(source,aerialRadiance(direction,aerialSun,aerialHorizon,aerialSunColor),opacity);
}
)GLSL";
inline const std::string aerialFragment=std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,depthMap;
)GLSL")+aerialCode+R"GLSL(
void main(){color=vec4(aerialPerspective(texture(source,texcoord).rgb,texcoord,texture(depthMap,texcoord).r),1.);}
)GLSL";
inline const char* distanceHaze=R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,depthMap;
uniform mat4 invVP;uniform vec3 eye,hazeColor;uniform float density;uniform vec2 range;
void main(){
 color=texture(source,texcoord);
 float depth=texture(depthMap,texcoord).r;
 if(depth>=.999999)return;
 vec4 point=invVP*vec4(texcoord*2.-1.,depth*2.-1.,1.);
 float opacity=clamp(smoothstep(range.x,range.y,length(point.xyz/point.w-eye))*density,0.,1.);
 color.rgb=mix(color.rgb,hazeColor,opacity);
}
)GLSL";
inline const std::string fogComposite=std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,scattering,depthMap;uniform vec2 depthTerms;
)GLSL")+aerialCode+R"GLSL(
float linearDepth(vec2 uv){float d=texture(depthMap,uv).r;return depthTerms.y/(d*2.-1.+depthTerms.x);}
void main(){
 // Compare depth at each actual low-resolution ray before filtering.
 // Sampling a bilinear fog tap first leaks bright sky across car edges.
 ivec2 dims=textureSize(scattering,0);
 vec2 at=texcoord*vec2(dims)-.5;
 ivec2 origin=ivec2(floor(at+.5));
 float center=linearDepth(texcoord),weights=0.;
 vec4 total=vec4(0);
 for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){
  ivec2 tap=origin+ivec2(x,y);
  vec2 offset=vec2(tap)-at;
  float spatial=max(0.,1.-dot(offset,offset)/2.25);
  tap=clamp(tap,ivec2(0),dims-1);
  vec2 uv=(vec2(tap)+.5)/vec2(dims);
  float difference=abs(linearDepth(uv)-center);
  float weight=spatial*spatial*exp(-difference/max(.05,center*.015));
  total+=texelFetch(scattering,tap,0)*weight;weights+=weight;
 }
 // Subpixel geometry can have no matching low-resolution ray. Fade to
 // unit transmission there to avoid a black fringe.
 vec4 fog=mix(vec4(0,0,0,1),total/max(weights,.00001),smoothstep(0.,.04,weights));
 vec3 background=aerialPerspective(texture(source,texcoord).rgb,texcoord,texture(depthMap,texcoord).r);
 color=vec4(clamp(background*fog.a+fog.rgb,vec3(0),vec3(60000)),1);
})GLSL";
}
