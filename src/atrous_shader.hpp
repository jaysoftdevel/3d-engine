#pragma once
namespace rf::gfx::lighting {
// Variance-guided temporal accumulation of noisy direct light (after SVGF, Schied et al. 2017). The first
// output integrates colour and history length; the second keeps luminance moments and the variance estimate.
inline const char *atrousTemporal = R"GLSL(#version 460 core
in vec2 texcoord;
layout(location=0)out vec4 integrated;layout(location=1)out vec4 moments;
uniform sampler2D source,historyColor,historyMoments,motionMap,surfaceMap;uniform vec2 pixel;uniform int valid;
float luminance(vec3 c){return dot(c,vec3(.2126,.7152,.0722));}
void main(){
 vec3 raw=min(texture(source,texcoord).rgb,vec3(60000.));
 float l=luminance(raw);
 vec4 motion=texture(motionMap,texcoord);
 vec2 oldUV=texcoord-motion.xy;
 float length_=1.;vec3 color=raw;vec2 moment=vec2(l,l*l);
 if(valid!=0&&motion.w>0.&&all(greaterThan(oldUV,vec2(0)))&&all(lessThan(oldUV,vec2(1)))){
  vec4 oldColor=texture(historyColor,oldUV),oldMoments=texture(historyMoments,oldUV);
  bool accepted=abs(oldMoments.b-motion.z)<max(.03,abs(motion.z)*.01)&&texture(surfaceMap,texcoord).a<.5;
  if(accepted){
   length_=min(oldColor.a+1.,32.);
   float blend=max(1./length_,.05);
   color=mix(oldColor.rgb,raw,blend);
   moment=mix(oldMoments.rg,moment,blend);
  }
 }
 float variance=max(0.,moment.y-moment.x*moment.x);
 if(length_<4.){
  // Too little history for temporal moments: estimate variance from the raw neighbourhood instead.
  float sum=0.,square=0.;
  for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
   float v=luminance(min(texture(source,texcoord+vec2(x,y)*pixel).rgb,vec3(60000.)));
   sum+=v;square+=v*v;
  }
  float mean=sum/25.;variance=max(0.,square/25.-mean*mean);
 }
 integrated=vec4(color,length_);
 moments=vec4(moment,motion.w,variance);
})GLSL";
// One a-trous wavelet iteration. Edge-stopping weights combine depth, normal and variance-scaled luminance.
// The first iteration also stores its result as next frame's colour history.
inline const char *atrousFilter = R"GLSL(#version 460 core
in vec2 texcoord;
layout(location=0)out vec4 result;layout(location=1)out vec4 history;
uniform sampler2D source,moments,depthMap,normalMap;uniform vec2 pixel,depthTerms;uniform int stepSize,first;
float luminance(vec3 c){return dot(c,vec3(.2126,.7152,.0722));}
float viewDepth(vec2 uv){return depthTerms.y/(texture(depthMap,uv).r*2.-1.+depthTerms.x);}
float varianceAt(vec2 uv,vec4 s){return first!=0?texture(moments,uv).a:s.a;}
void main(){
 vec4 center=texture(source,texcoord);
 vec3 n=texture(normalMap,texcoord).xyz*2.-1.;
 float z=viewDepth(texcoord),l=luminance(center.rgb);
 // A 3x3 binomial blur of the variance keeps the luminance tolerance from flickering with single noisy texels.
 float smoothedVariance=0.;
 for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){
  vec2 uv=texcoord+vec2(x,y)*pixel;
  smoothedVariance+=varianceAt(uv,texture(source,uv))*(x==0?2.:1.)*(y==0?2.:1.)/16.;
 }
 float sigma=4.*sqrt(max(smoothedVariance,0.))+1.e-4;
 const float kernel[3]=float[3](.375,.25,.0625);
 float weightSum=kernel[0]*kernel[0];
 vec3 colour=center.rgb*weightSum;
 float variance=varianceAt(texcoord,center)*weightSum*weightSum;
 for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
  if(x==0&&y==0)continue;
  vec2 uv=texcoord+vec2(x,y)*pixel*float(stepSize);
  if(any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1))))continue;
  vec4 s=texture(source,uv);
  float k=kernel[abs(x)]*kernel[abs(y)];
  float wn=pow(max(dot(n,texture(normalMap,uv).xyz*2.-1.),0.),64.);
  float wz=exp(-abs(z-viewDepth(uv))/max(.02*z*length(vec2(x,y))*float(stepSize),.004));
  float wl=exp(-abs(l-luminance(s.rgb))/sigma);
  float w=k*wn*wz*wl;
  colour+=s.rgb*w;variance+=varianceAt(uv,s)*w*w;weightSum+=w;
 }
 result=vec4(colour/weightSum,variance/(weightSum*weightSum));
 history=vec4(result.rgb,center.a);
})GLSL";
} // namespace rf::gfx::lighting
