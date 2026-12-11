#pragma once
namespace rf::gfx::shader {
// Culls one pass worth of instances and compacts survivors into the shared instance buffer. Each batch (one mesh
// and material) owns a fixed slot range, so threads claim slots with an atomic counter that doubles as the
// instance count of the batch's indirect draw command.
inline const char *gpuCull = R"GLSL(#version 460 core
layout(local_size_x=64)in;
struct Item{vec4 centre;vec4 extent;uvec4 info;};
struct Instance{mat4 model;mat4 previous;vec4 color;vec4 normalX;vec4 normalY;vec4 normalZ;};
struct Command{uint count,instanceCount,firstIndex,baseVertex,baseInstance;};
layout(std430,binding=0)readonly buffer Items{Item items[];};
layout(std430,binding=1)readonly buffer Source{Instance source[];};
layout(std430,binding=2)writeonly buffer Target{Instance target[];};
layout(std430,binding=3)buffer Commands{Command commands[];};
uniform vec4 planes[6];
uniform vec3 eye;
uniform float rangeSquared;
// Mode bits: 1 shadow caster pass, 2 local-light shadow pass, 4 reflection capture, 8 depth only, 16 camera, 32 cubemap.
uniform uint total,mode,shadowLow,shadowHigh;
void main(){
 uint i=gl_GlobalInvocationID.x;
 if(i>=total)return;
 Item item=items[i];
 // Item flag bits: 1 casts shadows, 2 casts local shadows, 4 appears in reflections, 8 is fully opaque.
 uint flags=item.info.y;
 // Meshlet-managed instances are culled by the cluster shader instead.
 if((flags&32u)!=0u)return;
 if((mode&16u)!=0u&&(flags&64u)==0u)return;
 if((mode&4u)!=0u&&(flags&4u)==0u)return;
 if((mode&32u)!=0u&&(flags&128u)==0u)return;
 if((mode&1u)!=0u){
  if((flags&1u)==0u)return;
  if((mode&2u)!=0u&&(flags&2u)==0u)return;
  if((item.info.z!=0u||item.info.w!=0u)&&(item.info.z!=shadowLow||item.info.w!=shadowHigh))return;
 }
 if((mode&8u)!=0u&&(flags&8u)==0u)return;
 vec3 excess=max(abs(eye-item.centre.xyz)-item.extent.xyz,vec3(0));
 float limitSquared=(mode&16u)!=0u&&item.centre.w>0.0?item.centre.w:rangeSquared;
 if(dot(excess,excess)>limitSquared)return;
 for(int p=0;p<6;p++){
  vec4 plane=planes[p];
  if(dot(plane.xyz,item.centre.xyz)+plane.w<-dot(abs(plane.xyz),item.extent.xyz))return;
 }
 uint batch=item.info.x;
 uint slot=atomicAdd(commands[batch].instanceCount,1u);
 target[commands[batch].baseInstance+slot]=source[i];
})GLSL";
} // namespace rf::gfx::shader
