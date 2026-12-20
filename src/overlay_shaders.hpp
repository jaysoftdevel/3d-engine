#pragma once
#include <string>
namespace rf::gfx::shader {
inline constexpr auto lineVertex=R"GLSL(#version 460 core
layout(location=0) in vec3 startPoint;layout(location=1) in vec3 endPoint;
layout(location=2) in vec4 segmentColor;layout(location=3) in float segmentWidth;
uniform mat4 lineVP;uniform vec2 viewport;
out vec4 tint;noperspective out float edge;flat out float extent;
void main(){
 vec4 a=lineVP*vec4(startPoint,1),b=lineVP*vec4(endPoint,1);
 float da=a.z+a.w,db=b.z+b.w;
 if(da<=0.&&db<=0.){gl_Position=vec4(2,2,2,1);edge=0.;extent=1.;tint=vec4(0);return;}
 if(da<0.)a=mix(a,b,da/(da-db));else if(db<0.)b=mix(b,a,db/(db-da));
 a.w=max(a.w,.000001);b.w=max(b.w,.000001);
 vec2 direction=(b.xy/b.w-a.xy/a.w)*viewport;
 float len=length(direction);vec2 normal=len>.0001?vec2(-direction.y,direction.x)/len:vec2(0,1);
 // A fan emits the original two triangles from four shared corners.
 int corner=gl_VertexID;bool atEnd=corner==1||corner==2;
 float signSide=corner<2?1.:-1.;
 vec4 p=atEnd?b:a;float halfWidth=max(.5,segmentWidth*.5);
 p.xy+=normal*(halfWidth+.75)*2./viewport*p.w*signSide;
 gl_Position=p;tint=segmentColor;extent=halfWidth+.75;edge=signSide*extent;
})GLSL";
inline constexpr auto lineFragment=R"GLSL(#version 460 core
in vec4 tint;noperspective in float edge;flat in float extent;out vec4 color;
uniform sampler2D depthMap;uniform vec2 viewport,depthOffset;
void main(){
 float scene=texture(depthMap,clamp(gl_FragCoord.xy/viewport+depthOffset,vec2(0),vec2(1))).r;
 if(gl_FragCoord.z>scene+.000002)discard;
 float coverage=clamp((extent-abs(edge))/max(fwidth(edge),.0001),0.,1.);
 color=vec4(tint.rgb,tint.a*coverage);
})GLSL";
inline constexpr auto previewVertex=R"GLSL(#version 460 core
layout(location=0)in vec3 position;
layout(location=1)in vec3 normal;
layout(location=2)in vec4 color;
layout(location=3)in vec2 texcoord;
uniform mat4 viewProjection,model;
uniform int backdrop;
out vec3 P,N;
out vec4 tint;
out vec2 uv;
void main(){
 if(backdrop!=0){
  uv=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
  gl_Position=vec4(uv*2.-1.,.99,1.);
  tint=vec4(1.);
  P=N=vec3(0.);
 }else{
  vec4 world=model*vec4(position,1.);
  P=world.xyz;
  N=transpose(inverse(mat3(model)))*normal;
  tint=color;
  uv=texcoord;
  gl_Position=viewProjection*world;
  gl_Position.y=-gl_Position.y;
 }
}
)GLSL";
inline constexpr auto previewFragment=R"GLSL(#version 460 core
in vec3 P,N;
in vec4 tint;
in vec2 uv;
uniform vec3 right,up,toEye,emissive;
uniform vec4 albedo;
uniform float gloss,metallic,scale,normalScale,alphaCutoff;
uniform int backdrop,alphaMode,textured,hasNormal;
uniform sampler2D albedoMap,normalMap;
out vec4 color;
void main(){
 if(backdrop!=0){
  vec2 p=uv-vec2(.5,.45);
  float falloff=max(0.,1.-dot(p*vec2(1.3,1.7),p*vec2(1.3,1.7)));
  color=vec4(vec3(.038,.062,.095)+vec3(.041,.073,.105)*falloff,1.);
  return;
 }
 vec4 base=albedo*tint;
 if(textured!=0)base*=texture(albedoMap,uv*scale);
 if(alphaMode==1&&base.a<alphaCutoff)discard;
 vec3 n=normalize(N);
 if(hasNormal!=0){
  vec3 dx=dFdx(P),dy=dFdy(P);
  vec2 ux=dFdx(uv),uy=dFdy(uv);
  float det=ux.x*uy.y-ux.y*uy.x;
  if(abs(det)>1e-9){
   vec3 t=(dx*uy.y-dy*ux.y)/det;
   t=normalize(t-n*dot(t,n));
   vec3 b=normalize(cross(n,t))*sign(dot(cross(n,t),(dy*ux.x-dx*uy.x)/det));
   vec3 relief=texture(normalMap,uv*scale).rgb*2.-1.;
   n=normalize(n+(t*relief.x+b*relief.y)*normalScale*.64);
  }
 }
 vec3 key=normalize(toEye*.72+up*.91-right*.59);
 vec3 rim=normalize(-toEye*.54+up*.58+right*.81);
 float facing=abs(dot(n,toEye));
 float diffuse=.40+.61*max(0.,dot(n,key))+.36*max(0.,dot(n,rim));
 float highlight=pow(max(0.,dot(n,normalize(key+toEye))),mix(7.,92.,gloss));
 vec3 ray=reflect(-toEye,n);
 float softbox=pow(max(0.,dot(ray,normalize(up*.65+right*.37+toEye*.28))),2.8);
 float fresnel=pow(1.-facing,3.);
 vec3 spec=mix(vec3(.065),max(base.rgb,vec3(.15)),metallic);
 vec3 lit=base.rgb*diffuse+spec*(.48*highlight+.45*softbox+.20*fresnel)+emissive*.52;
 if(alphaMode==2)lit+=vec3(.18,.28,.37)*(.57*softbox+.72*fresnel);
 float alpha=alphaMode>=2?clamp(base.a+.39*fresnel,0.,1.):1.;
 color=vec4(pow(max(lit/(1.+.24*lit),vec3(0.)),vec3(1./2.2)),alpha);
}
)GLSL";
} // namespace rf::gfx::shader
