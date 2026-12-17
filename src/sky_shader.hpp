#pragma once
#include "surface_weather_shader.hpp"
#include <string>
namespace rf::gfx::shader {
inline const std::string skyDome=std::string(surfaceWeather)+R"GLSL(
uniform vec3 skyColor,sun,sunColor;
uniform vec3 horizonGlowDirection,horizonGlowColor;
uniform float turbidity,coverage,environmentRotation,skyImageWeight,solarIntensity,solarAngularRadius;
uniform sampler2D skyEquirect;
uniform int atmosphereEnabled,explicitSunDisc;

vec3 atmosphericSky(vec3 d){
 float altitude=max(d.y,0.),haze=pow(1.-altitude,3.6),daylight=smoothstep(-.17,.15,sun.y);
 float overcast=smoothstep(.39,.97,coverage);
 vec3 night=vec3(.0006,.0011,.0025)+skyColor*haze*(.10+.36*overcast);
 vec3 zenith=mix(vec3(.068,.166,.320),skyColor*.74,overcast*.72);
 vec3 horizon=mix(vec3(.53,.59,.64),vec3(.56,.405,.29),exp(-pow((sun.y-.03)*5.5,2.)));
 vec3 day=mix(zenith,mix(horizon,skyColor*.92,overcast*.79),haze);
 // Around sunset the aerosol glow stays near the sun and horizon.
 vec3 horizonSun=normalize(vec3(sun.x,.001,sun.z));
 float afterglow=smoothstep(-.30,-.055,sun.y)*(1.-smoothstep(.035,.22,sun.y));
 float bearing=pow(max(0.,dot(d,horizonSun)),7.);
 vec3 twilightZenith=mix(vec3(.025,.058,.124),skyColor*.55,overcast*.57);
 vec3 twilightHorizon=mix(vec3(.094,.147,.226),vec3(.48,.223,.126),bearing*(1.-overcast*.84));
 vec3 twilight=mix(twilightZenith,twilightHorizon,exp(-altitude*9.0));
 float angle=dot(d,sun);
 float glare=pow(max(angle,0.),14.)*.13*turbidity;
 float sunDisc=smoothstep(cos(.0082),cos(.0044),angle)*6.;
 vec3 result=mix(mix(night,day,daylight),twilight,afterglow);
 if(explicitSunDisc==0)result+=sunColor*(glare+sunDisc)*daylight*(1.-overcast*.92);
 return mix(result,vec3(.18,.17,.15)*daylight+night*(1.-daylight),1.-smoothstep(-.15,0.,d.y));
}
vec3 solarDiscColor(vec3 ray){
 if(solarIntensity<=0.)return vec3(0);
 vec3 chord=ray-sun;
 float squareRadius=solarAngularRadius*solarAngularRadius,distanceSquared=dot(chord,chord);
 float pixelWidth=max(1e-7,.62*fwidth(distanceSquared));
 float opacity=1.-smoothstep(squareRadius-pixelWidth,squareRadius+pixelWidth,distanceSquared);
 float peak=8.*min(1.,(.00465*.00465)/max(squareRadius,pixelWidth));
 float halo=.29*pow(max(0.,dot(ray,sun)),mix(22.,7.,smoothstep(.27,.96,coverage)));
 return sunColor*solarIntensity*(opacity*peak+halo)*smoothstep(-.018,.008,ray.y);
}
vec3 skyDomeColor(vec3 direction,vec3 flatSky){
 vec3 color=atmosphereEnabled!=0?atmosphericSky(direction):flatSky;
 if(skyImageWeight>0.){
  float c=cos(-environmentRotation),s=sin(-environmentRotation);
  vec3 d=vec3(c*direction.x+s*direction.z,direction.y,-s*direction.x+c*direction.z);
  vec2 uv=vec2(atan(d.z,d.x)/6.283185+.5,acos(clamp(d.y,-1.,1.))/3.14159265);
  vec3 image=textureLod(skyEquirect,uv,0.).rgb;
  // Keep the photograph's broad color without a second sharp solar highlight.
  if(explicitSunDisc!=0)image/=1.+max(0.,dot(image,vec3(.2126,.7152,.0722))-.92);
  color=mix(color,image,skyImageWeight);
 }
 if(explicitSunDisc!=0)color+=solarDiscColor(direction);
 color+=horizonRadiance(direction,horizonGlowDirection,horizonGlowColor);
 return color;
}
)GLSL";
}
