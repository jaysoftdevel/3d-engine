#pragma once
#include <string>
#include "lighting_shaders.hpp"
namespace rf::gfx::shader {
inline const std::string hybridLightingFragment=std::string(R"GLSL(#version 460 core
#define BLEND_LOCAL_PROBES
in vec2 texcoord;out vec4 outputColor;
uniform sampler2D source,depthMap,normalMap,surfaceMap,aoMap,albedoMap,brdfMap,directRaw,directFiltered;
uniform int denoiseDirect,physicalLighting,customLighting;
uniform samplerCube environmentMap,irradianceMap;
uniform mat4 view,invView;uniform vec4 projectionXY;uniform vec2 depthTerms;
uniform int occlusionMode,giSamples,reflectionSteps,iblEnabled,giMode,lightingPass,useBounceHistory;
#ifdef JSD_EXTRA_UNITS
uniform sampler2D bounceHistory;
uniform sampler3D giVolume;
uniform int worldGI,giRays,giSteps,giFrame;uniform vec3 giOrigin;uniform float giVoxel;
#endif
uniform vec3 skyColor,groundColor;uniform float environmentRotation,ambientIntensity;
uniform samplerBuffer rayGeometry;
uniform int rayGeometryWords,worldRayVisits;
uniform vec3 worldSun,worldSunColor;
uniform float worldSunIntensity,wetGround;
#ifdef JSD_IRRADIANCE_ATLAS
uniform sampler2D bakedIrradiance;
uniform vec3 irradianceOrigin,irradianceInvSpacing,irradianceCells;
uniform float irradianceStrength,irradianceWidth;
float overheadCover(vec3 world){
 if(irradianceStrength<=0.||irradianceWidth<=0.)return 0.;
 vec2 f=(world.xz-irradianceOrigin.xz)*irradianceInvSpacing.xz/(irradianceCells.xz-1.);
 if(any(lessThan(f,vec2(0)))||any(greaterThan(f,vec2(1))))return 0.;
 vec2 uv=vec2(f.x,(irradianceCells.z+f.y*irradianceWidth)/(irradianceCells.z+irradianceWidth));
 vec4 mask=textureLod(bakedIrradiance,uv,0.);
 vec2 gap=irradianceOrigin.y+mask.rb*irradianceCells.y/(max(mask.ga,.01)*irradianceInvSpacing.y)-world.y;
 float deck=mask.g*smoothstep(1.45,3.8,gap.x)*(1.-smoothstep(14.,38.,gap.x));
 float walls=mask.a*smoothstep(.6,6.5,gap.y)*(1.-smoothstep(30.,40.,gap.y));
 return max(deck,walls);
}
vec3 volumeDiffuse(vec3 world,vec3 normal){
 if(irradianceStrength<=0.)return vec3(0);
 vec3 cell=(world+normal*2.-irradianceOrigin)*irradianceInvSpacing;
 vec3 edge=min(cell,irradianceCells-1.-cell);
 float border=clamp(min(edge.x,edge.z)*.25,0.,1.);
 if(border<=0.)return vec3(0);
 vec3 p=clamp(cell,vec3(0),irradianceCells-1.);
 float layer=floor(p.y),height=irradianceCells.y*irradianceCells.z;
 vec2 uv=vec2((p.x+.5)/irradianceCells.x,(p.z+.5+layer*irradianceCells.z)/height);
 float next=(p.z+.5+min(layer+1.,irradianceCells.y-1.)*irradianceCells.z)/height;
 vec2 uv2=vec2(uv.x,next);
 if(irradianceWidth!=0.){
  vec2 extent=vec2(abs(irradianceWidth),irradianceCells.z+abs(irradianceWidth));
  uv=(p.xz+.5+vec2(layer*irradianceCells.x,0.))/extent;
  uv2=uv+vec2(min(1.,irradianceCells.y-1.-layer)*irradianceCells.x/extent.x,0.);
 }
 return mix(textureLod(bakedIrradiance,uv,0.).rgb,
     textureLod(bakedIrradiance,uv2,0.).rgb,fract(p.y))*
     (irradianceStrength*border*(.74+.26*clamp(1.-normal.y,0.,1.)));
}
#endif
float viewZ(float d){return -depthTerms.y/(d*2.-1.+depthTerms.x);}
vec3 position(vec2 uv,float d){float z=viewZ(d);vec2 n=uv*2.-1.;return vec3(-z*(n.x+projectionXY.z)/projectionXY.x,-z*(n.y+projectionXY.w)/projectionXY.y,z);}
vec2 screenUV(vec3 q){return vec2(q.x*projectionXY.x+q.z*projectionXY.z,q.y*projectionXY.y+q.z*projectionXY.w)/-q.z*.5+.5;}
vec3 environmentDirection(vec3 d){float c=cos(-environmentRotation),s=sin(-environmentRotation);return vec3(c*d.x+s*d.z,d.y,-s*d.x+c*d.z);}
)GLSL")+lighting::probes+lighting::ambient+lighting::surfaceFlags+
#define JSD_REACH_TEXT(...) #__VA_ARGS__
#include "dx12/shaders/reflection_reach.inc"
#undef JSD_REACH_TEXT
R"GLSL(
vec3 radianceAt(vec2 uv,float lod){vec3 value=textureLod(source,uv,lod).rgb;if(denoiseDirect!=0)value+=textureLod(directFiltered,uv,lod).rgb-textureLod(directRaw,uv,lod).rgb;return max(value,vec3(0));}
vec4 traceReflection(vec3 origin,vec3 ray,float closeFilm,float reach){
 vec3 q=origin;float previous=1.,travel=0.;
 vec4 best=vec4(0);int brackets=0;
 float limit=92.*reach;
 float stride=max(.052,-origin.z*.0025);
 for(int i=0;i<96;i++){if(i>=reflectionSteps)break;
  // Move the first depth sample closer to a puddle, then restore the
  // original stride by sample three. Never add steps to the trace.
  float stepLength=stride+min(2.4,float(i*i)*.00105);
  if(i==0)stepLength-=stride*.69*closeFilm;
  if(i==2)stepLength+=stride*.69*closeFilm;
  q+=ray*stepLength;travel+=stepLength;
  if(q.z>=-.08||travel>limit)break;vec2 uv=screenUV(q);
  if(any(lessThan(uv,vec2(.002)))||any(greaterThan(uv,vec2(.998))))break;
  float d=textureLod(depthMap,uv,0.).r;if(d>=.999999){previous=1.;continue;}
  float hitZ=viewZ(d),delta=hitZ-q.z,thickness=.037+travel*.009-q.z*.002;
  if(delta>0.&&delta<thickness+stepLength&&previous<=0.&&(i>1||closeFilm>.001)){
   vec3 lo=q-ray*stepLength,hi=q;
   float frontZ=lo.z+previous;
   for(int k=0;k<5;k++){vec3 mid=(lo+hi)*.5;vec2 m=screenUV(mid);
    float z=viewZ(textureLod(depthMap,m,0.).r);
    if(z>mid.z){hi=mid;hitZ=z;}else{lo=mid;frontZ=z;}}
   uv=screenUV(hi);float gap=hitZ-hi.z;
   vec3 hn=normalize(mat3(view)*(textureLod(normalMap,uv,0.).xyz*2.-1.));
   float edge=smoothstep(.008,.123,min(min(uv.x,uv.y),min(1.-uv.x,1.-uv.y)));
   // Crossing a projected edge is not evidence that the ray reached
   // the surface. Keep the environment at unresolved depth jumps.
   float continuity=1.-smoothstep(1.5*thickness,4.*thickness,abs(hi.z+gap-frontZ));
   // A contacting tyre can be much closer than the normal self-hit
   // cutoff. Require a front-facing surface and a resolved depth crossing.
   float separate=mix(smoothstep(.18,.52,travel),smoothstep(.016,.095,dot(hi-origin,ray)),closeFilm);
   float confidence=edge*(1.-smoothstep(.5*thickness,1.45*thickness,abs(gap)))*
                    smoothstep(.035,.31,dot(hn,-ray))*separate*mix(.12,1.,continuity);
   if(confidence>.01){
    float t=reflectionRootFraction(gap,lo.z-frontZ,continuity);
    vec3 contact=mix(hi,lo,t);
    float distanceAlongRay=dot(contact-origin,ray);
    float footprint=distanceAlongRay*float(textureSize(source,0).y)*.136/max(-contact.z,.8);
    confidence*=1.-smoothstep(.75*limit,limit,distanceAlongRay);
    if(confidence>best.a)best=vec4(screenUV(contact),footprint,confidence);
    if(best.a>=.55)return best;
   }
   if(++brackets>=3)break;
  }previous=delta;
 }return best;
}
vec3 reflectionFallback(vec3 world,vec3 ray,float rough,vec2 weights){
 vec3 radiance=backgroundSpecular(ray,rough);
 return probeSpecular(radiance,world,ray,rough,weights);
}
vec3 reciprocalRay(vec3 ray){
 vec3 signRay=mix(vec3(-1.),vec3(1.),greaterThanEqual(ray,vec3(0.)));
 return signRay/max(abs(ray),vec3(1.e-6));
}
vec2 rayInterval(vec3 origin,vec3 inverseRay,vec3 low,vec3 high){
 vec3 a=(low-origin)*inverseRay,b=(high-origin)*inverseRay;
 vec3 nearPlane=min(a,b),farPlane=max(a,b);
 return vec2(max(nearPlane.x,max(nearPlane.y,nearPlane.z)),min(farPlane.x,min(farPlane.y,farPlane.z)));
}
vec3 yawRay(vec3 direction,float cosine,float sine){
 return vec3(cosine*direction.x+sine*direction.z,direction.y,-sine*direction.x+cosine*direction.z);
}
vec4 traceWorld(vec3 origin,vec3 ray){
 vec3 inverseRay=reciprocalRay(ray);
 float closest=96.;
 vec3 selectedNormal=vec3(0),color=vec3(0);float windows=0.;
 int node=0;
 for(int visits=0;visits<64;++visits){
  if(visits>=worldRayVisits||node>=rayGeometryWords)break;
  vec4 low=texelFetch(rayGeometry,node),high=texelFetch(rayGeometry,node+1);
  vec2 span=rayInterval(origin,inverseRay,low.xyz,high.xyz);
  int next=int(high.w);
  if(span.y<max(.045,span.x)||span.x>=closest){node=next;continue;}
  if(low.w<.5){node+=2;continue;}
  vec4 center=texelFetch(rayGeometry,node+2),extent=texelFetch(rayGeometry,node+3);
  vec3 localPosition=yawRay(origin-center.xyz,center.w,-extent.w);
  vec3 localRay=yawRay(ray,center.w,-extent.w);
  vec2 hit=rayInterval(localPosition,reciprocalRay(localRay),-extent.xyz,extent.xyz);
  if(hit.x>.045&&hit.y>=hit.x&&hit.x<closest){
   closest=hit.x;
   vec3 location=(localPosition+localRay*hit.x)/extent.xyz,side=abs(location);
   selectedNormal=yawRay(side.x>=max(side.y,side.z)?vec3(sign(location.x),0,0):
        side.y>=side.z?vec3(0,sign(location.y),0):vec3(0,0,sign(location.z)),center.w,extent.w);
   vec4 material=texelFetch(rayGeometry,node+4);
   color=material.rgb;windows=material.w*(1.-abs(selectedNormal.y));
  }
  node=next;
 }
 if(closest>=96.)return vec4(0);
 vec3 irradiance=mix(groundColor,skyColor,selectedNormal.y*.5+.5)*ambientIntensity;
 irradiance+=worldSunColor*(.32*worldSunIntensity*max(0.,dot(selectedNormal,worldSun)));
 float dusk=1.-smoothstep(-.09,.28,worldSun.y);
 vec3 radiance=color*irradiance+windows*dusk*vec3(.39,.29,.20);
 return vec4(radiance,.70*(1.-smoothstep(50.,96.,closest)));
}
vec3 resolveLobe(vec3 world,vec3 ray,float rough,vec2 weights,vec4 hit,vec4 worldHit,float start,float end,float ao,float film){
 vec3 fallback=reflectionFallback(world,ray,rough,weights);
 // A resolved ray already contains visibility in its direction.
 // Reserve hemisphere occlusion for the untraced part of the lobe.
 fallback=mix(fallback*ao,worldHit.rgb,worldHit.a*(1.-smoothstep(.16,.39,rough)));
 float confidence=hit.a*(1.-smoothstep(start,end,rough));
 if(confidence<=0.)return fallback;
 // A wet road stretches the reflected source along the projected up axis.
 // Use a narrower mip across the reflection and two extra depth-aware taps
 // along it. Smoothly approach the native bilinear footprint near contact.
 float radius=rough*rough*hit.z;
 float stretch=film*smoothstep(.55,2.,radius);
 float width=radius*(1.-.39*stretch);
 float lod=min(.5*log2(1.+width*width),7.);
 vec3 color=radianceAt(hit.xy,lod);
 if(stretch>.001){
  vec2 size=vec2(textureSize(source,0));
  vec2 axis=view[1].xy*projectionXY.xy*size;
  vec2 delta=axis/max(1.,length(axis))*min(11.,radius*1.14)/size;
  float z=viewZ(textureLod(depthMap,hit.xy,0.).r);
  float tolerance=max(.12,-z*(.018+.032*rough));
  float sum=1.;
  for(int i=-1;i<=1;i+=2){
   vec2 at=hit.xy+float(i)*delta;
   float d=textureLod(depthMap,at,0.).r;
   float weight=.55*stretch*(1.-smoothstep(.3*tolerance,tolerance,abs(viewZ(d)-z)));
   color+=radianceAt(at,lod)*weight;
   sum+=weight;
  }
  color/=sum;
 }
 return mix(fallback,color,confidence);
}
#ifdef JSD_EXTRA_UNITS
// Diffuse light gathered by marching cosine-distributed rays through the world radiance volume. A voxel holds
// premultiplied radiance and occupancy, so a ray accumulates what it passes until something blocks it.
vec3 worldBounce(vec3 world,vec3 n,ivec2 pixel){
 vec3 up=abs(n.y)<.99?vec3(0,1,0):vec3(1,0,0);
 vec3 tangent=normalize(cross(up,n)),bitangent=cross(n,tangent);
 float jitter=fract(52.9829189*fract(dot(vec2(pixel),vec2(.06711056,.00583715))+float(giFrame)*.61803399));
 vec3 start=world+n*giVoxel*1.5;
 vec3 sum=vec3(0);
 for(int i=0;i<12;i++){if(i>=giRays)break;
  float u=(float(i)+jitter)/float(giRays),angle=6.2831853*fract(float(i)*.618034+jitter*3.7),radius=sqrt(u);
  vec3 direction=normalize(tangent*cos(angle)*radius+bitangent*sin(angle)*radius+n*sqrt(max(1.-u,0.)));
  float travel=giVoxel*1.2,stride=giVoxel*.9,transmittance=1.;
  vec3 gathered=vec3(0);
  for(int s=0;s<24;s++){if(s>=giSteps)break;
   vec3 uvw=(start+direction*travel-giOrigin)/(giVoxel*64.);
   if(any(lessThan(uvw,vec3(0)))||any(greaterThan(uvw,vec3(1))))break;
   vec4 voxel=textureLod(giVolume,uvw,0.);
   gathered+=transmittance*voxel.rgb;
   transmittance*=1.-voxel.a;
   if(transmittance<.03)break;
   travel+=stride;stride*=1.22;
  }
  sum+=gathered;
 }
 return sum/float(giRays);
}
#endif
float specularOcclusion(float nv,float ao,float rough){return clamp(pow(nv+ao,exp2(-16.*rough-1.))-1.+ao,0.,1.);}
float contactOcclusion(vec3 p,vec3 n){
 float distance=-p.z;
 if(distance>=32.)return 1.;
 // Sample a small world-space neighbourhood and reject distant silhouette depth.
 const vec2 directions[4]=vec2[4](vec2(.36,.76),vec2(-.72,.33),vec2(-.41,-.63),vec2(.74,-.32));
 vec2 spread=projectionXY.xy*(.40/max(distance,.12));
 float covered=0.;
 for(int i=0;i<4;++i){
  vec2 uv=texcoord+directions[i]*spread;
  if(any(lessThanEqual(uv,vec2(0)))||any(greaterThanEqual(uv,vec2(1))))continue;
  vec3 offset=position(uv,texture(depthMap,uv).r)-p;
  float squared=dot(offset,offset);
  float support=clamp(1.-squared*1.5625,0.,1.);
  float hemisphere=clamp((dot(offset,n)-.032)*1.35*inversesqrt(max(squared,.0036)),0.,1.);
  covered+=hemisphere*support;
 }
 return 1.-covered*.16*(1.-smoothstep(18.,32.,distance));
}
float filteredOcclusion(float z,vec3 n) {
 ivec2 size=textureSize(aoMap,0);
 vec2 coordinate=texcoord*vec2(size)-.5,f=fract(coordinate);
 ivec2 origin=ivec2(floor(coordinate));
 float sum=0.,total=0.;
 for(int j=0;j<2;j++)for(int i=0;i<2;i++){
  ivec2 p=clamp(origin+ivec2(i,j),ivec2(0),size-1);
  vec2 uv=(vec2(p)+.5)/vec2(size);
  float dd=abs(z-viewZ(texture(depthMap,uv).r));
  vec3 normal=normalize(texture(normalMap,uv).xyz*2.-1.);
  float weight=(i==0?1.-f.x:f.x)*(j==0?1.-f.y:f.y)*pow(max(0.,dot(n,normal)),8.);
  weight*=exp(-dd/max(.08,-z*.018));
  total+=weight;sum+=weight*texelFetch(aoMap,p,0).r;
 }
 return (sum+.001)/(total+.001);
}
void main(){
 ivec2 pixel=min(ivec2(texcoord*vec2(textureSize(depthMap,0))),textureSize(depthMap,0)-1);
 float depth=texelFetch(depthMap,pixel,0).r;
 if(depth>=.999999){outputColor=lightingPass==0?vec4(texture(source,texcoord).rgb,1):vec4(0);return;}
 vec4 normalSample=texelFetch(normalMap,pixel,0);
 bool probeSpecularOnly=unpackProbeReflections(normalSample.a);
 // Resolve probe-only paint at scene resolution. Exit before gathering the
 // four neighbouring AO, normal and depth triplets in the reflection pass.
 if(lightingPass==2&&probeSpecularOnly){outputColor=vec4(0.,0.,0.,-1.);return;}
 // Trace from the very same full-resolution pixel that supplied the
 // normal and depth. Half a texel shifts a grazing ray off its surface.
 vec2 receiverUv=lightingPass==2?(vec2(pixel)+.5)/vec2(textureSize(depthMap,0)):texcoord;
 vec3 p=position(receiverUv,depth),nw=normalize(normalSample.xyz*2.-1.),n=normalize(mat3(view)*nw),v=normalize(-p);
 vec3 world=(invView*vec4(p,1)).xyz;vec4 surface=texelFetch(surfaceMap,pixel,0),albedo=texelFetch(albedoMap,pixel,0);
 float rough=surface.x,metal=surface.y;
 float ao=occlusionMode==1&&lightingPass!=1?filteredOcclusion(p.z,nw):
     occlusionMode==2&&lightingPass==0?contactOcclusion(p,n):1.;
 float coat=albedo.a,coatRough=clamp(unpackCoatRoughness(normalSample.a),.06,1.);
 float indirectSpecular=unpackIndirectSpecular(surface.a);
 if(lightingPass==0){
  vec3 base=radianceAt(texcoord,0.);
  if(customLighting!=0){outputColor=vec4(clamp(base*(.4+.6*ao),vec3(0),vec3(60000)),1);return;}
  vec3 vw=normalize(mat3(invView)*v);
  vec3 indirect=indirectLighting(albedo.rgb,nw,vw,rough,metal,world,surface.z,coat,coatRough,indirectSpecular,true,probeSpecularOnly);
#ifdef JSD_IRRADIANCE_ATLAS
  float cover=overheadCover(world);
  indirect*=1.-cover*mix(.64,.34,clamp(metal+coat,0.,1.));
  indirect+=volumeDiffuse(world,nw)*albedo.rgb*((1.-metal)*surface.z*(1.-cover*.22));
#endif
  vec3 result=base+indirect*ao;
  outputColor=vec4(clamp(result,vec3(0),vec3(60000)),1);return;
 }
 if(lightingPass==1){vec3 bounce=vec3(0);float total=0.;
#ifdef JSD_EXTRA_UNITS
  if(worldGI!=0){outputColor=vec4(worldBounce(world,nw,pixel)*albedo.rgb*(1.-metal),0);return;}
#endif
  for(int i=0;i<32;i++){if(i>=giSamples)break;float a=float(i)*2.399963,scale=sqrt((float(i)+.5)/float(giSamples));
   vec2 uv=texcoord+vec2(cos(a),sin(a))*.14*scale/max(1.,-p.z*.045);
   if(any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1))))continue;
   float d=texture(depthMap,uv).r;if(d>=.999999)continue;vec3 q=position(uv,d),delta=q-p;float distance=length(delta);
   if(distance<.12||distance>7.)continue;vec3 direction=delta/distance;
   vec3 qn=normalize(mat3(view)*(texture(normalMap,uv).xyz*2.-1.));
   float edge=min(min(uv.x,uv.y),min(1.-uv.x,1.-uv.y));
   float weight=max(dot(n,direction),0.)*max(dot(qn,-direction),0.)*exp(-distance*.4)*smoothstep(0.,.06,edge);
   vec3 radiance=radianceAt(uv,1.);
#ifdef JSD_EXTRA_UNITS
   // Light the sampled surface itself received last frame is what a further bounce carries toward this pixel.
   if(useBounceHistory!=0)radiance+=textureLod(bounceHistory,uv,0.).rgb;
#endif
   bounce+=min(radiance,vec3(12))*weight;total+=weight;
  }
  outputColor=vec4(bounce/max(total,1.)*albedo.rgb*(1.-metal)*.32,0);return;
 }
 vec3 result=vec3(0);
 float response=mix(rough,min(rough,coatRough),coat);
 if(reflectionSteps>0&&indirectSpecular>0.){
  float nv=clamp(dot(n,v),.001,1.);
  float specAO=specularOcclusion(nv,ao,rough),coatAO=coat>.012?specularOcclusion(nv,ao,coatRough):0.;
  vec3 reflected=normalize(reflect(-v,n)),worldRay=normalize(mat3(invView)*reflected);
  vec2 pw=probeWeights(world,true);
  float film=reflectionFilmWeight(wetGround,nw.y,invView[3].y-world.y,response);
  float closeFilm=film*(1.-smoothstep(8.,18.,-p.z));
  float bias=mix(clamp(-p.z*.0025,.028,.095),max(.005,-p.z*.0011),closeFilm);
  vec3 origin=p+n*bias;
  // One intersection serves both GGX lobes. Roughness changes only the radiance mip.
  float reach=roadTraceReach(-p.z,nw.y,response);
  float tracedShare=smoothstep(0.,.30,reach);
  vec4 hit=vec4(0);
  if(reach>0.&&(rough<.80||(coatAO>0.&&coatRough<.76))){
   hit=traceReflection(origin,reflected,closeFilm,reach);
   hit.a*=tracedShare;
  }
  vec4 worldHit=vec4(0);
  if(rayGeometryWords>0&&tracedShare>0.&&hit.a<.68&&coat>.36&&coatRough<.32&&nw.y>.60&&-p.z<68.&&worldRay.y<.64){
   worldHit=traceWorld(world+nw*.052,worldRay);
   worldHit.a*=tracedShare*(1.-smoothstep(42.,68.,-p.z))*(1.-smoothstep(.40,.68,hit.a));
  }
  vec3 radiance=resolveLobe(world,worldRay,rough,pw,hit,worldHit,.49,.80,specAO,film);
  vec3 f0=mix(vec3(.04),albedo.rgb,metal);
  float coatF=.04+.96*pow5Unit(1.-nv);
  float transmission=1.-coat*coatF;
  result+=radiance*reflectedEnergy(f0,materialDfg(nv,rough))*transmission*transmission;
  if(coat>.012){
   vec3 coatRadiance=resolveLobe(world,worldRay,coatRough,pw,hit,worldHit,.42,.76,coatAO,film);
   result+=coatRadiance*coatF*coat;
  }
 }
 outputColor=vec4(clamp(result*indirectSpecular,vec3(0),vec3(60000)),response);
})GLSL";
// The extra texture units hold the bounce history and the world radiance volume; a context without them skips both.
inline std::string hybridLighting(bool extraUnits,bool irradianceAtlas) {
    auto source = hybridLightingFragment;
    if (extraUnits)
        source.insert(source.find("#define BLEND_LOCAL_PROBES"), "#define JSD_EXTRA_UNITS\n");
    if (irradianceAtlas)
        source.insert(source.find("#define BLEND_LOCAL_PROBES"), "#define JSD_IRRADIANCE_ATLAS\n");
    return source;
}
}
