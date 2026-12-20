#pragma once
namespace rf::gfx::shader {
// One thread per (instance, meshlet) pair. Survivors keep instanceCount 1 in their multi-draw command; culled
// meshlets get 0 and cost the GPU nothing. The normal cone rejects meshlets that face entirely away from the eye.
inline const char *meshletCull = R"GLSL(#version 460 core
layout(local_size_x=64)in;
struct Meshlet{vec4 sphere;vec4 cone;uvec4 range;};
struct Instance{mat4 model;mat4 previous;vec4 color;vec4 normalX;vec4 normalY;vec4 normalZ;};
struct Command{uint count,instanceCount,firstIndex,baseVertex,baseInstance;};
layout(std430,binding=0)readonly buffer Meshlets{Meshlet meshlets[];};
layout(std430,binding=1)readonly buffer Source{Instance source[];};
layout(std430,binding=2)writeonly buffer Target{Instance target[];};
layout(std430,binding=3)writeonly buffer Commands{Command commands[];};
layout(std430,binding=4)buffer Counter{uint survivors;};
uniform vec4 planes[6];
uniform vec3 eye;
uniform float range;
uniform uint meshletCount,instances,firstInstance,slotBase,useCone,countSurvivors;
void main(){
 uint id=gl_GlobalInvocationID.x;
 if(id>=meshletCount*instances)return;
 uint inst=id/meshletCount,m=id%meshletCount;
 Instance item=source[firstInstance+inst];
 if(m==0u)target[slotBase+inst]=item;
 Meshlet ml=meshlets[m];
 vec3 sx=item.model[0].xyz,sy=item.model[1].xyz,sz=item.model[2].xyz;
 float lx=length(sx),ly=length(sy),lz=length(sz),scale=max(lx,max(ly,lz));
 float xy=abs(dot(sx,sy)),xz=abs(dot(sx,sz)),yz=abs(dot(sy,sz));
 // The largest absolute row sum of the Gram matrix bounds the squared scale under shear.
 float bound=sqrt(max(lx*lx+xy+xz,max(ly*ly+xy+yz,lz*lz+xz+yz)));
 vec3 centre=(item.model*vec4(ml.sphere.xyz,1)).xyz;
 float radius=ml.sphere.w*bound+.003;
 bool visible=distance(centre,eye)-radius<=range;
 for(int p=0;p<6&&visible;p++)
  if(dot(planes[p].xyz,centre)+planes[p].w<-radius)visible=false;
 // The cone test assumes a uniform scale and an outward winding, so it is skipped for sheared or stretched instances.
 if(visible&&useCone!=0u&&ml.cone.w<1.&&max(abs(lx-ly),abs(ly-lz))<.00001*scale&&
    max(xy,max(xz,yz))<.00001*scale*scale&&dot(cross(sx,sy),sz)>0.){
  // The spare range word holds the distance from the sphere centre to
  // the common apex. Leave a margin for transform and winding roundoff.
  vec3 axis=mat3(item.model)*ml.cone.xyz;
  vec3 toward=(centre-eye)-axis*uintBitsToFloat(ml.range.z);
  float margin=.003+.0001*(length(toward)+radius);
  if(dot(toward,normalize(axis))>ml.cone.w*length(toward)+margin)visible=false;
 }
 if(countSurvivors!=0u&&visible)atomicAdd(survivors,1u);
 commands[id]=Command(ml.range.y,visible?1u:0u,ml.range.x,0u,slotBase+inst);
})GLSL";
} // namespace rf::gfx::shader
