#pragma once
#include <string>
#include "sky_shader.hpp"
#include "fog_shader.hpp"
namespace rf::gfx::cinematic {
inline const char *skyVertex = R"GLSL(#version 460 core
out vec2 texcoord;void main(){texcoord=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(texcoord*2.-1.,1,1);})GLSL";
inline const std::string sky = std::string(R"GLSL(#version 460 core
in vec2 texcoord;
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
void main(){
 vec4 p=invProjection*vec4(texcoord*2.-1.,1,1);
 vec3 d=normalize(mat3(invView)*(p.xyz/p.w));
 vec4 old=previousVP*vec4(d,0);
 vec2 previousUV=abs(old.w)>.0001?old.xy/old.w*.5+.5:texcoord;
 float pixelAngle=skyPixelAngle(d);
 vec3 background=skyDomeColor(d,skyColor*.4);
 if(starIntensity>0.){
  vec3 starRay=normalize(mat3(starOrientation)*d);
  float fade=airlessSky!=0 && explicitSunDisc==0?smoothstep(-.022,.008,starRay.y):smoothstep(.035,.31,d.y);
  background+=stellarRadiance(starRay,pixelAngle,uint(starSeed)&0xffffffu)*starIntensity*fade;
 }
 background=lunarRadiance(background,d,sun,moonDirection,moonAngularRadius,moonIntensity,pixelAngle);
 if(airlessSky!=0 && explicitSunDisc==0){
  float disc=smoothstep(cos(.0050),cos(.0043),dot(d,sun));
  background+=sunColor*disc*12.;
 }
 if(atmosphereEnabled!=0 && cloudSteps>0){
  float quality=cloudSteps<12?1.:(cloudSteps<20?2.:(cloudSteps<32?3.:4.));
  vec3 glow=horizonRadiance(d,horizonGlowDirection,horizonGlowColor);
  background=skyClouds(background,d,sun,sunColor,glow,moonDirection,moonIntensity,
    vec4(eye,skyTime),vec4(cloudBase,cloudThickness,wind.xz),coverage,cloudDensity,quality,pixelAngle);
 }
 color=vec4(clamp(background,vec3(0),vec3(60000)),1);normal=vec4(.5,1,.5,1);surface=vec4(1,0,1,0);motion=vec4(texcoord-previousUV,farDistance,farDistance);}
)GLSL";
#define JSD_LAMP_V2 vec2
#define JSD_LAMP_V3 vec3
#define JSD_STRINGIFY_LAMP(...) #__VA_ARGS__
#define JSD_LAMP_TEXT(...) JSD_STRINGIFY_LAMP(__VA_ARGS__)
inline constexpr char lampOptics[]=
#include "dx12/shaders/lamp_optics.inc"
;
#undef JSD_LAMP_TEXT
#undef JSD_STRINGIFY_LAMP
#undef JSD_LAMP_V3
#undef JSD_LAMP_V2
#define JSD_SPARK_TEXT(...) #__VA_ARGS__
inline constexpr char sparkProfile[]=
#include "dx12/shaders/spark_profile.inc"
;
#undef JSD_SPARK_TEXT
inline const char *particleVertex = R"GLSL(#version 460 core
layout(location=0)in vec4 centerSize;layout(location=1)in vec4 velocityStretch;
layout(location=2)in vec4 rgba;layout(location=3)in vec4 properties;
uniform mat4 vp,view;uniform vec3 right,up,eye;uniform float projectionHeight;
flat out vec4 aperture;flat out vec3 beam;
out vec2 uv;out vec4 tint;out vec4 options;out float linearDepth;out vec3 world;
void main(){
 vec2 corners[6]=vec2[](vec2(-1,-1),vec2(1,-1),vec2(1,1),vec2(-1,-1),vec2(1,1),vec2(-1,1));
 uv=corners[gl_VertexID];float a=properties.x;
 vec2 q=mat2(cos(a),-sin(a),sin(a),cos(a))*uv;
 vec3 along=right,across=up;float extent=1.,size=centerSize.w;
 vec3 center=centerSize.xyz,velocity=velocityStretch.xyz;
 tint=rgba;
 aperture=centerSize;beam=velocity;
 if(properties.w==15.){
  // A tangent plane to the near side of the bounding sphere. Hardware
  // depth can reject occluded shafts without clipping the visible chord.
  vec3 mid=center+.5*beam-eye;
  float bound=sqrt(.25*dot(beam,beam)+size*size);
  float d=length(mid);
  vec3 alongView=mid/max(.001,d);
  along=normalize(cross(alongView,abs(dot(up,alongView))>.99?right:up));
  across=cross(along,alongView);
  // Project tangent rays onto the near face of the enclosing sphere.
  center=eye+mid-alongView*bound;
  size=bound*sqrt(max(0.,(d-bound)/max(.001,d+bound)));
  tint.a*=smoothstep(bound+.35,bound+2.,d);
 }else if(properties.w>3.5 && properties.w<4.5){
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
flat in vec4 aperture;flat in vec3 beam;uniform mat4 vp;
uniform sampler2D depthMap;uniform sampler3D noiseVolume;uniform vec2 viewport;
uniform vec2 depthTerms;uniform vec3 eye,sun,sunColor,skyColor;uniform float sunIntensity;
uniform samplerBuffer smokeLights;
uniform usamplerBuffer smokeLightRanges,smokeLightIndices;
uniform vec4 smokeGrid;
uniform vec2 smokeGridDepth;
layout(location=0)out vec4 color;layout(location=1)out vec4 reactive;
)GLSL")+lighting::layerFog+lampOptics+sparkProfile+R"GLSL(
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
 if(style!=2 && style!=4 && style<11 && radius>1.)discard;
 vec2 screen=gl_FragCoord.xy/viewport;
 float scene=depthTerms.y/(texture(depthMap,screen).r*2.-1.+depthTerms.x);
 if(style==15){
  vec3 toPlane=world-eye;
  float lengthMetres=length(toPlane);
  float last=scene*lengthMetres/max(.001,linearDepth);
  float glow=lampScattering(toPlane/max(.001,lengthMetres),last,aperture.xyz-eye,beam,options.y,aperture.w);
  if(glow*tint.a<.00015)discard;
  color=vec4(tint.rgb*(glow*tint.a),0.);
  reactive=vec4(0,0,0,1);return;
 }
 if(style==14){
  // Test the emitter as well as each pixel. A post partly covering the
  // halo must block the whole diffraction pattern if it hides the LED.
  vec4 clip=vp*vec4(aperture.xyz,1.);
  vec2 center=clip.xy/max(.001,clip.w)*.5+.5;
  float blocker=depthTerms.y/(textureLod(depthMap,center,0.).r*2.-1.+depthTerms.x);
  float visible=smoothstep(-.018,.0,blocker-clip.w);
  float flare=lampDiffraction(uv,max(footprint.x,footprint.y))*visible*tint.a;
  if(flare<.00015)discard;
  color=vec4(tint.rgb*flare,0.);reactive=vec4(0,0,0,1);return;
 }
 float fade=clamp((scene-linearDepth)/max(options.y,.001),0.,1.)*tint.a;
 if(fade<.0014)discard;
 if(style>=11){
    float s=uv.x, t=uv.y;
    float widthAA=min(.18,max(.014,fwidth(t)+fwidth(s)*.42));
    float edge, accent;
    if (style==11) {
        float cloud=min(length(uv+vec2(.30,.14))-.46,
            min(length(uv-vec2(.10,.23))-.56,length(uv-vec2(.42,-.19))-.39));
        edge=cloud+.023*sin(15.*s+6.*t);
        accent=smoothstep(.07,.12,t+.18*s+.10*sin(7.*s));
    } else if (style==12) {
        float across=t-.13*sin(s*5.+options.z*9.);
        float core=max(abs(across)-(.32-.27*s),abs(s)-.91);
        float tongue=max(abs(t+.27+.1*s)-(.103-.085*s),abs(s+.12)-.68);
        edge=min(core,tongue);
        accent=1.-smoothstep(.04,.12,abs(across)+s*.12);
    } else {
        float bend=t-.14*s*s-.082*sin(4.*s+options.z*3.);
        edge=max(abs(bend)-.11*(1.-s*s),abs(s)-.98);
        float slash=max(abs(bend-.265+.14*s)-.044,abs(s+.22)-.41);
        edge=min(edge,slash);
        accent=smoothstep(-.4,.5,s);
    }
    float coverage=1.-smoothstep(-widthAA,widthAA,edge);
    float outline=smoothstep(-.084-widthAA,-.084+widthAA,edge);
    vec3 paint=mix(tint.rgb*(.63+.45*accent),vec3(.006,.010,.036),outline*.94);
    if(style==12)paint+=vec3(2.4,1.91,.54)*accent;
    float inkAlpha=coverage*fade;
    if(inkAlpha<.002)discard; color=vec4(paint*inkAlpha,inkAlpha); reactive=vec4(0,0,0,1); return;
}
 if(style==4){
  // Integrate over each pixel so a distant lamp keeps its energy across jitter and motion.
  // Only unresolved cores need the separable pixel integral. Large
  // highlights must be rotationally symmetric, including the outer halo.
  float r2=dot(uv,uv);
  float glow=(exp(-11.*r2)+.24*exp(-5.*r2))*(1.-smoothstep(.48,1.,r2));
  float unresolved=smoothstep(.15,.31,max(footprint.x,footprint.y));
  if(unresolved>0.)glow=mix(glow,emitterCoverage(footprint,.51)+.24*emitterCoverage(footprint,.78),unresolved);
  vec3 emission=fogLayer(tint.rgb,world-eye,eye.y,true)*(fade*glow);
  color=vec4(emission,0.);
  // The opaque depth and motion buffers belong to the background behind this sprite.
  reactive=vec4(0,0,0,1);
  return;
}
float alpha;
if(style==9 || style==10){
 vec2 edge=1.-smoothstep(vec2(.04,.18),min(vec2(1),vec2(.54,.91)+.42*footprint),abs(uv));
 alpha=edge.x*edge.y*min(1.,.65/footprint.x);
 if(style==10){
  alpha*=fade;
  if(alpha<.002)discard;
  color=vec4(tint.rgb*alpha,alpha);reactive=vec4(0,0,0,1);
  return;
 }
}else if(style==2){
 alpha=sparkProfile(uv.x,uv.y,footprint.x,footprint.y);
}else alpha=exp(-radius*radius*3.2)*(1.-smoothstep(.72,1.,radius));
if(style<2){vec3 q=vec3(uv*1.15+world.xz*.017,options.z*.19);float noise=texture(noiseVolume,q*.46).g*.6+texture(noiseVolume,q*1.4).r*.4;alpha*=smoothstep(.16,.76,noise);if(style==1)alpha*=1.4;}
if(style==3)alpha=(1.-smoothstep(.35,1.,radius));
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
