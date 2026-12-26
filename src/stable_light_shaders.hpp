#pragma once
#include <string>
#include "temporal_color.hpp"
#include "lighting_shaders.hpp"
namespace rf::gfx::shader {
inline constexpr char geometryFragment[]=R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D normals,motion,depthMap;
void main(){
 ivec2 pixel=min(ivec2(texcoord*vec2(textureSize(depthMap,0))),textureSize(depthMap,0)-1);
 float depth=texelFetch(depthMap,pixel,0).r;
 color=depth>=.999999?vec4(0):vec4(texelFetch(normals,pixel,0).rgb,texelFetch(motion,pixel,0).w);
}
)GLSL";

inline const std::string resolveFragment=std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D current,history,geometry,prior,motion,surface;
uniform float historyWeight;
uniform int valid;
)GLSL")+temporal::colorSpace+R"GLSL(
vec4 at(sampler2D tex,ivec2 p){
 return texelFetch(tex,clamp(p,ivec2(0),textureSize(tex,0)-1),0);
}
void main(){
 ivec2 pixel=ivec2(gl_FragCoord.xy);
 vec4 g=at(geometry,pixel);
 if(g.a<=0.){color=vec4(0);return;}
 vec4 sampleValue=at(current,pixel);
 vec3 n=g.rgb*2.-1.,value=sampleValue.rgb;
 vec3 low=temporalEncode(value),high=low,sum=value;
 float count=1.;
 for(int i=0;i<4;++i){
  ivec2 offset=i<2?ivec2(i==0?1:-1,0):ivec2(0,i==2?1:-1);
  ivec2 uv=pixel+offset;
  vec4 other=at(geometry,uv);
  float dd=abs(other.a-g.a);
  if(other.a<=0.||dd>max(.09,g.a*.035)||dot(n,other.rgb*2.-1.)<.88)continue;
  vec4 c=at(current,uv);
  if(abs(c.a-sampleValue.a)>.14)continue;
  vec3 encoded=temporalEncode(c.rgb);
  low=min(low,encoded);high=max(high,encoded);
  float weight=.28*exp(-dd/max(.037,g.a*.018));
  sum+=c.rgb*weight;count+=weight;
 }
 vec3 filtered=sum/count;
 vec4 mv=at(motion,ivec2(texcoord*vec2(textureSize(motion,0))));
 vec2 prev=texcoord-mv.xy;
 if(valid!=0&&mv.z>0.&&all(greaterThan(prev,vec2(0)))&&all(lessThan(prev,vec2(1)))){
  ivec2 pp=ivec2(prev*vec2(textureSize(prior,0)));
  vec4 last=at(prior,pp);
  vec4 held=at(history,pp);
  if(last.a>0.&&abs(last.a-mv.z)<max(.065,abs(mv.z)*.014)&&dot(n,last.rgb*2.-1.)>.90&&abs(held.a-sampleValue.a)<.13){
   float reactive=step(.5,at(surface,ivec2(texcoord*vec2(textureSize(surface,0)))).a);
   vec3 pad=(high-low)*.12+vec3(.0026,.0019,.0019);
   vec3 previousColor=temporalEncode(held.rgb);
   vec3 old=temporalClip(previousColor,low-pad,high+pad);
   float divergence=length(previousColor-old)/max(.035,length(old));
   float agreement=1.-smoothstep(.15,.55,divergence);
   float velocity=length(mv.xy*vec2(textureSize(current,0)));
   // Fast-moving shop lights may still be inside a high-contrast neighborhood.
   float change=length(previousColor-temporalEncode(filtered))/max(.055,length(previousColor));
   float trailing=smoothstep(.22,.85,change)*smoothstep(.75,5.5,velocity);
   float weight=historyWeight*agreement*(1.-.76*trailing)/(1.+.13*velocity)*(1.-.77*reactive);
   filtered=temporalDecode(mix(temporalEncode(filtered),old,weight));
  }
 }
 color=vec4(filtered,sampleValue.a);
}
)GLSL";

inline const std::string addFragment=std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D reflections,bounce,geometry,normals,motion,depthMap,surface,albedo,planarMap;
uniform int useReflection,useBounce,usePlanar;
uniform mat4 sceneInvVP,planarVP;
uniform vec3 cameraEye;
uniform float planeHeight;
)GLSL")+lighting::surfaceFlags+R"GLSL(
vec3 applyPlanar(vec3 fallback,float depth,float d,vec3 n,vec4 material,vec4 base,float coatRough){
 if(usePlanar==0||!unpackPlanar(material.a)||d>180.)return fallback;
 vec4 point=sceneInvVP*vec4(texcoord*2.-1.,depth*2.-1.,1.);
 vec3 position=point.xyz/point.w;
 vec3 v=normalize(cameraEye-position);
 // Limit distortion in metres. Gradually return to the mean plane when
 // small ripples become subpixel, keeping far silhouettes continuous.
 float nv=clamp(dot(n,v),0.,1.);
 float horizon=1.-nv;
 float ripple=(.008+.017*horizon)*(1.-.78*smoothstep(29.,137.,d));
 vec2 displacement=n.xz*(ripple*min(d,88.)+.032);
 vec4 mirror=planarVP*vec4(position.x+displacement.x,planeHeight,position.z+displacement.y,1.);
 if(mirror.w<=0.)return fallback;
 vec2 uv=mirror.xy/mirror.w*.5+.5;
 float edge=min(min(uv.x,uv.y),1.-max(uv.x,uv.y));
 float blend=smoothstep(.012,.085,edge)*(1.-smoothstep(109.,180.,d));
 if(blend<=0.)return fallback;
 float grazing=pow(horizon,5.);
 vec3 f0=mix(vec3(.0204),base.rgb,material.g);
 float coat=(.0204+.9796*grazing)*base.a;
 float rough=mix(material.r,coatRough,base.a*.72);
 // Convert the roughness footprint to an equivalent box width in texels.
 // Filtering successive levels avoids a repeated five-image ghost at glancing angles.
 float captureScale=clamp(float(textureSize(planarMap,0).y)/360.,.55,1.5);
 float footprint=max(1.,captureScale*(.85+rough*rough*15.+.72*horizon*horizon));
 vec3 radiance=textureLod(planarMap,uv,log2(footprint)).rgb;
 vec3 reflected=radiance*mix(f0+(1.-f0)*grazing,vec3(1),coat);
 return mix(fallback,reflected*unpackIndirectSpecular(material.a),blend);
}
void main(){
 float depth=texture(depthMap,texcoord).r;
 if(depth>=.999999){color=vec4(0);return;}
 vec4 normal=texture(normals,texcoord);
 vec3 n=normalize(normal.rgb*2.-1.);
 float d=texture(motion,texcoord).w;
 vec4 material=texture(surface,texcoord),base=texture(albedo,texcoord);
 float coatRough=unpackCoatRoughness(normal.a);
 float r=material.r,rough=mix(r,min(r,coatRough),base.a);
 bool traceSurface=useReflection!=0&&!unpackProbeReflections(normal.a);
 ivec2 dim=textureSize(geometry,0);
 vec2 p=texcoord*vec2(dim)-.5, fraction=fract(p);
 ivec2 origin=ivec2(floor(p));
 vec3 reflection=vec3(0),indirect=vec3(0);float reflectionWeight=0.,indirectWeight=0.;
 for(int y=0;y<=1;++y)for(int x=0;x<=1;++x){
  ivec2 q=clamp(origin+ivec2(x,y),ivec2(0),dim-1);
  vec4 g=texelFetch(geometry,q,0);
  if(g.a<=0.)continue;
  float dd=abs(d-g.a), facing=max(0.,dot(n,g.rgb*2.-1.));
  float w=(x==0?1.-fraction.x:fraction.x)*(y==0?1.-fraction.y:fraction.y);
  w*=pow(facing,16.)*exp(-dd/max(.04,d*.026));
  if(traceSurface){
   vec4 sampleValue=texelFetch(reflections,q,0);
   float materialWeight=w*(1.-smoothstep(.048,.23,abs(sampleValue.a-rough)));
   reflection+=sampleValue.rgb*materialWeight;
   reflectionWeight+=materialWeight;
  }
  if(useBounce!=0){indirect+=texelFetch(bounce,q,0).rgb*w;indirectWeight+=w;}
 }
 vec3 specular=applyPlanar(reflection/max(reflectionWeight,.06),depth,d,n,material,base,coatRough);
 color=vec4(specular+indirect/max(indirectWeight,.06),0.);
}
)GLSL";
} // namespace rf::gfx::shader
