#pragma once
#include "lighting_shaders.hpp"
#include <string>
namespace rf::gfx::shader {
// One instance per strand segment; the four vertices form a camera-facing ribbon whose width never drops below
// a pixel. A point's w component holds its position along the strand (0 at the root, 1 at the tip), so a segment
// whose end is not further along than its start crosses a strand boundary and is discarded.
inline const char *hairVertex = R"GLSL(#version 330 core
uniform samplerBuffer points,previousPoints;
uniform int pointCount;
uniform mat4 model,previousModel,vp,previousVP,view;
uniform vec3 eye,rootColor,tipColor;
uniform float rootWidth,tipWidth,pixelScale;
out vec3 P,T,baseColor;out float along,side,coverage;out vec4 currentClip,previousClip;
vec3 tangentAt(int k){
 vec4 here=texelFetch(points,k);
 vec4 back=k>0?texelFetch(points,k-1):here,forward=k+1<pointCount?texelFetch(points,k+1):here;
 bool hasBack=k>0&&back.w<here.w,hasForward=k+1<pointCount&&forward.w>here.w;
 vec3 direction=mat3(model)*((hasForward?forward.xyz:here.xyz)-(hasBack?back.xyz:here.xyz));
 return dot(direction,direction)>1.e-12?normalize(direction):vec3(0,1,0);
}
void main(){
 int a=gl_InstanceID,corner=gl_VertexID;
 vec4 pa=texelFetch(points,a),pb=texelFetch(points,a+1);
 bool valid=pb.w>pa.w;
 bool tipEnd=corner>=2;
 int k=tipEnd?a+1:a;
 vec4 q=tipEnd?pb:pa;
 float s=(corner&1)==0?-1.:1.;
 vec3 world=(model*vec4(q.xyz,1)).xyz;
 vec3 tangent=tangentAt(k);
 float depth=max(-(view*vec4(world,1)).z,.01);
 float width=mix(rootWidth,tipWidth,q.w),drawn=max(width,depth*pixelScale);
 vec3 axis=cross(tangent,normalize(eye-world));
 axis=dot(axis,axis)>1.e-10?normalize(axis):normalize(cross(tangent,vec3(1,0,0))+vec3(1.e-4));
 vec3 corner3=world+axis*(s*drawn*.5);
 vec4 old=texelFetch(previousPoints,k);
 vec3 oldCorner=(previousModel*vec4(old.xyz,1)).xyz+axis*(s*drawn*.5);
 currentClip=vp*vec4(corner3,1);previousClip=previousVP*vec4(oldCorner,1);
 gl_Position=valid?currentClip:vec4(0,0,2,1);
 P=corner3;T=tangent;side=s;along=q.w;coverage=clamp(width/drawn,0.,1.);
 baseColor=mix(rootColor,tipColor,q.w);
})GLSL";
inline const std::string hairFragment = std::string(R"GLSL(#version 330 core
in vec3 P,T,baseColor;in float along,side,coverage;in vec4 currentClip,previousClip;
uniform vec3 eye,sun,sunColor,skyColor,groundColor;
uniform float sunIntensity,ambientIntensity,hairRoughness,cuticleShift,hairSpecular,hairScatter;
uniform int deferIndirect,shadowQuality,receiveShadow,localLightCount,lightGridWidth,stochasticFrame;
uniform mat4 view;uniform sampler2DShadow shadowPcf;
uniform samplerBuffer lightData;uniform usamplerBuffer lightGrid,lightIndices;
layout(location=0)out vec4 color;layout(location=1)out vec4 normal;layout(location=2)out vec4 surface;
layout(location=3)out vec4 motion;layout(location=4)out vec4 albedo;layout(location=5)out vec4 direct;
layout(location=6)out vec4 reservoir;
)GLSL") + lighting::shadows + lighting::surfaceFlags + R"GLSL(
float hairGauss(float width,float x){return exp(-.5*x*x/(width*width))/(2.50662827*width);}
// Marschner-style lobes: R (surface reflection), TT (transmission) and TRT (internal reflection), each a
// longitudinal Gaussian about a cuticle-shifted cone times an azimuthal term, tinted by fibre absorption.
vec3 hairShade(vec3 t,vec3 v,vec3 l,vec3 base){
 float sinL=clamp(dot(t,l),-1.,1.),sinV=clamp(dot(t,v),-1.,1.);
 vec3 lp=l-sinL*t,vp_=v-sinV*t;
 float cosPhi=dot(lp,vp_)*inversesqrt(dot(lp,lp)*dot(vp_,vp_)+1.e-4);
 float cosHalfPhi=sqrt(clamp(.5+.5*cosPhi,0.,1.));
 float cosD=max(cos(.5*abs(asin(sinV)-asin(sinL))),.2);
 float half_=.5*(sinL+sinV),width=.08+.5*hairRoughness*hairRoughness;
 float fresnel=.046+.954*pow(1.-cosD*cosHalfPhi,5.);
 float r=hairGauss(width,half_-sin(-2.*cuticleShift))*.25*cosHalfPhi*fresnel;
 vec3 tt=pow(base,vec3(.5/cosD))*hairGauss(width*.5,half_-sin(cuticleShift))*exp(-3.65*cosPhi-3.98)*(1.-fresnel);
 vec3 trt=pow(base,vec3(1.5/cosD))*hairGauss(width*2.,half_-sin(4.*cuticleShift))*exp(17.*cosPhi-16.78);
 vec3 lobes=(vec3(r)+tt+trt)*hairSpecular/(cosD*cosD);
 float incidence=sqrt(max(1.-sinL*sinL,0.));
 // Kajiya-Kay diffuse, brightened by hairScatter as a stand-in for multiple scattering inside the fibre cloud.
 vec3 diffuse=base*incidence*(.25+.75*hairScatter)/3.14159265;
 return (lobes*3.14159265+diffuse)*incidence;
}
vec3 hairLocal(vec3 t,vec3 v,vec3 base){
 if(localLightCount==0)return vec3(0);
 ivec2 tile=ivec2(gl_FragCoord.xy)/16;
 uvec2 range=texelFetch(lightGrid,tile.y*lightGridWidth+tile.x).rg;
 vec3 sum=vec3(0);
 for(uint i=0u;i<range.y&&i<24u;i++){
  int record=int(texelFetch(lightIndices,int(range.x+i)).r)*5;
  vec4 a=texelFetch(lightData,record),b=texelFetch(lightData,record+1),c=texelFetch(lightData,record+2),d=texelFetch(lightData,record+3);
  vec3 delta=a.xyz-P;float dd=dot(delta,delta);
  if(dd>=a.w*a.w||dd<1.e-6)continue;
  float dist=sqrt(dd),reach=max(1.-pow(dist/a.w,4.),0.);
  float attenuation=d.z>.5?reach*reach/max(dd,d.w*d.w):reach*reach/(dd+1.);
  if((int(d.y)&1)!=0)attenuation*=smoothstep(c.w,d.x,dot(-delta/dist,normalize(c.xyz)));
  sum+=hairShade(t,v,delta/dist,base)*b.rgb*b.w*attenuation;
 }
 return sum;
}
float hairNoise(vec2 p){return fract(sin(dot(p,vec2(12.9898,78.233))+float(stochasticFrame)*.618)*43758.5453);}
void main(){
 // Sub-pixel strands keep their energy by dithering coverage; temporal accumulation resolves the dither.
 if(hairNoise(gl_FragCoord.xy)>coverage)discard;
 vec3 t=normalize(T),v=normalize(eye-P);
 vec3 n=normalize(v-t*dot(v,t));
 vec3 base=baseColor;
 float occlusion=mix(.4,1.,smoothstep(0.,.45,along));
 vec3 l=normalize(sun);
 float visibility=sunIntensity!=0.?shadow(n):1.;
 vec3 lit=sunIntensity!=0.?hairShade(t,v,l,base)*sunColor*sunIntensity*visibility:vec3(0);
 vec3 local=hairLocal(t,v,base);
 lit=(lit+local)*occlusion;
 if(deferIndirect==0)lit+=base*mix(groundColor,skyColor,n.y*.5+.5)*ambientIntensity*occlusion;
 color=vec4(clamp(lit,vec3(0),vec3(60000)),1);
 normal=vec4(n*.5+.5,.5);albedo=vec4(base*occlusion,0);
 surface=vec4(clamp(hairRoughness,.06,1.),0.,occlusion,packSurfaceFlags(.35,false));
 motion=vec4(currentClip.xy/currentClip.w*.5-previousClip.xy/previousClip.w*.5,previousClip.w,currentClip.w);
 direct=vec4(clamp(local*occlusion,vec3(0),vec3(60000)),0);reservoir=vec4(0);
}
)GLSL";
} // namespace rf::gfx::shader
