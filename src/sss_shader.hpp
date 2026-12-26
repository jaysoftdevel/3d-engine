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
 // Do not interpolate packed integer profiles at boundaries.
 float code=texelFetch(codeMap,ivec2(gl_FragCoord.xy),0).a;
 vec2 parameters=decode(code);
 if(parameters.x<=0.){color=centre;return;}
 float z=viewDepth(texcoord),reach=parameters.y*focal/max(z,.05);
 if(reach<.55){color=centre;return;}
 float strength=parameters.x*smoothstep(.55,1.35,reach);
 // Keep the tap spacing bounded even for a close-up of a large profile.
 reach=min(reach,2.25*float(taps));
 const vec3 spread=vec3(1.,.55,.30);
 vec3 sigma=max(spread*reach*.42,vec3(.35));
 vec3 sum=centre.rgb,weights=vec3(1.);
 int half_=taps/2;
 for(int i=-6;i<=6;i++){
  if(i==0||abs(i)>half_)continue;
  float offset=float(i)/float(half_)*reach;
  vec2 uv=texcoord+direction*pixel*offset;
  if(any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1))))continue;
  ivec2 extent=textureSize(codeMap,0);
  vec2 neighbour=decode(texelFetch(codeMap,min(ivec2(uv*vec2(extent)),extent-1),0).a);
  if(neighbour.x<=0.)continue;
  float profile=1.-smoothstep(.005,max(.009,parameters.y*.7),abs(parameters.y-neighbour.y));
  float dz=abs(viewDepth(uv)-z)/max(parameters.y*.8,.004);
  float depthWeight=exp(-dz*dz);
  vec3 w=exp(-.5*(offset*offset)/(sigma*sigma))*(profile*depthWeight);
  sum+=texture(source,uv).rgb*w;weights+=w;
 }
 color=vec4(mix(centre.rgb,sum/weights,strength),centre.a);
})GLSL";
} // namespace rf::gfx::lighting
