#pragma once
namespace rf::gfx::lighting {
// The world radiance volume is 64 voxels a side, stored while it is being built as a 512 x 512 atlas of 8 x 8 slices
// so points can scatter into it without layered rendering.
// One point per sampled screen pixel: its lit colour lands in the voxel that contains the surface point.
inline const char *giInjectVertex = R"GLSL(#version 330 core
uniform sampler2D lit,depthMap;
uniform mat4 invVp;
uniform vec3 origin;uniform float voxel;
uniform int sceneWidth,sceneHeight,offsetX,offsetY,columns,stride;
flat out vec4 payload;
void main(){
 ivec2 cell=ivec2(gl_VertexID%columns,gl_VertexID/columns);
 ivec2 sceneSize=ivec2(sceneWidth,sceneHeight);
 ivec2 pixel=min(cell*stride+ivec2(offsetX,offsetY),sceneSize-1);
 gl_Position=vec4(2.,2.,2.,1.);payload=vec4(0);
 float depth=texelFetch(depthMap,pixel,0).r;
 if(depth>=.999999)return;
 vec4 world=invVp*vec4((vec2(pixel)+.5)/vec2(sceneSize)*2.-1.,depth*2.-1.,1.);
 ivec3 index=ivec3(floor((world.xyz/world.w-origin)/voxel));
 if(any(lessThan(index,ivec3(0)))||any(greaterThanEqual(index,ivec3(64))))return;
 ivec2 texel=index.xy+ivec2(index.z%8,index.z/8)*64;
 gl_Position=vec4((vec2(texel)+.5)/512.*2.-1.,0.,1.);
 payload=vec4(min(texelFetch(lit,pixel,0).rgb,vec3(32.)),1.);
}
)GLSL";
inline const char *giInjectFragment = R"GLSL(#version 330 core
flat in vec4 payload;out vec4 color;
void main(){color=payload;}
)GLSL";

// Merges this frame's samples into the volume, one slice per draw. Radiance is stored premultiplied by occupancy so
// hardware filtering blends voxels correctly. The volume follows the camera: a shift of whole voxels moves the history.
inline const char *giResolve = R"GLSL(#version 330 core
out vec4 color;
uniform sampler2D accum;uniform sampler3D history;
uniform int shiftX,shiftY,shiftZ,slice,valid;uniform float retention;
void main(){
 ivec2 p=ivec2(gl_FragCoord.xy);
 vec4 added=texelFetch(accum,p+ivec2(slice%8,slice/8)*64,0);
 vec4 old=vec4(0);
 ivec3 source=ivec3(p,slice)+ivec3(shiftX,shiftY,shiftZ);
 if(valid!=0&&all(greaterThanEqual(source,ivec3(0)))&&all(lessThan(source,ivec3(64))))old=texelFetch(history,source,0);
 float occupancy=old.a;
 vec3 radiance=old.rgb/max(occupancy,.001);
 if(added.a>0.){
  // A voxel seen for the first time takes the sample outright; a known one moves toward it.
  radiance=mix(radiance,added.rgb/added.a,occupancy>.05?.2:1.);
  occupancy=mix(occupancy*retention,1.,.35);
 }else occupancy*=retention;
 if(occupancy<.01){occupancy=0.;radiance=vec3(0);}
 color=vec4(radiance*occupancy,occupancy);
}
)GLSL";
}
