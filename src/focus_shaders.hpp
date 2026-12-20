#pragma once
#include <string>
#include "shaders.hpp"
namespace rf::gfx::shader {
inline constexpr auto focusFragment=R"GLSL(#version 460 core
in vec2 texcoord;out vec4 outputColor;
uniform sampler2D depthMap,previous;
uniform vec2 pixel,depthTerms;
uniform float farDistance,dt,speed;
uniform int valid;
void main(){
    float values[9];int count=0;
    vec2 spacing=max(pixel*3.,vec2(.011,.016));
    for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){
        float d=texture(depthMap,vec2(.5)+vec2(x,y)*spacing).r;
        if(d<.999999)values[count++]=clamp(depthTerms.y/(d*2.-1.+depthTerms.x),.2,farDistance);
    }
    for(int i=1;i<count;i++)for(int j=i;j>0;j--)
        if(values[j]<values[j-1]){float temp=values[j];values[j]=values[j-1];values[j-1]=temp;}
    float target=count>=3?values[count/2]:farDistance;
    float old=texture(previous,vec2(.5)).r;
    float focus=target;
    if(valid!=0){
        float blend=1.-exp(-speed*dt*1.15);
        focus=abs(target-old)<max(.012,old*.0025)?old:1./mix(1./max(.2,old),1./target,blend);
    }
    outputColor=vec4(focus,0,0,1);
})GLSL";
inline const std::string reactiveFragment=std::string(R"GLSL(#version 460 core
in vec2 texcoord;in vec4 tint;in vec3 N,P;
uniform sampler2D albedoMap;uniform int textured,alphaMode;uniform float textureScale;uniform vec3 eye;
layout(location=2)out vec4 reactive;
)GLSL") + shader::grazingTransmission + R"GLSL(
void main(){
 vec3 normal=normalize(N),toward=normalize(eye-P);
 float opacity=clamp(tint.a,0.,1.);
 if(thinGlass(alphaMode)){
  float reflectance=thinGlassReflection(normal,toward);
  opacity=reflectance+(1.-reflectance)*opacity;
 }else opacity=glassAlpha(opacity,alphaMode,normal,toward);
 float alpha=opacity*(textured!=0?texture(albedoMap,texcoord*textureScale).a:1.);
 if(alpha<.001)discard;
 // Opaque pixels keep six material bits and one planar bit in this byte.
 // A transparent overlay must set the high bit even for thin glazing.
 reactive=vec4(0,0,0,.5+.5*clamp(alpha*(alphaMode==3?1.8:1.18),0.,1.));
})GLSL";
} // namespace rf::gfx::shader
