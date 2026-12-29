#pragma once
#include <string>
#include "shadow_sampling.hpp"
#include "sky_shader.hpp"
#include "light_distribution_shader.hpp"
namespace rf::gfx::lighting {
inline constexpr char lightClusters[]=R"GLSL(
uniform usamplerBuffer lightGrid,lightIndices;
uniform int lightGridWidth,lightGridHeight,lightGridSlices,lightGridShift;
uniform float lightGridNear,lightGridDepthScale;
uvec2 clusterLights(float depth){
 ivec2 tile=ivec2(gl_FragCoord.xy)>>lightGridShift;
 int slice=0;
 if(lightGridSlices>1)
  slice=clamp(int(log2(max(depth,lightGridNear)/lightGridNear)*lightGridDepthScale),0,lightGridSlices-1);
 int address=(slice*lightGridHeight+tile.y)*lightGridWidth+tile.x;
 return texelFetch(lightGrid,address).rg;
}
)GLSL";
inline const char* reflectance=R"REFLECTANCE(
uniform float diffuseWrap;
vec3 physicalReflectance(vec3 base,int mode){
 // ORM and light emission are separate from linear color reflectance.
 return mode<2?clamp(base,vec3(.008),vec3(.88)):base;
}
float wrappedDiffuse(float cosine,float wrap){
 float normalization=1.+wrap;
 return max(cosine+wrap,0.)/(normalization*normalization);
}
)REFLECTANCE";
inline const char* probes=R"PROBE(
uniform samplerCube localProbe,localIrradiance;
uniform vec3 probePosition,probeExtent;
uniform float probeBlend,probeMaxLod,probeReady;
uniform int hybridReflection;
#ifdef BLEND_LOCAL_PROBES
uniform samplerCube secondProbe,secondIrradiance;
uniform vec3 secondPosition,secondExtent;
uniform float secondBlend,secondReady,secondMaxLod;
#endif
vec3 boxDirection(vec3 p,vec3 r,vec3 center,vec3 extent){
 vec3 safeR=mix(mix(vec3(-.00001),vec3(.00001),greaterThanEqual(r,vec3(0))),r,greaterThan(abs(r),vec3(.00001)));
 vec3 a=(center-extent-p)/safeR,b=(center+extent-p)/safeR;
 vec3 farPoint=max(a,b);float t=min(farPoint.x,min(farPoint.y,farPoint.z));
 return p+r*max(t,0.)-center;
}
float probeCoverage(vec3 p,vec3 center,vec3 extent,float fade,float ready){
 vec3 margin=extent-abs(p-center);
 float edge=min(margin.x,min(margin.y,margin.z));
 return ready*smoothstep(0.,max(fade,.001),edge);
}
vec2 probeWeights(vec3 p,bool blend){
 float a=probeCoverage(p,probePosition,probeExtent,probeBlend,probeReady),b=0.;
#ifdef BLEND_LOCAL_PROBES
 if(blend)b=probeCoverage(p,secondPosition,secondExtent,secondBlend,secondReady);
#endif
 float coverage=max(a,b);
 vec2 rank=vec2(a/(1.+dot(p-probePosition,p-probePosition)*.00035),b);
#ifdef BLEND_LOCAL_PROBES
 if(b>0.)rank.y/=1.+dot(p-secondPosition,p-secondPosition)*.00035;
#endif
 return rank*(coverage/max(rank.x+rank.y,.00001));
}
vec3 probeDiffuse(vec3 fallback,vec3 n,vec2 w){
 vec3 value=fallback*(1.-w.x-w.y);
 if(w.x>0.)value+=texture(localIrradiance,n).rgb*w.x;
#ifdef BLEND_LOCAL_PROBES
 if(w.y>0.)value+=texture(secondIrradiance,n).rgb*w.y;
#endif
 return value;
}
vec3 projectedProbeDirection(vec3 p,vec3 r,vec3 centre,vec3 extent,float parallax){
 vec3 direction=boxDirection(p,r,centre,extent);
 return mix(r,normalize(direction),parallax);
}
vec3 probeSpecular(vec3 fallback,vec3 p,vec3 r,float roughness,vec2 w,float parallax){
 vec3 value=fallback*(1.-w.x-w.y);
 if(w.x>0.)value+=textureLod(localProbe,projectedProbeDirection(p,r,probePosition,probeExtent,parallax),roughness*probeMaxLod).rgb*w.x;
#ifdef BLEND_LOCAL_PROBES
 if(w.y>0.)value+=textureLod(secondProbe,projectedProbeDirection(p,r,secondPosition,secondExtent,parallax),roughness*secondMaxLod).rgb*w.y;
#endif
 return value;
}
vec3 probeSpecular(vec3 fallback,vec3 p,vec3 r,float roughness,vec2 w){
 return probeSpecular(fallback,p,r,roughness,w,1.);
}
)PROBE";
// Shared by forward shading and the AO composite: occlusion attenuates only
// indirect illumination, leaving direct lights and emissive surfaces intact.
#define JSD_RESPONSE_VECTOR vec3
#define JSD_RESPONSE_PAIR vec2
#define JSD_RESPONSE_MIX mix
#define JSD_RESPONSE_LITERAL(...) #__VA_ARGS__
#define JSD_RESPONSE_TEXT(...) JSD_RESPONSE_LITERAL(__VA_ARGS__)
inline const char* ambient=
#include "dx12/shaders/material_response.inc"
#undef JSD_RESPONSE_TEXT
#undef JSD_RESPONSE_LITERAL
#undef JSD_RESPONSE_MIX
#undef JSD_RESPONSE_PAIR
#undef JSD_RESPONSE_VECTOR
R"AMBIENT(
uniform float iblWeight;
vec2 materialDfg(float nv,float rough){
 vec2 fitted=integratedGGX(nv,rough);
 if(iblEnabled!=0)fitted=mix(fitted,textureLod(brdfMap,vec2(nv,rough),0.).rg,iblWeight);
 return fitted;
}
vec3 skyRadiance(vec3 ray,float roughness){
#ifdef BLEND_LOCAL_PROBES
 return reflectedHemisphere(ray,roughness,worldSun,worldSunColor,worldSunIntensity,groundColor,skyColor)*ambientIntensity;
#else
 return reflectedHemisphere(ray,roughness,sun,sunColor,sunIntensity,groundColor,skyColor)*ambientIntensity;
#endif
}
vec3 backgroundSpecular(vec3 ray,float rough){
 vec3 color=skyRadiance(ray,rough);
 if(iblEnabled!=0)color=mix(color,textureLod(environmentMap,environmentDirection(ray),rough*7.).rgb*ambientIntensity,iblWeight);
 return color;
}
vec3 indirectLighting(vec3 base,vec3 n,vec3 v,float r,float metal,vec3 p,float orm,
                      float coat,float coatRoughness,float indirectSpecular,bool blend,bool probeSpecularOnly){
 if(giMode==0&&!probeSpecularOnly)return base*(physicalLighting!=0?0.:.055*clamp(ambientIntensity,0.,1.));
#ifdef BLEND_LOCAL_PROBES
 vec3 hemisphere=hemisphereLight(n,worldSun,worldSunColor,worldSunIntensity,groundColor,skyColor)*ambientIntensity;
 float directional=clamp(worldSunIntensity*worldSun.y,0.,1.);
#else
 vec3 hemisphere=hemisphereLight(n,sun,sunColor,sunIntensity,groundColor,skyColor)*ambientIntensity;
 float directional=clamp(sunIntensity*sun.y,0.,1.);
#endif
 vec2 pw=probeWeights(p,blend);
 float nv=clamp(dot(n,v),.001,1.);vec3 f0=mix(vec3(.04),base,metal);
 float coatF=.04+.96*pow(1.-nv,5.);
 vec3 fresnel=f0+(max(vec3(1.-r),f0)-f0)*pow(1.-nv,5.);
 vec3 diffuse=hemisphere;
 if(iblEnabled!=0)diffuse=mix(hemisphere,texture(irradianceMap,environmentDirection(n)).rgb*ambientIntensity,iblWeight);
 // Preserve a small share of the lower hemisphere in a local probe so
 // a dark road capture cannot remove all reflected sunlight from a door.
 float fill=.28*directional*clamp(.65-.65*n.y,0.,1.);
 vec3 irradiance=mix(probeDiffuse(diffuse,n,pw),hemisphere,fill);
 vec3 value=giMode==0?base*(physicalLighting!=0?0.:.055*clamp(ambientIntensity,0.,1.)):
  irradiance*base*(1.-metal)*(1.-fresnel)*(1.-coat*coatF);
 if((hybridReflection==0||probeSpecularOnly)&&indirectSpecular>0.){
  vec3 ray=reflect(-v,n);
  // Reflective bodywork uses continuous angular radiance with partial box correction.
  float parallax=probeSpecularOnly?.62:1.;
  vec3 radiance=probeSpecular(backgroundSpecular(ray,r),p,ray,r,pw,parallax);
  vec3 response=reflectedEnergy(f0,materialDfg(nv,r));
  float transmission=1.-coat*coatF;
  value+=radiance*response*transmission*transmission*indirectSpecular;
  if(coat>0.){
   vec3 top=backgroundSpecular(ray,coatRoughness);
   float reflectance=coatF;
   if(probeSpecularOnly&&iblEnabled!=0){
    vec2 coatBrdf=texture(brdfMap,vec2(nv,coatRoughness)).rg;
    reflectance=mix(coatF,.04*coatBrdf.x+coatBrdf.y,iblWeight);
   }
   value+=probeSpecular(top,p,ray,coatRoughness,pw,parallax)*coat*reflectance*indirectSpecular;
  }
 }
 return value*orm;
}
)AMBIENT";
inline const char* surfaceFlags=R"GLSL(
// Six bits hold specular suppression, followed by planar and temporal flags.
float packSurfaceFlags(float specularWeight,bool reactive,bool planar){
 float suppression=floor((1.-specularWeight)*63.+.5);
 return (suppression+(planar?64.:0.)+(reactive?128.:0.))/255.;
}
float packSurfaceFlags(float weight,bool reactive){return packSurfaceFlags(weight,reactive,false);}
float unpackIndirectSpecular(float flags){return 1.-mod(floor(flags*255.+.5),64.)/63.;}
bool unpackPlanar(float flags){return mod(floor(flags*255.+.5),128.)>=64.;}
// The signed half-float coat channel holds one selection bit without reducing surface-weight precision.
float packCoatRoughness(float roughness,bool probesOnly){return probesOnly?-roughness:roughness;}
float unpackCoatRoughness(float value){return abs(value);}
bool unpackProbeReflections(float value){return value<0.;}
)GLSL";
inline const std::string shadows=std::string(shadowAtlasAddressing)+R"SHADOW(
uniform mat4 shadowMatrices[4];
uniform vec4 shadowSplits,shadowBlendStarts;
uniform int cascadeCount;
uniform sampler2D shadowMap;
uniform float sunAngularRadius;
struct SunSample {
 vec2 coordinate, minimum, maximum, uvPerMetre, depthGradient;
 float reference, depthScale, texel, margin;
 bool visible;
};
SunSample sunSample(vec3 n,int cascade,vec2 atlasSize){
 mat4 m=shadowMatrices[cascade];
 vec3 x=vec3(m[0].x,m[1].x,m[2].x);
 vec3 y=vec3(m[0].y,m[1].y,m[2].y);
 vec3 z=vec3(m[0].z,m[1].z,m[2].z);
 float nl=clamp(dot(n,normalize(sun)),0.,1.);
 // The high tiers compare against a sloping receiver at each tap.
 // Keep the offset tight at a tyre contact and larger at silhouettes.
 float normalBias=shadowQuality>=3?.0075+.0195*(1.-nl):.015+.012*(1.-nl);
 vec3 uv=(m*vec4(P+n*normalBias,1)).xyz*.5+.5;
 vec2 tile=shadowTileOrigin(cascade);
 float depthScale=.5*length(z);
 vec2 grid=.5*vec2(length(x),length(y))*atlasSize*shadowTileExtent;
 vec2 slope=clamp(vec2(dot(normalize(x),n),dot(normalize(y),n))/max(nl,.21),vec2(-3.),vec2(3.))*depthScale;
 float margin=shadowTileMargin(uv.xy,atlasSize);
 bool inside=margin>1.5 && uv.z>.001 && uv.z<.999;
 return SunSample(tile+uv.xy*shadowTileExtent,tile+1.5/atlasSize,tile+shadowTileExtent-1.5/atlasSize,
    grid/atlasSize,slope*atlasSize/grid,uv.z-(.0031+.16/max(grid.x,1.))*depthScale,
    depthScale,1./max(grid.x,1.),margin,inside);
}
vec2 shadowTap(SunSample s,vec2 offset){
 return clamp(s.coordinate+offset*s.uvPerMetre,s.minimum,s.maximum);
}
// Golden-angle points normalized to the largest kernel. A smaller kernel
// uses the corresponding prefix scaled to the same disc radius.
const vec2 sunKernel[16]=vec2[16](
  vec2(0.176776695,0.000000000),vec2(-0.225772140,0.206825870),
  vec2(0.034557871,-0.393771194),vec2(0.284571476,0.371172568),
  vec2(-0.522223272,-0.092373449),vec2(0.494695030,-0.314685283),
  vec2(-0.165465079,0.615525229),vec2(-0.315562445,-0.607593897),
  vec2(0.684642621,0.250028961),vec2(-0.712255478,0.294010431),
  vec2(0.343352813,-0.733729409),vec2(0.253732285,0.808931349),
  vec2(-0.764747114,-0.443183768),vec2(0.897133395,-0.197235069),
  vec2(-0.547504400,0.778773993),vec2(-0.126490136,-0.976089261));
float kernelScale(int taps){return taps==16?1.:taps==8?1.414213562:2.;}
float blockerDepth(SunSample s,float footprint){
 float metres=0.,hits=0.;
 float search=clamp(footprint*3.2,.19,.78);
 for(int i=0;i<8;i++){
  vec2 offset=sunKernel[i]*(search*1.414213562);
  vec2 uv=shadowTap(s,offset);
  float depth=texture(shadowMap,uv).r;
  float separation=(s.reference+dot(s.depthGradient,uv-s.coordinate)-depth)/s.depthScale;
  // A far roof behind a nearby blocker must not widen the whole
  // tyre contact. Limit the influence of distant, isolated samples.
  float support=smoothstep(max(.017,s.texel*.18),max(.043,s.texel*.46),separation);
  float weight=support/(1.+.18*max(separation,0.));
  metres+=max(separation,0.)*weight;
  hits+=weight;
 }
 return metres/max(hits,.18);
}
// A hardware comparison shares one reference across four different
// depths. On curved panels that can leave stripes. For tight penumbrae
// gather the same sixteen texels, following the receiver at each centre.
float contactSun(SunSample s,float radius){
 vec2 size=vec2(textureSize(shadowMap,0));
 vec2 p=s.coordinate*size-.5;
 vec2 start=floor(p)-1.;
 float width=clamp(1.05+.56*radius/s.texel,1.56,2.);
 float sum=0.,total=0.;
 for(int y=0;y<4;y+=2)for(int x=0;x<4;x+=2){
  vec2 origin=start+vec2(x,y);
  vec4 depths=textureGather(shadowMap,(origin+1.)/size);
  vec4 dx=origin.x-p.x+vec4(0,1,1,0),dy=origin.y-p.y+vec4(1,1,0,0);
  vec4 weights=max(vec4(0),1.-(dx*dx+dy*dy)/(width*width));
  weights*=weights;
  vec4 reference=s.reference+dx*(s.depthGradient.x/size.x)+dy*(s.depthGradient.y/size.y);
  float band=.003*s.depthScale;
  sum+=dot(weights,smoothstep(-band,band,depths-reference));
  total+=dot(weights,vec4(1.));
 }
 return sum/total;
}
float filterSun(SunSample s,float radius,int count){
 float contact=0.,blend=1.;
 if(count==16&&radius<2.*s.texel){
  contact=contactSun(s,radius);
  blend=smoothstep(1.75,2.,radius/s.texel);
  if(blend==0.)return contact;
 }
 float value=0.,total=0.;
 // Diametrically opposed comparisons keep the penumbra centred as
 // cascades blend. The four-tap pattern has equal support on both axes.
 int pairs=count/2;
 float scale=kernelScale(pairs);
 for(int i=0;i<8;i++){
  if(i>=pairs)break;
  vec2 axis=pairs==2?(i==0?vec2(.65,.27):vec2(-.27,.65)):sunKernel[i]*scale;
  vec2 a=shadowTap(s,radius*axis),b=shadowTap(s,-radius*axis);
  float weight=1.-.55*dot(axis,axis);
  float plusZ=s.reference+dot(s.depthGradient,a-s.coordinate);
  float minusZ=s.reference+dot(s.depthGradient,b-s.coordinate);
  value+=weight*(texture(shadowPcf,vec3(a,plusZ))+texture(shadowPcf,vec3(b,minusZ)));
  total+=2.*weight;
 }
 return mix(contact,value/total,blend);
}
float shadow(vec3 n,out float nearWeight){
 nearWeight=0.;
 if(shadowQuality==0||receiveShadow==0||cascadeCount==0)return 1.;
 float z=-(view*vec4(P,1.)).z;
 if(z>=shadowSplits[cascadeCount-1])return 1.;
 int cascade=min(int(z>shadowSplits.x)+int(z>shadowSplits.y)+int(z>shadowSplits.z),cascadeCount-1);
 vec2 atlasSize=vec2(textureSize(shadowPcf,0));
 SunSample nearSample=sunSample(n,cascade,atlasSize);
 while(!nearSample.visible && cascade+1<cascadeCount){
  ++cascade;
  nearSample=sunSample(n,cascade,atlasSize);
 }
 if(!nearSample.visible)return 1.;
 float blend=smoothstep(shadowBlendStarts[cascade],shadowSplits[cascade],z);
 blend=max(blend,1.-smoothstep(1.5,6.,nearSample.margin));
 if(cascade==0)nearWeight=1.-blend;
 SunSample farSample=nearSample;
 bool overlap=blend>0. && cascade+1<cascadeCount;
 if(overlap){
  farSample=sunSample(n,cascade+1,atlasSize);
  overlap=farSample.visible;
 }
 // Both maps evaluate the same world-space penumbra throughout the overlap.
 float footprint=mix(nearSample.texel,farSample.texel,overlap?blend:0.);
 float radius=clamp(footprint*(shadowQuality<=1?.74:1.02),.031,.64);
 if(shadowQuality>=3){
  float metres=blockerDepth(nearSample,footprint);
  if(overlap)metres=mix(metres,blockerDepth(farSample,footprint),blend);
  // Combine texel and finite-source widths in variance space. The
  // contact kernel stays sharp as the blocker touches the receiver.
  float penumbra=metres*tan(sunAngularRadius);
  radius=min(1.32,sqrt(radius*radius+penumbra*penumbra));
 }
 int taps=shadowQuality<=1?4:shadowQuality==2?8:16;
 float value=filterSun(nearSample,radius,taps);
 if(overlap)value=mix(value,filterSun(farSample,radius,taps),blend);
 else if(cascade==cascadeCount-1)value=mix(value,1.,blend);
 return value;
}
float shadow(vec3 n){
 float unused;
 return shadow(n,unused);
}
)SHADOW";
inline const std::string emitterShape=std::string(lightDistribution)+R"EMITTER(
const int lightTexels=6;
float closestEmitterOffset(vec3 delta,vec3 span,vec3 ray){
 float along=dot(span,ray),squared=dot(span,span);
 return clamp((along*max(dot(delta,ray),0.)-dot(span,delta))/max(squared-along*along,.000001),-1.,1.);
}
vec3 emitterAlongRay(int record,float flags,vec3 delta,vec3 ray){
 if((int(flags)&2)==0)return delta;
 vec3 span=texelFetch(lightData,record+4).xyz;
 vec3 crossSpan=texelFetch(lightData,record+5).xyz;
 if(dot(crossSpan,crossSpan)<.000001)
  return delta+span*closestEmitterOffset(delta,span,ray);
 vec3 plane=cross(span,crossSpan);
 float denominator=dot(ray,plane);
 if(abs(denominator)>length(plane)*.02){
  float distance=dot(delta,plane)/denominator;
  if(distance>0.){
   vec3 offset=ray*distance-delta;
   return delta+span*clamp(dot(offset,span)/dot(span,span),-1.,1.)+
    crossSpan*clamp(dot(offset,crossSpan)/dot(crossSpan,crossSpan),-1.,1.);
  }
 }
 return delta+span*closestEmitterOffset(delta,span,ray);
}
)EMITTER";
inline const char* direct=R"DIRECT(
uniform sampler2D contactDepth;uniform mat4 contactVP,contactInvVP;
uniform int contactShadows,directSamples,stochasticFrame;
uniform int restir,restirValid,restirHistoryLimit,restirFrame,restirPreviousLights;uniform sampler2D reservoirHistory;
float localVisibility=1.;vec4 reservoirResult=vec4(0);
uniform mat4 localShadowMatrices[4];uniform int localShadowLights[4];uniform vec4 localShadowRanges[4];
uniform float localShadowBlend[4];
float localDepth(float d,vec4 range){return range.x*range.y/max(range.y-d*(range.y-range.x),.0001);}
float mappedLocalVisibility(int index,vec3 p,vec3 n,vec3 lightOffset,out float mapCoverage){
 mapCoverage=0.;
 for(int j=0;j<4;j++){if(localShadowLights[j]!=index)continue;
  mat4 matrix=localShadowMatrices[j];
  vec4 range=localShadowRanges[j],unbiased=matrix*vec4(p,1);
  vec2 size=vec2(textureSize(shadowMap,0));
  float texel=max(0.,4.*range.w*unbiased.w/size.x);
  float normalBias=clamp(texel*.32,.002,.014);
  vec4 clip=matrix*vec4(p+n*normalBias,1);
  if(clip.w<=0.)return 1.;
  vec3 uv=clip.xyz/clip.w*.5+.5;
  float margin=shadowTileMargin(uv.xy,size);
  if(margin<=1.5 || uv.z<=.001 || uv.z>=.9999)return 1.;
  mapCoverage=smoothstep(1.5,5.,margin)*smoothstep(.001,.018,uv.z)*(1.-smoothstep(.9995,.9999,uv.z));
  vec2 tile=shadowTileOrigin(j+4),center=tile+uv.xy*shadowTileExtent;
  float depthFactor=range.x*range.y/max(range.y-range.x,.001);
  float reference=uv.z-max(.0015,texel*.10)*depthFactor/max(clip.w*clip.w,.0025);
  // Perspective shadow depth is linear across the projected receiver plane.
  // Evaluate the reference at each tap to keep sloped surfaces from self-shadowing.
  vec3 right=normalize(vec3(matrix[0].x,matrix[1].x,matrix[2].x));
  vec3 up=normalize(vec3(matrix[0].y,matrix[1].y,matrix[2].y));
  float receiverProjection=max(dot(n,lightOffset)-normalBias,clip.w*.21);
  vec2 slope=vec2(dot(n,right),dot(n,up))*(2.*range.w*depthFactor)/(receiverProjection*shadowTileExtent);
  float radius=1.;
  if(shadowQuality>=3){float sum=0.,count=0.;for(int k=0;k<4;k++){
   vec2 sampleUV=shadowTileTap(center+sunKernel[k]*5.2/size,tile,1./size);
   float blocker=texture(shadowMap,sampleUV).r;
   if(blocker<reference+dot(slope,sampleUV-center)){sum+=localDepth(blocker,range);count+=1.;}}
   if(count>0.){float receiver=localDepth(uv.z,range),blocker=sum/count;
    radius=clamp(range.z*(receiver-blocker)/max(blocker,.05)*(.5*size.x)/max(2.*range.w*receiver,.001),1.,5.);}
  }
  float visible=0.;int taps=shadowQuality<=2?4:8;
  vec2 spread=radius*kernelScale(taps)/size;
  for(int k=0;k<8;k++){if(k>=taps)break;
   vec2 sampleUV=shadowTileTap(center+sunKernel[k]*spread,tile,1./size);
   visible+=texture(shadowPcf,vec3(sampleUV,reference+dot(slope,sampleUV-center)));}
  return mix(1.,visible/float(taps),localShadowBlend[j]);
 }return 1.;
}
float directHash(uvec2 p){uint v=p.x*1664525u+p.y*1013904223u+uint(stochasticFrame)*747796405u;v^=v>>16u;v*=2246822519u;return float(v>>8u)/16777216.;}
float contactVisibility(vec3 n,vec3 ray,float limit,int steps){
 if(contactShadows==0||limit<.08)return 1.;
 // One continuous first hit per light. Never march through a foreground
 // depth discontinuity to find a second silhouette behind it.
 vec4 origin=contactVP*vec4(P+n*.022,1),slope=contactVP*vec4(ray,0);
 float lastT=0.,lastGap=0.;
 for(int i=1;i<=12;i++){if(i>steps)break;
  float fraction=float(i)/float(steps),t=limit*fraction*(.65+.35*fraction);
  vec4 clip=origin+slope*t;
  if(clip.w<=.002)break;
  vec3 uv=clip.xyz/clip.w*.5+.5;
  float border=min(min(uv.x,uv.y),min(1.-uv.x,1.-uv.y));
  if(border<=0.)break;
  float d=textureLod(contactDepth,uv.xy,0.).r;if(d>=.999999)break;
  vec4 actual=contactInvVP*vec4(uv.xy*2.-1.,d*2.-1.,1);
  float gap=clip.w-1./max(.00001,actual.w);
  if(gap<=.021){lastT=t;lastGap=gap;continue;}
  float thickness=.080+.08*t+min(.060,.80*(t-lastT));
  if(gap>=1.75*thickness)break;
  float crossing=mix(lastT,t,clamp((.021-lastGap)/max(.0001,gap-lastGap),0.,1.));
  float hit=1.-smoothstep(thickness,1.75*thickness,gap);
  float support=1.-smoothstep(.04,1.,crossing/limit);
  return 1.-.84*hit*support*smoothstep(.002,.027,border);
 }return 1.;
}
vec3 evaluateLocal(int index,vec3 base,vec3 n,vec3 v,float r,float metal){
 localVisibility=0.;
 int record=index*lightTexels;
 vec4 a=texelFetch(lightData,record);
 vec4 b=texelFetch(lightData,record+1),c=texelFetch(lightData,record+2),d=texelFetch(lightData,record+3);
 int shape=int(d.y);
 vec3 delta=receiverToLight(shape,a.xyz-P,c.xyz);float dd=dot(delta,delta);
 if((a.w>0. && dd>=a.w*a.w)||dd<=0.||dot(n,delta)<=0.)return vec3(0);
 float dist=sqrt(dd),attenuation;
 if((shape&32)!=0)attenuation=punctualAttenuation(shape,dd,a.w);
 else{
  float range=max(1.-pow(dist/a.w,4.),0.);
  attenuation=d.z>.5?range*range/max(dd,d.w*d.w):range*range/(dd+1.);
 }
 attenuation*=lightAngularWeight(shape,-delta/dist,c.xyz,d.x,c.w);
 if(attenuation<=0. || ((shape&32)==0 && attenuation<.000001))return vec3(0);
 emitterRadius=d.w;emitterDistance=dist;
 vec3 reflected=reflect(-v,n),source=emitterAlongRay(record,d.y,delta,reflected);
 vec3 towardRay=reflected*max(dot(source,reflected),0.)-source;
 emitterSpecular=safeNormal(source+towardRay*min(1.,d.w/max(length(towardRay),.0001)),delta/dist);
 if(coatAmount>0.){
  vec3 ray=reflect(-v,coatNormal);
  vec3 center=emitterAlongRay(record,d.y,delta,ray);
  vec3 offset=ray*max(dot(center,ray),0.)-center;
  coatEmitterSpecular=safeNormal(center+offset*min(1.,d.w/max(length(offset),.0001)),delta/dist);
 }
 float visibility=1.;
 if(receiveShadow!=0 && shadowQuality!=0){
  float coverage;
  float mapped=mappedLocalVisibility(index,P,geometricNormal,delta,coverage);
  float contact=1.;
  // Trace contact outside the mapped footprint and blend the two near its edge.
  if(coverage<1.&&dot(geometricNormal,delta)>0.){
   float reach=texelFetch(lightData,record+4).w;
   if(reach>=.08)contact=contactVisibility(geometricNormal,delta/dist,min(dist,reach),shadowQuality>=3?12:7);
  }
  visibility=mix(contact,mapped,coverage);
 }
 localVisibility=visibility;
 return layeredBrdf(base,n,v,delta/dist,r,metal,0.,0.)*b.rgb*b.w*attenuation*visibility;
}
// Importance of one light for this receiver: its unshadowed luminance, used by both stochastic selection and ReSTIR.
float lightWeight(int record,vec3 n,vec3 v,float r,float metal){
 vec4 a=texelFetch(lightData,record),b=texelFetch(lightData,record+1),c=texelFetch(lightData,record+2),d=texelFetch(lightData,record+3);
 if((int(d.y)&16)!=0)return 0.;
 vec3 delta=a.xyz-P;float dd=max(dot(delta,delta),.0001),dist=sqrt(dd),nl=max(dot(n,delta/dist),0.);
 float attenuation=pow(max(1.-pow(dist/a.w,4.),0.),2.)/(d.z>.5?max(dd,d.w*d.w):dd+1.);
 attenuation*=lightAngularWeight(int(d.y),-delta/dist,c.xyz,d.x,c.w);
 vec3 specDirection=safeNormal(emitterAlongRay(record,d.y,delta,reflect(-v,n)),delta/dist);
 vec3 h=safeNormal(v+specDirection,n);float nh=max(dot(n,h),0.),a2=pow(r,4.);
 float spec=a2/max(3.141593*pow(nh*nh*(a2-1.)+1.,2.),.000001);
 float response=nl*(.05+(1.-metal)*.31831+spec*(.04+metal));
 // A wet road can have a smooth highlight even when the underlying stone
 // faces elsewhere. Include the coating in the Max light selection PDF.
 if(pavementPool>=0. && coatAmount>.001){
  vec3 ch=safeNormal(v+delta/dist,coatNormal);
  float ca=clamp(coatRoughness*coatRoughness+d.w/(2.*dist),.065,1.);
  float cosine=clamp(dot(coatNormal,ch),0.,1.);
  float shape=1.-cosine*cosine*(1.-ca*ca);
  response+=coatAmount*pavementFresnel(dot(ch,v),pavementPool)*max(dot(coatNormal,delta/dist),0.)*
   ca*ca/(3.141593*shape*shape);
 }
 return max(.00000001,dot(b.rgb,vec3(.2126,.7152,.0722))*b.w*attenuation*response);
}
// Spatiotemporal reservoir resampling of the tile's lights (ReSTIR DI, Bitterli et al. 2020) without MIS weights.
// Candidates are drawn uniformly from the tile; last frame's reservoirs at the reprojected pixel and two neighbours
// are merged in, so cost no longer grows with the number of lights and noise falls as history accumulates.
vec2 octahedral(vec3 n){vec2 p=n.xy/(abs(n.x)+abs(n.y)+abs(n.z));return n.z<=0.?(1.-abs(p.yx))*vec2(p.x>=0.?1.:-1.,p.y>=0.?1.:-1.):p;}
vec3 octahedralDecode(vec2 e){vec3 n=vec3(e,1.-abs(e.x)-abs(e.y));if(n.z<0.)n.xy=(1.-abs(n.yx))*vec2(n.x>=0.?1.:-1.,n.y>=0.?1.:-1.);return normalize(n);}
uint packNormal(vec3 n){vec2 e=clamp(octahedral(n)*.5+.5,0.,1.);return uint(e.x*65535.+.5)|(uint(e.y*65535.+.5)<<16u);}
vec3 unpackNormal(uint bits){return octahedralDecode(vec2(float(bits&65535u),float(bits>>16u))/65535.*2.-1.);}
vec3 restirLighting(vec3 base,vec3 n,vec3 v,float r,float metal,uvec2 range,int budget){
 float count=float(range.y);
 int chosen=-1;float chosenWeight=0.,sum=0.;
 // Candidates must be independent between frames, so the frame number joins the pixel in every random draw.
 uvec2 pixel=uvec2(gl_FragCoord.xy)+uvec2(uint(restirFrame)*40503u,uint(restirFrame)*9973u+1u);
 for(int s=0;s<32;s++){if(s>=budget)break;
  int pick=min(int(directHash(pixel+uvec2(97u*uint(s)+1u,131u*uint(s)+7u))*count),int(range.y)-1);
  int light=int(texelFetch(lightIndices,int(range.x)+pick).r);
  float importance=lightWeight(light*lightTexels,n,v,r,metal),w=importance*count;
  sum+=w;
  if(directHash(pixel+uvec2(3571u*uint(s)+11u,1471u))*sum<w){chosen=light;chosenWeight=importance;}
 }
 float confidence=float(budget);
 if(restirValid!=0){
  ivec2 size=textureSize(reservoirHistory,0);
  vec2 centre=previousClip.xy/previousClip.w*.5+.5;
  for(int k=0;k<3;k++){
   vec2 jitter=k==0?vec2(0):(vec2(directHash(pixel+uvec2(17u*uint(k),29u)),directHash(pixel+uvec2(41u,19u*uint(k))))*2.-1.)*6.;
   ivec2 at=ivec2((centre*vec2(size))+jitter);
   if(any(lessThan(at,ivec2(0)))||any(greaterThanEqual(at,size)))continue;
   vec4 old=texelFetch(reservoirHistory,at,0);
   int oldLight=int(floor(old.r/64.))-1;float oldConfidence=mod(old.r,64.);
   if(oldLight<0||oldLight>=restirPreviousLights||oldConfidence<1.)continue;
   // The order of visible lights can change between frames, including when a lamp leaves the view.
   oldLight=int(texelFetch(lightData,localLightCount*lightTexels+oldLight).r);
   if(oldLight<0)continue;
   // Reuse only reservoirs from the same surface: matching depth and orientation.
   if(abs(old.a-linearDepths.x)>.03*linearDepths.x||dot(unpackNormal(floatBitsToUint(old.b)),n)<.9)continue;
   float capped=min(oldConfidence,float(restirHistoryLimit));
   // A stored weight of zero (hidden or out-of-range light) still counts as evidence: it adds confidence only.
   float importance=lightWeight(oldLight*lightTexels,n,v,r,metal),w=importance*old.g*capped;
   sum+=w;confidence+=capped;
   if(directHash(pixel+uvec2(7919u*uint(k)+3u,613u))*sum<w){chosen=oldLight;chosenWeight=importance;}
  }
 }
 float contribution=chosen>=0&&chosenWeight>0.?sum/(confidence*chosenWeight):0.;
 vec3 shaded=chosen>=0?evaluateLocal(chosen,base,n,v,r,metal):vec3(0);
 // A sample hidden from this pixel must not seed its neighbours' reservoirs.
 float stored=chosen>=0&&localVisibility>.02?contribution:0.;
 reservoirResult=vec4(float(chosen+1)*64.+min(confidence,63.),stored,uintBitsToFloat(packNormal(n)),linearDepths.y);
 return shaded*contribution;
}
vec3 localLighting(vec3 base,vec3 n,vec3 v,float r,float metal){
 if(localLightCount==0)return vec3(0);
 uvec2 range=clusterLights(linearDepths.y);
 vec3 result=vec3(0);int budget=directSamples;
 if(budget==0||int(range.y)<=budget||(restir==0&&range.y>128u)){for(uint i=0u;i<range.y;i++){
  result+=evaluateLocal(int(texelFetch(lightIndices,int(range.x+i)).r),base,n,v,r,metal);}return result;}
 if(restir!=0){
  for(uint i=0u;i<range.y;i++){
   int index=int(texelFetch(lightIndices,int(range.x+i)).r);
   if((int(texelFetch(lightData,index*lightTexels+3).y)&16)!=0)result+=evaluateLocal(index,base,n,v,r,metal);
  }
  return result+restirLighting(base,n,v,r,metal,range,budget);
 }
 float weights[128];float sum=0.;
 for(uint j=0u;j<128u;j++){if(j>=range.y)break;
  int index=int(texelFetch(lightIndices,int(range.x+j)).r);
  if((int(texelFetch(lightData,index*lightTexels+3).y)&16)!=0)result+=evaluateLocal(index,base,n,v,r,metal);
  else sum+=lightWeight(index*lightTexels,n,v,r,metal);
  weights[j]=sum;
 }
 if(sum<=0.)return result;
 float jitter=max(.0001,directHash(uvec2(gl_FragCoord.xy)));
 for(int s=0;s<32;s++){if(s>=budget)break;float target=(float(s)+jitter)/float(budget)*sum;
  int lo=0,hi=int(range.y)-1;for(int k=0;k<7;k++){int mid=(lo+hi)/2;if(weights[mid]<target)lo=mid+1;else hi=mid;}
  int index=int(texelFetch(lightIndices,int(range.x)+lo).r);
  float prior=lo==0?0.:weights[lo-1],probability=max((weights[lo]-prior)/max(sum,.00000001),.000000001);
  result+=evaluateLocal(index,base,n,v,r,metal)/(probability*float(budget));
 }return result;
}
)DIRECT";
inline const std::string layers=std::string(shader::surfaceWeather)+R"LAYER(
uniform float wetness,dust,sheen,anisotropy,wetnessVariation;
uniform float rainIntensity,rainFilmTime;
uniform int surfaceWaterFilm;
uniform float thinTransmission,transmissionRadius;
uniform vec3 transmissionTint;
vec3 layerTangent,geometricNormal,coatNormal;
float coatAmount,coatRoughness;
float pavementPool=-1.;
float emitterRadius=0.,emitterDistance=1.;
vec3 emitterSpecular=vec3(0,1,0),coatEmitterSpecular=vec3(0,1,0);
void layerFrame(vec3 n){
 vec3 fallback=safeNormal(cross(abs(n.y)<.95?vec3(0,1,0):vec3(1,0,0),n),vec3(1,0,0));
 vec3 dp1=dFdx(P),dp2=dFdy(P);vec2 uv1=dFdx(texcoord),uv2=dFdy(texcoord);vec3 flow=dp2*uv1.x-dp1*uv2.x;
 layerTangent=safeNormal(flow-n*dot(n,flow),fallback);
}
vec3 layeredBrdf(vec3 base,vec3 n,vec3 v,vec3 l,float r,float metal,float wrap,float solarWidth){
 vec3 specularL=emitterRadius>0.?emitterSpecular:l,h=safeNormal(v+specularL,n);float cosine=dot(n,l),nl=max(cosine,0.),specularNl=max(dot(n,specularL),0.),nv=clamp(dot(n,v),.001,1.),nh=clamp(dot(n,h),0.,1.),vh=clamp(dot(v,h),0.,1.);
 float sourceWidth=emitterRadius/max(2.*emitterDistance,.001)+solarWidth;
 float a=min(1.,max(r*r,.0036)+sourceWidth),a2=a*a,denom=nh*nh*(a2-1.)+1.;
 float D=a2/max(3.14159265*denom*denom,1.e-10);
 if(abs(anisotropy)>.001){vec3 t=layerTangent,b=cross(n,t);
  float aspect=sqrt(1.-.9*abs(anisotropy)),ax=a/aspect,ay=a*aspect;
  if(anisotropy<0.){float swap=ax;ax=ay;ay=swap;}
  float tx=dot(h,t)/ax,by=dot(h,b)/ay;
  float d=tx*tx+by*by+nh*nh;D=1./max(3.14159265*ax*ay*d*d,1.e-10);}
 D/=1.+.008*D;
 vec3 f0=mix(vec3(.04),base,metal),F=f0+(1.-f0)*pow5Unit(1.-vh);
 vec3 diffuse=(1.-F)*(1.-metal)*base/3.14159265*wrappedDiffuse(cosine,wrap);
 diffuse*=roughDiffuse(nv,min(nl,1.),vh,r);
 vec3 substrate=D*F*smithProjected(nv,specularNl,a2);
 float diffuseTransmission=1.,specularTransmission=1.,coated=0.;
 if(coatAmount>0.){
  // Bevy's clear coat evaluates its own GGX lobe and Kelemen visibility.
  vec3 coatLight=emitterRadius>0.?coatEmitterSpecular:l;
  vec3 coatHalf=safeNormal(v+coatLight,coatNormal);
  float lightHalf=clamp(dot(coatLight,coatHalf),0.,1.);
  float coatAlpha=min(1.,coatRoughness*coatRoughness+sourceWidth);
  float fresnel;
  if(pavementPool>=0.){
   fresnel=coatAmount*pavementFresnel(lightHalf,pavementPool);
   coated=fresnel*pavementSpecular(coatNormal,v,coatLight,coatHalf,coatAlpha,pavementPool);
   diffuseTransmission=1.-fresnel;
   specularTransmission=diffuseTransmission*diffuseTransmission;
  }else{
   float normalHalf=clamp(dot(coatNormal,coatHalf),0.,1.);
   float aSquared=coatAlpha*coatAlpha,shape=normalHalf*normalHalf*(aSquared-1.)+1.;
   float distribution=aSquared/max(3.14159265*shape*shape+.0036*aSquared,1.e-10);
   fresnel=coatAmount*(.04+.96*pow5Unit(1.-lightHalf));
   float visibility=.25/max(lightHalf*lightHalf,.0144);
   float coatNl=clamp(dot(coatNormal,coatLight),0.,1.);
   coated=distribution*visibility*fresnel*coatNl;
   diffuseTransmission=coatTransmission(coatAmount,clamp(dot(coatNormal,v),0.,1.),coatNl);
   specularTransmission=(1.-fresnel)*(1.-fresnel);
  }
 }
 vec3 value=diffuse*diffuseTransmission+substrate*specularTransmission+vec3(coated);
 value+=sheen*base*pow(1.-vh,5.)*nl*(1.-metal)*.5;
 if(thinTransmission>0.){
  float scatter=smoothstep(-.50,.24,cosine)*(1.-smoothstep(.08,.70,cosine));
  float path=.0032/max(.28,abs(cosine));
  vec3 tint=transmissionTint*exp(-path/(max(.0005,transmissionRadius)*vec3(1.7,.84,.50)));
  value+=tint*thinTransmission*scatter*(.034+.066*sqrt(clamp(dot(base,vec3(.2126,.7152,.0722)),0.,1.)));
 }
 return value;
}
void materialLayers(inout vec3 base,inout float r,inout float metal,vec3 n,float retention,float variance,float depression,float resin,float resinRough){
 float cover=dust*smoothstep(-.15,.85,n.y);base=mix(base,vec3(.25,.18,.105),cover);
 float drainage=mix(.74,1.,smoothstep(.45,.96,abs(geometricNormal.y)));
 float film=clamp(wetness*mix(1.,retention*drainage,wetnessVariation),0.,1.);
 if(surfaceWaterFilm!=0 && wetness>.001){
  float pixelSize=max(length(dFdx(P)),length(dFdy(P)))*shadingFootprint;
  WaterFilm water;
  if(surfaceWaterFilm==2){
   water=detailedPavement(P,wetness,retention,geometricNormal.y,rainIntensity,resin,resinRough,pixelSize,sun.y,depression);
   pavementPool=water.pooling;
  }else water=layeredWater(P,wetness,retention,geometricNormal.y,rainIntensity,resin,resinRough,depression);
  base*=1.-water.darkening;
  r=mix(mix(r,.9,cover),max(.085,r*.45),film);
  metal*=1.-cover;
  float leveling=max(film*.46,water.pooling*.91);
  vec3 tilt=rainFilmSlope(P,rainFilmTime,pixelSize,water.pooling*rainIntensity);
  if(pavementPool>=0.){
   leveling=pavementLeveling(film,water.pooling);
   tilt=.53*tilt+pavementSlope(P,rainFilmTime,pixelSize,water.pooling*rainIntensity);
  }
  coatNormal=safeNormal(mix(n,geometricNormal,leveling)-tilt,n);
  coatAmount=water.coat;
  coatRoughness=clamp(sqrt(water.roughness*water.roughness+variance*.18*(1.-leveling)),.06,1.);
  return;
 }
 float pooling=smoothstep(.15,.83,film)*smoothstep(.44,.94,geometricNormal.y);
 r=mix(r,.9,cover);metal*=1.-cover;base*=1.-film*mix(.24,.34,retention);
 r=mix(r,mix(.46,.29,retention),film*.46);
 // Water levels over aggregate. Keep the substrate normal for diffuse light and rough substrate highlights.
 float leveling=pooling*mix(.42,.91,retention);
 coatNormal=safeNormal(mix(n,geometricNormal,max(leveling,resin*(probeReflectionsOnly!=0?.92:.22))),n);
 coatAmount=1.-(1.-resin)*(1.-film);
 float filmRoughness=mix(.235,.069,retention);
 float coatR=mix(resinRough,filmRoughness,film);
 coatRoughness=clamp(sqrt(coatR*coatR+variance*.18*(1.-leveling)),.06,1.);
}
)LAYER";
inline const std::string probeSky=std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform mat4 invViewProjection;uniform vec3 eye;
)GLSL")+shader::skyDome+R"GLSL(
void main(){vec4 p=invViewProjection*vec4(texcoord*2.-1.,1,1);vec3 d=normalize(p.xyz/p.w-eye);
 gl_FragDepth=1.;color=vec4(skyDomeColor(d,skyColor),1);})GLSL";
inline const char* probeFilter=R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform samplerCube source;uniform int face,irradiance;uniform float roughness;
float radical(uint bits){bits=(bits<<16u)|(bits>>16u);bits=((bits&0x55555555u)<<1u)|((bits&0xAAAAAAAAu)>>1u);bits=((bits&0x33333333u)<<2u)|((bits&0xCCCCCCCCu)>>2u);bits=((bits&0x0F0F0F0Fu)<<4u)|((bits&0xF0F0F0F0u)>>4u);bits=((bits&0x00FF00FFu)<<8u)|((bits&0xFF00FF00u)>>8u);return float(bits)*2.3283064365386963e-10;}
vec3 direction(vec2 uv){vec2 p=uv*2.-1.;if(face==0)return normalize(vec3(1,-p.y,-p.x));if(face==1)return normalize(vec3(-1,-p.y,p.x));if(face==2)return normalize(vec3(p.x,1,p.y));if(face==3)return normalize(vec3(p.x,-1,-p.y));if(face==4)return normalize(vec3(p.x,-p.y,1));return normalize(vec3(-p.x,-p.y,-1));}
void main(){
 vec3 n=direction(texcoord);
 if(roughness==0.&&irradiance==0){color=vec4(textureLod(source,n,0.).rgb,1.);return;}
 vec3 up=abs(n.y)<.99?vec3(0,1,0):vec3(1,0,0),t=normalize(cross(up,n)),b=cross(n,t),sum=vec3(0);
 float weights=0.,edge=float(textureSize(source,0).x);
 float texelSolidAngle=12.5663706/(6.*edge*edge);
 float a2=pow(max(roughness,.001),4.);
 for(uint i=0u;i<32u;i++){
  float x=float(i)/32.,y=radical(i),azimuth=6.283185*x;
  float ct=irradiance!=0?sqrt(1.-y):sqrt((1.-y)/(1.+(a2-1.)*y));
  float st=sqrt(max(0.,1.-ct*ct));
  vec3 h=t*(cos(azimuth)*st)+b*(sin(azimuth)*st)+n*ct,l=irradiance!=0?h:reflect(-n,h);
  float nl=max(dot(n,l),0.),w=irradiance!=0?1.:nl;
  if(w<=0.)continue;
  float ggxDenom=ct*ct*(a2-1.)+1.;
  float pdf=irradiance!=0?nl/3.14159265:a2/max(12.5663706*ggxDenom*ggxDenom,1.e-9);
  // Integrate the area represented by each ray before accumulating the lobe.
  float raySolidAngle=1./max(32.*pdf,.0001);
  float mip=clamp(.5*log2(raySolidAngle/texelSolidAngle),0.,log2(edge));
  sum+=textureLod(source,l,mip).rgb*w;
  weights+=w;
 }
 color=vec4(sum/max(weights,.001),1);
})GLSL";
}
