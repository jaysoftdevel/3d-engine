#pragma once
namespace rf::gfx::lighting {
// Separable screen-space subsurface blur (after Jimenez et al., "Separable Subsurface Scattering"). Each pass
// averages lit radiance along one axis with a width set by the material radius projected to pixels, a wider
// kernel for red than for blue, and weights that reject depth discontinuities and non-scattering neighbours.
inline const char *subsurfaceBlur = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D source,depthMap,codeMap;uniform vec2 pixel,direction,depthTerms;uniform float focal;uniform int taps;
float viewDepth(vec2 uv){return depthTerms.y/(texture(depthMap,uv).r*2.-1.+depthTerms.x);}
// Strength and radius share one half-float: five bits each, radius in 1/31 of a quarter metre.
vec2 decode(float code){float c=floor(code+.5);return vec2(floor(c/32.)/31.,mod(c,32.)/31.*.25);}
void main(){
 vec4 centre=texture(source,texcoord);
 float code=texture(codeMap,texcoord).a;
 vec2 parameters=decode(code);
 if(parameters.x<=0.){color=centre;return;}
 float z=viewDepth(texcoord),reach=parameters.y*focal/max(z,.05);
 if(reach<.75){color=centre;return;}
 const vec3 spread=vec3(1.,.55,.30);
 vec3 sigma=max(spread*reach*.42,vec3(.35));
 vec3 sum=centre.rgb,weights=vec3(1.);
 int half_=taps/2;
 for(int i=-6;i<=6;i++){
  if(i==0||abs(i)>half_)continue;
  float offset=float(i)/float(half_)*reach;
  vec2 uv=texcoord+direction*pixel*offset;
  if(any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1))))continue;
  if(decode(texture(codeMap,uv).a).x<=0.)continue;
  float depthWeight=exp(-abs(viewDepth(uv)-z)/max(parameters.y*.9,.004));
  vec3 w=exp(-.5*(offset*offset)/(sigma*sigma))*depthWeight;
  sum+=texture(source,uv).rgb*w;weights+=w;
 }
 color=vec4(mix(centre.rgb,sum/weights,parameters.x),centre.a);
})GLSL";
} // namespace rf::gfx::lighting
