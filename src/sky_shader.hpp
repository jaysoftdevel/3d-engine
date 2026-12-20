#pragma once
#include "surface_weather_shader.hpp"
#include <string>
namespace rf::gfx::shader {
#define float2 vec2
#define float3 vec3
#define float4 vec4
#define lerp mix
#define JSD_STRINGIFY_CELESTIAL(...) #__VA_ARGS__
#define JSD_CELESTIAL_TEXT(...) JSD_STRINGIFY_CELESTIAL(__VA_ARGS__)
inline constexpr char celestialModel[] =
#include "dx12/shaders/celestial_model.inc"
;
#undef JSD_CELESTIAL_TEXT
#undef JSD_STRINGIFY_CELESTIAL
#undef lerp
#undef float4
#undef float3
#undef float2

inline const std::string skyDome=std::string(surfaceWeather)+celestialModel+R"GLSL(
uniform vec3 skyColor,sun,sunColor;
uniform vec3 horizonGlowDirection,horizonGlowColor;
uniform float turbidity,coverage,environmentRotation,skyImageWeight,solarIntensity,solarAngularRadius;
uniform sampler2D skyEquirect;
uniform int atmosphereEnabled,explicitSunDisc;

float skyPixelAngle(vec3 ray) {
 return max(.00001,.5*(length(dFdx(ray))+length(dFdy(ray))));
}
vec3 skyDomeColor(vec3 direction,vec3 flatSky){
 vec3 color=flatSky;
 if(atmosphereEnabled!=0)color=skyScattering(direction,sun,skyColor,turbidity,coverage);
 else if(explicitSunDisc!=0)color=skyColor*mix(.077,.4,smoothstep(-.2,.12,sun.y));
 if(skyImageWeight>0.){
  float c=cos(-environmentRotation),s=sin(-environmentRotation);
  vec3 d=vec3(c*direction.x+s*direction.z,direction.y,-s*direction.x+c*direction.z);
  vec2 uv=vec2(atan(d.z,d.x)/6.283185+.5,acos(clamp(d.y,-1.,1.))/3.14159265);
  vec3 image=textureLod(skyEquirect,uv,0.).rgb;
  // Keep the photograph's broad color without a second sharp solar highlight.
  if(explicitSunDisc!=0)image/=1.+max(0.,dot(image,vec3(.2126,.7152,.0722))-.92);
  color=mix(color,image,skyImageWeight);
 }
 if(explicitSunDisc!=0 || atmosphereEnabled!=0)
  color+=solarRadiance(direction,sun,sunColor*solarIntensity,solarAngularRadius,skyPixelAngle(direction),coverage);
 color+=horizonRadiance(direction,horizonGlowDirection,horizonGlowColor);
 return color;
}
)GLSL";
}
