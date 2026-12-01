#pragma once
namespace rf::gfx::lighting {
// Sun visibility from the software bounding-volume hierarchy of ReflectionBox proxies. Rays leave each opaque
// surface rebuilt from the prepass depth and stop at the first oriented-box hit, so shadows exist for geometry the
// shadow map never rendered. The traversal mirrors the reflection tracer's node layout.
inline const char *rtShadow = R"GLSL(#version 330 core
in vec2 texcoord;out float visibility;
uniform sampler2D depthMap;uniform samplerBuffer rayGeometry;
uniform mat4 invView;uniform vec4 projectionXY;uniform vec2 depthTerms;
uniform vec3 sunDirection;uniform float sunRadius,mappedUntil,rayFadeStart;uniform int rayGeometryWords,worldRayVisits,frame;
float viewZ(float d){return -depthTerms.y/(d*2.-1.+depthTerms.x);}
vec3 position(vec2 uv,float d){float z=viewZ(d);vec2 n=uv*2.-1.;return vec3(-z*(n.x+projectionXY.z)/projectionXY.x,-z*(n.y+projectionXY.w)/projectionXY.y,z);}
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
bool occluded(vec3 origin,vec3 ray,float limit){
 vec3 inverseRay=reciprocalRay(ray);
 int node=0;
 for(int visits=0;visits<64;++visits){
  if(visits>=worldRayVisits||node>=rayGeometryWords)break;
  vec4 low=texelFetch(rayGeometry,node),high=texelFetch(rayGeometry,node+1);
  vec2 span=rayInterval(origin,inverseRay,low.xyz,high.xyz);
  int next=int(high.w);
  if(span.y<max(.02,span.x)||span.x>=limit){node=next;continue;}
  if(low.w<.5){node+=2;continue;}
  vec4 center=texelFetch(rayGeometry,node+2),extent=texelFetch(rayGeometry,node+3);
  vec3 localPosition=yawRay(origin-center.xyz,center.w,-extent.w);
  vec3 localRay=yawRay(ray,center.w,-extent.w);
  vec2 hit=rayInterval(localPosition,reciprocalRay(localRay),-extent.xyz,extent.xyz);
  if(hit.y>=hit.x&&hit.x>.02&&hit.x<limit)return true;
  node=next;
 }
 return false;
}
float hash(vec2 p){return fract(sin(dot(p,vec2(12.9898,78.233))+float(frame)*.7548)*43758.5453);}
void main(){
 float depth=texture(depthMap,texcoord).r;
 if(depth>=.999999){visibility=1.;return;}
 vec2 pixel=1./vec2(textureSize(depthMap,0));
 vec3 p=position(texcoord,depth);
 if(-p.z<=rayFadeStart){visibility=1.;return;}
 vec3 dx=position(texcoord+vec2(pixel.x,0),texture(depthMap,texcoord+vec2(pixel.x,0)).r)-p;
 vec3 dy=position(texcoord+vec2(0,pixel.y),texture(depthMap,texcoord+vec2(0,pixel.y)).r)-p;
 vec3 n=cross(dx,dy);
 n=dot(n,n)>1.e-14?normalize(n):vec3(0,0,1);
 if(dot(n,-p)<0.)n=-n;
 vec3 world=(invView*vec4(p,1)).xyz,worldNormal=normalize(mat3(invView)*n);
 vec3 l=normalize(sunDirection);
 vec3 tangent=normalize(cross(abs(l.y)<.95?vec3(0,1,0):vec3(1,0,0),l)),bitangent=cross(l,tangent);
 float angle=6.2831853*hash(gl_FragCoord.xy),radius=sqrt(hash(gl_FragCoord.yx+17.))*sunRadius;
 vec3 ray=normalize(l+(tangent*cos(angle)+bitangent*sin(angle))*radius);
 vec3 origin=world+worldNormal*(.03+.002*abs(p.z));
 float weight=mappedUntil>0.?smoothstep(rayFadeStart,mappedUntil,-p.z):1.;
 visibility=occluded(origin,ray,96.)?1.-weight:1.;
})GLSL";
} // namespace rf::gfx::lighting
