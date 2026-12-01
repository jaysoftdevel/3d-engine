#pragma once
#include <string>
#include "sky_shader.hpp"
namespace rf::gfx::lighting {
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
vec3 probeSpecular(vec3 fallback,vec3 p,vec3 r,float roughness,vec2 w){
 vec3 value=fallback*(1.-w.x-w.y);
 if(w.x>0.)value+=textureLod(localProbe,boxDirection(p,r,probePosition,probeExtent),roughness*probeMaxLod).rgb*w.x;
#ifdef BLEND_LOCAL_PROBES
 if(w.y>0.)value+=textureLod(secondProbe,boxDirection(p,r,secondPosition,secondExtent),roughness*secondMaxLod).rgb*w.y;
#endif
 return value;
}
)PROBE";
// Shared by forward shading and the AO composite: occlusion attenuates only
// indirect illumination, leaving direct lights and emissive surfaces intact.
inline const char* ambient=R"AMBIENT(
uniform float iblWeight;
vec3 skyRadiance(vec3 ray,float roughness){
 // The horizon contributes even before the first local cubemap has been captured.
 float sky=smoothstep(-.19,.31,ray.y+roughness*.10);
 return mix(groundColor*.23,skyColor*mix(.40,.67,clamp(ray.y,0.,1.)),sky)*ambientIntensity;
}
vec3 backgroundSpecular(vec3 ray,float rough){
 vec3 color=skyRadiance(ray,rough);
 if(iblEnabled!=0)color=mix(color,textureLod(environmentMap,environmentDirection(ray),rough*7.).rgb*ambientIntensity,iblWeight);
 return color;
}
vec3 indirectLighting(vec3 base,vec3 n,vec3 v,float r,float metal,vec3 p,float orm,
                      float coat,float coatRoughness,float indirectSpecular,bool blend){
 if(giMode==0)return base*(physicalLighting!=0?0.:.055*clamp(ambientIntensity,0.,1.));
 vec3 hemisphere=mix(groundColor,skyColor,n.y*.5+.5)*ambientIntensity;
 vec2 pw=probeWeights(p,blend);
 float nv=clamp(dot(n,v),.001,1.);vec3 f0=mix(vec3(.04),base,metal);
 float coatF=.04+.96*pow(1.-nv,5.);
 vec3 fresnel=f0+(max(vec3(1.-r),f0)-f0)*pow(1.-nv,5.);
 vec3 diffuse=hemisphere;
 if(iblEnabled!=0)diffuse=mix(hemisphere,texture(irradianceMap,environmentDirection(n)).rgb*ambientIntensity,iblWeight);
 vec3 value=probeDiffuse(diffuse,n,pw)*base*(1.-metal)*(1.-fresnel)*(1.-coat*coatF);
 if(hybridReflection==0&&indirectSpecular>0.){
  vec3 ray=reflect(-v,n);
  vec3 radiance=backgroundSpecular(ray,r);
  radiance=probeSpecular(radiance,p,ray,r,pw);
  vec2 lut=iblEnabled!=0?mix(vec2(1,0),texture(brdfMap,vec2(nv,r)).rg,iblWeight):vec2(1,0);
  value+=radiance*(f0*lut.x+lut.y)*(1.-coat*coatF)*indirectSpecular;
  if(coat>0.){
   vec3 top=backgroundSpecular(ray,coatRoughness);
   value+=probeSpecular(top,p,ray,coatRoughness,pw)*coat*coatF*indirectSpecular;
  }
 }
 return value*orm;
}
)AMBIENT";
inline const char* surfaceFlags=R"GLSL(
// Seven bits hold specular suppression. The high bit retains the reactive flag.
float packSurfaceFlags(float specularWeight,bool reactive){
 float suppression=floor((1.-specularWeight)*127.+.5);
 return (reactive?255.-suppression:suppression)/255.;
}
float unpackIndirectSpecular(float flags){return 1.-floor(min(flags,1.-flags)*255.+.5)/127.;}
)GLSL";
inline const char* shadows=R"SHADOW(
uniform mat4 shadowMatrices[4];
uniform vec4 shadowSplits,shadowBlendStarts;
uniform int cascadeCount;
uniform sampler2D shadowMap;
uniform float sunAngularRadius;
const vec2 sunTile=vec2(.5,.25);
struct SunSample {
 vec2 coordinate, minimum, maximum, pixelsPerMetre, planeSlope;
 float reference, depthScale, texel;
 bool visible;
};
SunSample sunSample(vec3 n,int cascade,vec2 atlasSize){
 mat4 m=shadowMatrices[cascade];
 vec3 x=vec3(m[0].x,m[1].x,m[2].x);
 vec3 y=vec3(m[0].y,m[1].y,m[2].y);
 vec3 z=vec3(m[0].z,m[1].z,m[2].z);
 float nl=clamp(dot(n,normalize(sun)),0.,1.);
 vec3 uv=(m*vec4(P+n*(.015+.012*(1.-nl)),1)).xyz*.5+.5;
 vec2 tile=vec2(float(cascade%2)*sunTile.x,float(cascade/2)*sunTile.y);
 float depthScale=.5*length(z);
 vec2 grid=.5*vec2(length(x),length(y))*atlasSize*sunTile;
 vec2 slope=clamp(vec2(dot(normalize(x),n),dot(normalize(y),n))/max(nl,.21),vec2(-3.),vec2(3.))*depthScale;
 vec2 margin=2./(atlasSize*sunTile);
 bool inside=all(greaterThan(uv,vec3(margin,.001))) && all(lessThan(uv,vec3(1.-margin,.999)));
 return SunSample(tile+uv.xy*sunTile,tile+1.5/atlasSize,tile+sunTile-1.5/atlasSize,
    grid/atlasSize,slope,uv.z-(.0031+.16/max(grid.x,1.))*depthScale,
    depthScale,1./max(grid.x,1.),inside);
}
vec2 shadowTap(SunSample s,vec2 offset){
 return clamp(s.coordinate+offset*s.pixelsPerMetre,s.minimum,s.maximum);
}
vec2 sunDisc(int tap,int count){
 float a=float(tap)*2.399963;
 return vec2(cos(a),sin(a))*sqrt((float(tap)+.5)/float(count));
}
float blockerDepth(SunSample s,float footprint){
 float metres=0.,hits=0.;
 float search=clamp(footprint*3.2,.19,.78);
 for(int i=0;i<8;i++){
  vec2 offset=sunDisc(i,8)*search;
  float depth=texture(shadowMap,shadowTap(s,offset)).r;
  float separation=(s.reference+dot(s.planeSlope,offset)-depth)/s.depthScale;
  if(separation>max(.025,s.texel*.21)){metres+=separation;hits+=1.;}
 }
 return metres/max(hits,1.);
}
float filterSun(SunSample s,float radius,int count){
 float value=0.;
 for(int i=0;i<16;i++){
  if(i>=count)break;
  vec2 offset=sunDisc(i,count)*radius;
  value+=texture(shadowPcf,vec3(shadowTap(s,offset),s.reference+dot(s.planeSlope,offset)));
 }
 return value/float(count);
}
float shadow(vec3 n){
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
  radius=min(1.32,radius+metres*tan(sunAngularRadius));
 }
 int taps=shadowQuality<=1?4:shadowQuality==2?8:16;
 float value=filterSun(nearSample,radius,taps);
 if(overlap)value=mix(value,filterSun(farSample,radius,taps),blend);
 else if(cascade==cascadeCount-1)value=mix(value,1.,blend);
 return value;
}
)SHADOW";
inline const char* emitterShape=R"EMITTER(
const int lightTexels=5;
bool spotEmitter(float flags){return (int(flags)&1)!=0;}
vec3 emitterAlongRay(int record,float flags,vec3 delta,vec3 ray){
 if(flags<2.)return delta;
 vec3 span=texelFetch(lightData,record+4).xyz;
 float along=dot(span,ray),squared=dot(span,span);
 float offset=(along*max(dot(delta,ray),0.)-dot(span,delta))/max(squared-along*along,.000001);
 return delta+span*clamp(offset,-1.,1.);
}
)EMITTER";
inline const char* direct=R"DIRECT(
uniform sampler2D contactDepth;uniform mat4 contactVP,contactInvVP;
uniform int contactShadows,directSamples,stochasticFrame;
uniform int restir,restirValid,restirHistoryLimit,restirFrame;uniform sampler2D reservoirHistory;
float localVisibility=1.;vec4 reservoirResult=vec4(0);
uniform mat4 localShadowMatrices[4];uniform int localShadowLights[4];uniform vec4 localShadowRanges[4];
uniform float localShadowBlend[4];
float localDepth(float d,vec4 range){return range.x*range.y/max(range.y-d*(range.y-range.x),.0001);}
float mappedLocalVisibility(int index,vec3 p,vec3 n,out bool hasMap){
 hasMap=false;
 for(int j=0;j<4;j++){if(localShadowLights[j]!=index)continue;
  vec4 range=localShadowRanges[j],unbiased=localShadowMatrices[j]*vec4(p,1);
  vec2 size=vec2(textureSize(shadowMap,0));
  float texel=max(0.,4.*range.w*unbiased.w/size.x);
  vec4 clip=localShadowMatrices[j]*vec4(p+n*clamp(texel*.42,.002,.018),1);
  vec3 uv=clip.xyz/clip.w*.5+.5;
  if(clip.w<=0.||any(lessThan(uv,vec3(.001)))||any(greaterThan(uv,vec3(.999))))return 1.;
  hasMap=true;
  vec2 extent=vec2(.5,.25),tile=vec2(float(j%2)*.5,.5+float(j/2)*.25),center=tile+uv.xy*extent;
  float reference=uv.z-max(.002,texel*.14)*range.x/max(clip.w*clip.w,.01),radius=.9;
  if(shadowQuality>=3){float sum=0.,count=0.;for(int k=0;k<4;k++){
   float a=float(k)*2.399963;vec2 sampleUV=clamp(center+vec2(cos(a),sin(a))*2.5/size,tile+1./size,tile+extent-1./size);
   float blocker=texture(shadowMap,sampleUV).r;if(blocker<reference){sum+=localDepth(blocker,range);count+=1.;}}
   if(count>0.){float receiver=localDepth(uv.z,range),blocker=sum/count;
    radius=clamp(range.z*(receiver-blocker)/max(blocker,.05)*(.5*size.x)/max(2.*range.w*receiver,.001),.75,5.);}
  }
  float visible=0.;int taps=shadowQuality<=2?4:8;for(int k=0;k<8;k++){if(k>=taps)break;
   float a=float(k)*2.399963;vec2 offset=vec2(cos(a),sin(a))*sqrt((float(k)+.5)/float(taps))*radius/size;
   visible+=texture(shadowPcf,vec3(clamp(center+offset,tile+1./size,tile+extent-1./size),reference));}
  return mix(1.,visible/float(taps),localShadowBlend[j]);
 }return 1.;
}
float directHash(uvec2 p){uint v=p.x*1664525u+p.y*1013904223u+uint(stochasticFrame)*747796405u;v^=v>>16u;v*=2246822519u;return float(v>>8u)/16777216.;}
float contactVisibility(vec3 n,vec3 ray,float limit,int steps){
 if(contactShadows==0||limit<.08)return 1.;
 vec3 start=P+n*.026;float visibility=1.;
 for(int i=1;i<=12;i++){if(i>steps)break;
  float fraction=float(i)/float(steps+1),t=limit*fraction*(.48+.52*fraction);
  vec4 clip=contactVP*vec4(start+ray*t,1);
  if(clip.w<=0.)break;vec3 uv=clip.xyz/clip.w*.5+.5;
  if(any(lessThan(uv.xy,vec2(.002)))||any(greaterThan(uv.xy,vec2(.998))))break;
  float d=texture(contactDepth,uv.xy).r;if(d>=.999999)continue;
  vec4 actual=contactInvVP*vec4(uv.xy*2.-1.,d*2.-1.,1);
  float gap=clip.w-1./actual.w;
  float edge=smoothstep(.003,.035,min(min(uv.x,uv.y),min(1.-uv.x,1.-uv.y)));
  float thickness=.11+t*.024;
  float blocked=smoothstep(.021,.047,gap)*(1.-smoothstep(thickness,thickness*1.8,gap))*edge;
  visibility=min(visibility,1.-blocked*(1.-.64*fraction));
  if(visibility<.18)break;
 }return visibility;
}
vec3 evaluateLocal(int index,vec3 base,vec3 n,vec3 v,float r,float metal){
 localVisibility=0.;
 int record=index*lightTexels;
 vec4 a=texelFetch(lightData,record);
 vec3 delta=a.xyz-P;float dd=dot(delta,delta);
 if(dd>=a.w*a.w||dd<.000001||dot(n,delta)<=0.)return vec3(0);
 vec4 b=texelFetch(lightData,record+1),c=texelFetch(lightData,record+2),d=texelFetch(lightData,record+3);
 float dist=sqrt(dd),range=max(1.-pow(dist/a.w,4.),0.);
 float attenuation=d.z>.5?range*range/max(dd,d.w*d.w):range*range/(dd+1.);
 if(spotEmitter(d.y))attenuation*=smoothstep(c.w,d.x,dot(-delta/dist,normalize(c.xyz)));
 if(attenuation<.000001)return vec3(0);
 emitterRadius=d.w;emitterDistance=dist;
 vec3 reflected=reflect(-v,n),source=emitterAlongRay(record,d.y,delta,reflected);
 vec3 towardRay=reflected*max(dot(source,reflected),0.)-source;
 emitterSpecular=safeNormal(source+towardRay*min(1.,d.w/max(length(towardRay),.0001)),delta/dist);
 float visibility=1.;
 if(receiveShadow!=0 && shadowQuality!=0){
  bool mapped;
  visibility=mappedLocalVisibility(index,P,geometricNormal,mapped);
  // Trace contact only where the light has no valid mapped receiver.
  if(!mapped&&dot(geometricNormal,delta)>0.){
   float reach=texelFetch(lightData,record+4).w;
   if(reach>=.08)visibility=contactVisibility(geometricNormal,delta/dist,min(dist,reach),shadowQuality>=3?12:7);
  }
 }
 localVisibility=visibility;
 return layeredBrdf(base,n,v,delta/dist,r,metal,0.)*b.rgb*b.w*attenuation*visibility;
}
// Importance of one light for this receiver: its unshadowed luminance, used by both stochastic selection and ReSTIR.
float lightWeight(int record,vec3 n,vec3 v,float r,float metal){
 vec4 a=texelFetch(lightData,record),b=texelFetch(lightData,record+1),c=texelFetch(lightData,record+2),d=texelFetch(lightData,record+3);
 vec3 delta=a.xyz-P;float dd=max(dot(delta,delta),.0001),dist=sqrt(dd),nl=max(dot(n,delta/dist),0.);
 float attenuation=pow(max(1.-pow(dist/a.w,4.),0.),2.)/(d.z>.5?max(dd,d.w*d.w):dd+1.);
 if(spotEmitter(d.y))attenuation*=smoothstep(c.w,d.x,dot(-delta/dist,normalize(c.xyz)));
 vec3 specDirection=safeNormal(emitterAlongRay(record,d.y,delta,reflect(-v,n)),delta/dist);
 vec3 h=safeNormal(v+specDirection,n);float nh=max(dot(n,h),0.),a2=pow(r,4.);
 float spec=a2/max(3.141593*pow(nh*nh*(a2-1.)+1.,2.),.000001);
 return max(.00000001,dot(b.rgb,vec3(.2126,.7152,.0722))*b.w*attenuation*nl*(.05+(1.-metal)*.31831+spec*(.04+metal)));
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
   if(oldLight<0||oldLight>=localLightCount||oldConfidence<1.)continue;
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
 ivec2 tile=ivec2(gl_FragCoord.xy)/16;uvec2 range=texelFetch(lightGrid,tile.y*lightGridWidth+tile.x).rg;
 vec3 result=vec3(0);int budget=directSamples;
 if(budget==0||int(range.y)<=budget){for(uint i=0u;i<128u;i++){if(i>=range.y)break;
  result+=evaluateLocal(int(texelFetch(lightIndices,int(range.x+i)).r),base,n,v,r,metal);}return result;}
 if(restir!=0)return restirLighting(base,n,v,r,metal,range,budget);
 float weights[128];float sum=0.;
 for(uint j=0u;j<128u;j++){if(j>=range.y)break;
  sum+=lightWeight(int(texelFetch(lightIndices,int(range.x+j)).r)*lightTexels,n,v,r,metal);weights[j]=sum;
 }
 float jitter=directHash(uvec2(gl_FragCoord.xy));
 for(int s=0;s<32;s++){if(s>=budget)break;float target=(float(s)+jitter)/float(budget)*sum;
  int lo=0,hi=int(range.y)-1;for(int k=0;k<7;k++){int mid=(lo+hi)/2;if(weights[mid]<target)lo=mid+1;else hi=mid;}
  int index=int(texelFetch(lightIndices,int(range.x)+lo).r);
  float prior=lo==0?0.:weights[lo-1],probability=max((weights[lo]-prior)/max(sum,.00000001),.000000001);
  result+=evaluateLocal(index,base,n,v,r,metal)/(probability*float(budget));
 }return result;
}
)DIRECT";
inline const char* layers=R"LAYER(
uniform float wetness,dust,sheen,anisotropy,wetnessVariation;
vec3 layerTangent,geometricNormal;
float coatAmount,coatRoughness;
float emitterRadius=0.,emitterDistance=1.;vec3 emitterSpecular=vec3(0,1,0);
void layerFrame(vec3 n){
 vec3 fallback=safeNormal(cross(abs(n.y)<.95?vec3(0,1,0):vec3(1,0,0),n),vec3(1,0,0));
 vec3 dp1=dFdx(P),dp2=dFdy(P);vec2 uv1=dFdx(texcoord),uv2=dFdy(texcoord);vec3 flow=dp2*uv1.x-dp1*uv2.x;
 layerTangent=safeNormal(flow-n*dot(n,flow),fallback);
}
vec3 layeredBrdf(vec3 base,vec3 n,vec3 v,vec3 l,float r,float metal,float wrap){
 vec3 specularL=emitterRadius>0.?emitterSpecular:l,h=safeNormal(v+specularL,n);float cosine=dot(n,l),nl=max(cosine,0.),specularNl=max(dot(n,specularL),0.),nv=clamp(dot(n,v),.001,1.),nh=clamp(dot(n,h),0.,1.),vh=clamp(dot(v,h),0.,1.);
 float a=min(1.,max(r*r,.0036)+emitterRadius/max(2.*emitterDistance,.001)),a2=a*a,denom=nh*nh*(a2-1.)+1.;
 float D=a2/max(3.14159265*denom*denom,1.e-10);
 if(abs(anisotropy)>.001){vec3 t=layerTangent,b=cross(n,t);
  float aspect=sqrt(1.-.9*abs(anisotropy)),ax=a/aspect,ay=a*aspect;
  if(anisotropy<0.){float swap=ax;ax=ay;ay=swap;}
  float d=pow(dot(h,t)/ax,2.)+pow(dot(h,b)/ay,2.)+nh*nh;D=1./max(3.14159265*ax*ay*d*d,1.e-10);}
 float k=pow(r+1.,2.)/8.,G=nv/(nv*(1.-k)+k)*specularNl/max(specularNl*(1.-k)+k,.001);
 vec3 f0=mix(vec3(.04),base,metal),F=f0+(1.-f0)*pow(1.-vh,5.);
 float coatF=.04+.96*pow(1.-vh,5.);
 float diffuse=wrappedDiffuse(cosine,wrap);
 vec3 value=((1.-F)*(1.-metal)*base/3.14159265*diffuse+D*G*F/max(4.*nv,.001))*(1.-coatAmount*coatF);
 if(coatAmount>0.){
  float coatAlpha=min(1.,coatRoughness*coatRoughness+emitterRadius/max(2.*emitterDistance,.001));
  value+=brdf(vec3(.04),n,v,specularL,sqrt(coatAlpha),1.)*coatAmount;
 }
 value+=sheen*base*pow(1.-vh,5.)*nl*(1.-metal)*.5;
 return value;
}
void materialLayers(inout vec3 base,inout float r,inout float metal,vec3 n,float retention,float variance){
 float cover=dust*smoothstep(-.15,.85,n.y);base=mix(base,vec3(.25,.18,.105),cover);
 float film=wetness*mix(1.,retention,wetnessVariation);
 r=mix(r,.9,cover);metal*=1.-cover;base*=1.-film*.31;
 r=mix(r,mix(.40,.22,retention),film*.60);
 coatAmount=1.-(1.-clearcoat)*(1.-film);
 coatRoughness=clamp(sqrt(pow(mix(clearcoatRoughness,max(.062,clearcoatRoughness*.64),film),2.)+variance*.18),.06,1.);
}
)LAYER";
inline const std::string probeSky=std::string(R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform mat4 invViewProjection;uniform vec3 eye;
)GLSL")+shader::skyDome+R"GLSL(
void main(){vec4 p=invViewProjection*vec4(texcoord*2.-1.,1,1);vec3 d=normalize(p.xyz/p.w-eye);
 gl_FragDepth=1.;color=vec4(skyDomeColor(d,skyColor),1);})GLSL";
inline const char* probeFilter=R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform samplerCube source;uniform int face,irradiance;uniform float roughness;
float radical(uint bits){bits=(bits<<16u)|(bits>>16u);bits=((bits&0x55555555u)<<1u)|((bits&0xAAAAAAAAu)>>1u);bits=((bits&0x33333333u)<<2u)|((bits&0xCCCCCCCCu)>>2u);bits=((bits&0x0F0F0F0Fu)<<4u)|((bits&0xF0F0F0F0u)>>4u);bits=((bits&0x00FF00FFu)<<8u)|((bits&0xFF00FF00u)>>8u);return float(bits)*2.3283064365386963e-10;}
vec3 direction(vec2 uv){vec2 p=uv*2.-1.;if(face==0)return normalize(vec3(1,-p.y,-p.x));if(face==1)return normalize(vec3(-1,-p.y,p.x));if(face==2)return normalize(vec3(p.x,1,p.y));if(face==3)return normalize(vec3(p.x,-1,-p.y));if(face==4)return normalize(vec3(p.x,-p.y,1));return normalize(vec3(-p.x,-p.y,-1));}
void main(){vec3 n=direction(texcoord);
 if(roughness==0.&&irradiance==0){color=vec4(textureLod(source,n,0.).rgb,1.);return;}
 vec3 up=abs(n.y)<.99?vec3(0,1,0):vec3(1,0,0),t=normalize(cross(up,n)),b=cross(n,t),sum=vec3(0);float weights=0.;
 for(uint i=0u;i<32u;i++){float x=float(i)/32.,y=radical(i),a=6.283185*x;
  float ct=irradiance!=0?sqrt(1.-y):sqrt((1.-y)/(1.+(pow(max(roughness,.001),4.)-1.)*y));
  vec3 h=normalize(t*cos(a)*sqrt(1.-ct*ct)+b*sin(a)*sqrt(1.-ct*ct)+n*ct),l=irradiance!=0?h:reflect(-n,h);
  float w=irradiance!=0?1.:max(dot(n,l),0.);sum+=textureLod(source,l,roughness*3.).rgb*w;weights+=w;}
 color=vec4(sum/max(weights,.001),1);})GLSL";
}
