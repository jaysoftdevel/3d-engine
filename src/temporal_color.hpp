#pragma once

namespace rf::gfx::temporal {
// Reversible HDR compression and a ray-to-box history clip adapted from
// Bevy's TAA shader. The clip follows the Playdead implementation cited there.
inline constexpr char colorSpace[]=R"GLSL(
float temporalPeak(vec3 value){return max(value.r,max(value.g,value.b));}
vec3 temporalEncode(vec3 radiance){
 vec3 rgb=max(radiance,vec3(0));
 rgb/=1.+temporalPeak(rgb);
 return vec3(dot(rgb,vec3(.25,.5,.25)),.5*(rgb.r-rgb.b),.5*rgb.g-.25*(rgb.r+rgb.b));
}
vec3 temporalDecode(vec3 value){
 vec3 rgb=max(vec3(value.x+value.y-value.z,value.x+value.z,value.x-value.y-value.z),vec3(0));
 return min(rgb/max(1.-temporalPeak(rgb),1./60000.),vec3(60000));
}
vec3 temporalClip(vec3 value,vec3 low,vec3 high){
 vec3 center=.5*(low+high),ray=value-center;
 vec3 extent=max(.5*(high-low),vec3(1.e-6));
 return center+ray/max(1.,temporalPeak(abs(ray)/extent));
}
)GLSL";
}
