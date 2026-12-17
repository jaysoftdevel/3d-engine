#pragma once
#include <string>
#include "sky_shader.hpp"
#include "fog_shader.hpp"
namespace rf::gfx::cinematic {
inline const char *skyVertex = R"GLSL(#version 460 core
out vec2 texcoord;void main(){texcoord=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(texcoord*2.-1.,1,1);})GLSL";
inline const std::string sky = std::string(R"GLSL(#version 460 core
in vec2 texcoord;
uniform sampler3D noiseVolume;
uniform mat4 invProjection,invView,previousVP,starOrientation;
uniform float starIntensity;uniform int starSeed,airlessSky;
uniform vec3 moonDirection;
uniform float moonAngularRadius,moonIntensity;
uniform vec3 eye,wind;
uniform float farDistance,skyTime,cloudDensity,cloudBase,cloudThickness;
uniform int cloudSteps;
layout(location=0)out vec4 color;layout(location=1)out vec4 normal;
layout(location=2)out vec4 surface;layout(location=3)out vec4 motion;
)GLSL")+shader::skyDome+R"GLSL(
float density(vec3 p){
 float h=(p.y-cloudBase)/cloudThickness;
 vec3 drift=p+wind*skyTime*.46;
 // Rotate and stretch the sampling volume so its lattice does not line up with the horizon.
 vec3 q=vec3(drift.x*.83-drift.z*.56,drift.y*1.52,drift.x*.56+drift.z*.83);
 float shape=textureLod(noiseVolume,q*.00040,0.).r;
 float detail=textureLod(noiseVolume,(q.zyx+vec3(112.,43.,81.))*.00117,0.).g;
 float edge=smoothstep(0.,.21,h)*(1.-smoothstep(.70,1.,h));
 float cover=smoothstep(1.-coverage,1.-coverage+.16,shape*.84+detail*.16);
 return cover*edge*cloudDensity*.0048;
}
vec3 cloudLayer(vec3 background,vec3 direction){
 if(cloudSteps<=0 || direction.y<=.021)return background;
 float entry=max(0.,(cloudBase-eye.y)/direction.y);
 float exitPoint=(cloudBase+cloudThickness-eye.y)/direction.y;
 if(exitPoint<=entry)return background;
 float stepSize=min((exitPoint-entry)/float(cloudSteps),142.);
 // Interleaved stratification breaks up the evenly spaced horizontal integration slices.
 float jitter=fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))));
 float phase=mix(.22,.78,jitter),transmittance=1.;
 vec3 scattered=vec3(0);
 float sunStrength=smoothstep(-.15,.20,sun.y);
 vec3 ambient=mix(vec3(.077,.125,.211),vec3(.27,.34,.43),sunStrength);
 float forward=.31+1.10*pow(max(dot(direction,sun),0.),8.);
 for(int i=0;i<32;++i){
  if(i>=cloudSteps || transmittance<.018)break;
  vec3 point=eye+direction*(entry+(float(i)+phase)*stepSize);
  float amount=density(point);
  if(amount<=.00001)continue;
  float transmission=exp(-amount*stepSize);
  float sunlight=density(point+sun*28.)*28.+density(point+sun*58.)*42.;
  vec3 illumination=ambient+sunColor*(forward*sunStrength*exp(-sunlight));
  scattered+=transmittance*(1.-transmission)*illumination;
  transmittance*=transmission;
 }
 return mix(background,background*transmittance+scattered,smoothstep(.021,.10,direction.y));
}
uint starHash(uvec3 p){p=p*1664525u+1013904223u;p.x+=p.y*p.z;p.y+=p.z*p.x;p.z+=p.x*p.y;p^=p>>16u;return p.x^p.y^p.z^uint(starSeed);}
vec3 stars(vec3 direction){
 if(starIntensity<=0.)return vec3(0);
 vec3 ray=normalize(mat3(starOrientation)*direction),p=ray*210.;ivec3 cell=ivec3(floor(p));
 float footprint=max(.035,length(fwidth(p))*.44);vec3 result=vec3(0);
 for(int z=-1;z<=1;++z)for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
  ivec3 c=cell+ivec3(x,y,z);uint h=starHash(uvec3(c));if((h&1023u)>12u)continue;
  vec3 random=vec3(float((h>>10u)&127u),float((h>>17u)&127u),float((h>>24u)&127u))/127.;
  vec3 candidate=vec3(c)+random;if(abs(length(candidate)-210.)>.45)continue;
  vec3 star=normalize(candidate)*210.;float distance=length(p-star);
  float radius=.060+.085*random.x*random.x,width=sqrt(radius*radius+footprint*footprint);
  float energy=radius*radius/(width*width)*exp(-distance*distance/(width*width));
  vec3 tint=mix(vec3(.70,.82,1.),vec3(1.,.87,.67),random.y);
  result+=tint*energy*(2.+7.*pow(random.z,8.));
 }
 float heightFade=explicitSunDisc!=0?smoothstep(.04,.31,direction.y):smoothstep(-.022,.008,ray.y);
 return result*starIntensity*heightFade;
}
vec3 lunarDisc(vec3 background,vec3 direction){
 if(moonIntensity<=0.)return background;
 vec3 offset=direction-moonDirection;
 float radiusSquared=moonAngularRadius*moonAngularRadius;
 float distanceSquared=dot(offset,offset),edge=max(1e-7,.55*fwidth(distanceSquared));
 float opacity=1.-smoothstep(radiusSquared-edge,radiusSquared+edge,distanceSquared);
 float heightFade=smoothstep(-.008,.06,direction.y);
 float halo=.025*exp(-distanceSquared/(radiusSquared*13.));
 vec3 tint=mix(vec3(1.,.79,.61),vec3(.88,.92,1.),smoothstep(.07,.53,moonDirection.y));
 if(opacity<=0.)return background+tint*(halo*moonIntensity*heightFade);
 vec3 east=normalize(cross(abs(moonDirection.y)<.98?vec3(0,1,0):vec3(0,0,1),moonDirection));
 vec3 north=cross(moonDirection,east);
 vec2 p=vec2(dot(offset,east),dot(offset,north))/moonAngularRadius;
 float limb=sqrt(max(0.,1.-dot(p,p)));
 vec3 normal=normalize(east*p.x+north*p.y-moonDirection*limb);
 float light=.018+.982*sqrt(max(0.,dot(normal,sun)));
 vec2 maria=p-vec2(-.28,.25),seas=p-vec2(.34,-.14),crater=p-vec2(-.38,-.47);
 float albedo=.96-.29*exp(-8.*dot(maria,maria))-.22*exp(-14.*dot(seas,seas))+.12*exp(-65.*dot(crater,crater));
 return mix(background,tint*(moonIntensity*light*albedo),opacity*heightFade*smoothstep(0.,.20,moonIntensity))+
    tint*(halo*moonIntensity*heightFade);
}
void main(){vec4 p=invProjection*vec4(texcoord*2.-1.,1,1);vec3 d=normalize(mat3(invView)*(p.xyz/p.w));vec4 old=previousVP*vec4(d,0);vec2 previousUV=abs(old.w)>.0001?old.xy/old.w*.5+.5:texcoord;vec3 background=skyDomeColor(d,skyColor*.4);
background+=stars(d);
background=lunarDisc(background,d);
if(airlessSky!=0 && explicitSunDisc==0){float disc=smoothstep(cos(.0050),cos(.0043),dot(d,sun));background+=sunColor*disc*12.;}
if(atmosphereEnabled!=0)background=cloudLayer(background,d);
color=vec4(clamp(background,vec3(0),vec3(60000)),1);normal=vec4(.5,1,.5,1);surface=vec4(1,0,1,0);motion=vec4(texcoord-previousUV,farDistance,farDistance);}
)GLSL";
inline const char *particleVertex = R"GLSL(#version 460 core
layout(location=0)in vec4 centerSize;layout(location=1)in vec4 velocityStretch;
layout(location=2)in vec4 rgba;layout(location=3)in vec4 properties;
layout(location=4)in vec4 flight;
layout(location=5)in vec4 windHeight;
layout(location=6)in vec4 groundNormal;
uniform mat4 vp,view;uniform vec3 right,up;uniform float projectionHeight;
out vec2 uv;out vec4 tint;out vec4 options;out float linearDepth;out vec3 world;
void main(){
 vec2 corners[6]=vec2[](vec2(-1,-1),vec2(1,-1),vec2(1,1),vec2(-1,-1),vec2(1,1),vec2(-1,1));
 uv=corners[gl_VertexID];float a=properties.x;
 vec2 q=mat2(cos(a),-sin(a),sin(a),cos(a))*uv;
 vec3 along=right,across=up;float extent=1.,size=centerSize.w;
 vec3 center=centerSize.xyz,velocity=velocityStretch.xyz;
 tint=rgba;
 if(flight.w>0.){
  float t=flight.x,g=flight.y,drag=flight.z;
  vec3 gravity=vec3(0,g,0);
  if(drag<.015){
   center+=(velocity+.5*gravity*t)*t;
   velocity+=gravity*t;
  }else{
   // Closed-form linear drag with wind and gravity. Re-evaluating the spawn
   // keeps every vertex in the same position at a given simulation time.
   vec3 drift=windHeight.xyz+gravity/drag,initial=velocity-drift;
   float decay=exp(-drag*t);
   center+=drift*t+initial*((1.-decay)/drag);
   velocity=drift+initial*decay;
  }
  if(dot(groundNormal.xyz,groundNormal.xyz)>.5)
   tint.a*=smoothstep(.006,.026,dot(center,groundNormal.xyz)-windHeight.w);
  float life=max(0.,1.-properties.z);
  tint.a*=sqrt(life)*(properties.w==2.?1.:life);
  if(properties.w==7.)size*=1.+properties.z*1.65;
  if(properties.w==8.)size*=1.+properties.z*2.65;
 }
 if(properties.w>3.5 && properties.w<4.5){
  // Resolve a lamp core and soft edge even when the fixture is smaller than one pixel.
  float pixel=max(0.,-(view*vec4(center,1)).z)/projectionHeight;
  size=max(size,2.45*pixel);
  // Keep the reconstructed fringe out of the opaque background's temporal history.
  float guard=1.+1.5*pixel/size;
  uv*=guard;
  q*=guard;
 }else if(velocityStretch.w>0.){
  vec2 v=vec2(dot(velocity,right),dot(velocity,up));
  if(length(v)>.01){v=normalize(v);along=right*v.x+up*v.y;across=right*(-v.y)+up*v.x;extent+=length(velocity)*velocityStretch.w;}
 }
 world=center+(along*q.x*extent+across*q.y)*size;
 gl_Position=tint.a<.001?vec4(0,0,2,1):vp*vec4(world,1);
 linearDepth=-(view*vec4(world,1)).z;options=properties;
}
)GLSL";
inline const std::string particleFragment = std::string(R"GLSL(#version 460 core
in vec2 uv;in vec4 tint,options;in float linearDepth;in vec3 world;
uniform sampler2D depthMap;uniform sampler3D noiseVolume;uniform vec2 viewport;
uniform vec2 depthTerms;uniform vec3 eye,sun,sunColor,skyColor;uniform float sunIntensity;
uniform samplerBuffer smokeLights;
uniform usamplerBuffer smokeLightRanges,smokeLightIndices;
uniform vec4 smokeGrid;
uniform vec2 smokeGridDepth;
layout(location=0)out vec4 color;layout(location=1)out vec4 reactive;
)GLSL")+lighting::layerFog+R"GLSL(
// Antiderivative of the compact (1 - x*x)^2 light profile.
vec2 emitterIntegral(vec2 x){
 vec2 p=clamp(x,-1.,1.),q=p*p;
 return p*(1.+q*(-2./3.+q/5.));
}
float emitterCoverage(vec2 footprint,float support){
 vec2 point=uv/support,halfPixel=footprint*(.5/support);
 vec2 average=(emitterIntegral(point+halfPixel)-emitterIntegral(point-halfPixel))/(2.*halfPixel);
 return max(0.,average.x*average.y);
}
vec3 particleIncident(vec3 ray,uint limit,float asymmetry) {
 ivec4 grid=ivec4(smokeGrid);
 if(grid.x<=0 || grid.y<=0 || grid.w<=0)return vec3(0);
 ivec2 tile=min(ivec2(gl_FragCoord.xy)>>grid.z,grid.xy-1);
 float normalizedDepth=max(linearDepth,smokeGridDepth.x)/smokeGridDepth.x;
 int slice=min(int(log2(normalizedDepth)*smokeGridDepth.y),grid.w-1);
 uvec2 range=texelFetch(smokeLightRanges,(slice*grid.y+tile.y)*grid.x+tile.x).xy;
 vec3 result=vec3(0);
 for(uint j=0u;j<min(limit,range.y);++j){
  int base=int(texelFetch(smokeLightIndices,int(range.x+j)).r)*6;
  vec4 source=texelFetch(smokeLights,base);
  vec3 delta=source.xyz-world;
  float squared=dot(delta,delta),radiusSquared=source.w*source.w;
  if(squared>=radiusSquared)continue;
  vec4 energy=texelFetch(smokeLights,base+1),shape=texelFetch(smokeLights,base+3);
  float power=energy.w*texelFetch(smokeLights,base+5).w;
  if(power<=.001)continue;
  vec3 direction=delta*inversesqrt(max(.001,squared));
  float falloff=max(0.,1.-squared*squared/(radiusSquared*radiusSquared));
  float attenuation=falloff*falloff/(shape.z>.5?max(squared,max(.075,shape.w*shape.w)):1.+squared);
  if((int(shape.y)&1)!=0){
   vec4 cone=texelFetch(smokeLights,base+2);
   attenuation*=smoothstep(cone.w,shape.x,dot(-direction,cone.xyz));
  }
  float g=asymmetry;
  float phase=(1.-g*g)/pow(max(.015,1.+g*g-2.*g*dot(ray,direction)),1.5);
  result+=energy.rgb*min(18.,attenuation*power)*phase;
 }
 return result;
}
void main(){
 int style=int(options.w+.5);
 vec2 footprint=max(fwidth(uv),vec2(.0001));
 float radius=length(uv);
 if(style!=4 && radius>1.)discard;
 vec2 screen=gl_FragCoord.xy/viewport;
 float scene=depthTerms.y/(texture(depthMap,screen).r*2.-1.+depthTerms.x);
 float fade=clamp((scene-linearDepth)/max(options.y,.001),0.,1.)*tint.a;
 if(fade<.0014)discard;
 if(style==4){
  // Integrate over each pixel so a distant lamp keeps its energy across jitter and motion.
  float glow=emitterCoverage(footprint,.51)+.24*emitterCoverage(footprint,.78);
  vec3 emission=fogLayer(tint.rgb,world-eye,eye.y,true)*(fade*glow);
  color=vec4(emission,0.);
  // The opaque depth and motion buffers belong to the background behind this sprite.
  reactive=vec4(0,0,0,1);
  return;
}
float alpha=exp(-radius*radius*3.2)*(1.-smoothstep(.72,1.,radius));if(style<2){vec3 q=vec3(uv*1.15+world.xz*.017,options.z*.19);float noise=texture(noiseVolume,q*.46).g*.6+texture(noiseVolume,q*1.4).r*.4;alpha*=smoothstep(.16,.76,noise);if(style==1)alpha*=1.4;}if(style==2)alpha=(1.-smoothstep(.05,1.,abs(uv.y)))*(1.-smoothstep(.35,1.,abs(uv.x)));if(style==3)alpha=(1.-smoothstep(.35,1.,radius));
if(style==5){float width=.69*(.90-uv.y)/1.58;float edge=min(width-abs(uv.x+uv.y*.14),uv.y+.68);alpha=smoothstep(-.045,.045,edge);}
if(style==6)alpha=(1.-smoothstep(.20,1.,abs(uv.x)))*(1.-smoothstep(.17,.79,abs(uv.y)));
if(style==7){
 vec3 q=vec3(uv*.74+world.xz*.052,options.z*.24);
 float eddy=.67*texture(noiseVolume,q*.74).g+.33*texture(noiseVolume,q*1.86).r;
 alpha*=smoothstep(.23,.73,eddy);
}
if(style==8){
 vec3 q=vec3(uv*.69,options.x+options.z*.13);
 float turbulence=texture(noiseVolume,q*.52).g*.69+texture(noiseVolume,q*1.21).r*.31;
 float body=alpha*smoothstep(.22,.74,turbulence+(1.-radius)*.18);
 alpha=1.-exp(-1.52*body);
}
if(style==9){
 vec2 edge=1.-smoothstep(vec2(.04,.18),min(vec2(1),vec2(.54,.91)+.42*footprint),abs(uv));
 alpha=edge.x*edge.y*min(1.,.65/footprint.x);
}
alpha*=fade;if(alpha<.002)discard;vec3 radiance=tint.rgb;if(style<2){float phase=.12+.4*pow(max(dot(normalize(world-eye),sun),0.),8.);radiance*=skyColor*.8+sunColor*sunIntensity*phase;}
if(style>=6){
 vec3 ray=normalize(world-eye);
 float forwardPhase=max(dot(ray,sun),0.);
 float scatter=forwardPhase*forwardPhase;
 vec3 incident=skyColor*.78+sunColor*sunIntensity*(.15+.52*scatter*scatter);
 if(style==7 || style==8 || style==6){
  float gain=style==7?.29:style==8?.205:.145;
  vec3 local=particleIncident(ray,style==6?8u:32u,style==7?.33:.23);
  incident+=min(vec3(2.35),gain*local);
 }
 if(style==9 && linearDepth<42.)incident+=min(vec3(3),.35*particleIncident(ray,8u,.38))*
  (1.-smoothstep(27.,42.,linearDepth));
 radiance*=incident;
}
if(style==5)radiance*=.44+.63*smoothstep(-.10,.2,uv.x+uv.y*.36);
radiance=fogLayer(radiance,world-eye,eye.y,style==2);
color=vec4(radiance*alpha,style==2?0.:alpha);reactive=vec4(0,0,0,1);}
)GLSL";
inline const char *imageVertex = R"GLSL(#version 460 core
layout(location=0)in vec4 rectangle;layout(location=1)in vec4 region;layout(location=2)in vec4 tint;
out vec2 uv;out vec4 colorTint;
void main(){
 const vec2 corners[6]=vec2[](vec2(0,0),vec2(1,0),vec2(1,1),vec2(0,0),vec2(1,1),vec2(0,1));
 vec2 p=corners[gl_VertexID];uv=mix(region.xy,region.zw,p);colorTint=tint;
 vec2 position=rectangle.xy+p*rectangle.zw;gl_Position=vec4(position.x/640.-1.,1.-position.y/360.,0,1);
}
)GLSL";
inline const char *imageFragment = R"GLSL(#version 460 core
in vec2 uv;in vec4 colorTint;out vec4 color;uniform sampler2D source;void main(){color=texture(source,uv)*colorTint;}
)GLSL";
} // namespace rf::gfx::cinematic
