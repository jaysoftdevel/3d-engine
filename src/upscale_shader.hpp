#pragma once
namespace rf::gfx::shader {
// Five bilinear samples in one pass. Smooth diagonal steps and isolated
// samples along panel gaps without sharpening the bright side of the edge.
inline const char* compactUpscale = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D source;
uniform float sharpness;
void main(){
 vec2 d=1./vec2(textureSize(source,0));
 vec3 c=texture(source,texcoord).rgb;
 vec3 l=texture(source,texcoord-vec2(d.x,0)).rgb;
 vec3 r=texture(source,texcoord+vec2(d.x,0)).rgb;
 vec3 b=texture(source,texcoord-vec2(0,d.y)).rgb;
 vec3 t=texture(source,texcoord+vec2(0,d.y)).rgb;
 const vec3 luma=vec3(.2126,.7152,.0722);
 vec2 slope=abs(vec2(dot(l-r,luma),dot(b-t,luma)));
 vec3 low=min(c,min(min(l,r),min(t,b))),high=max(c,max(max(l,r),max(t,b)));
 float span=dot(high-low,luma);
 float edge=smoothstep(.045,.26,span);
 float diagonal=min(slope.x,slope.y)/(.02+max(slope.x,slope.y));
 vec3 average=(l+r+t+b)*.25;
 // A one-pixel straight seam differs from just two neighbours. Keep
 // its contrast, attenuating outliers that disagree with three or four.
 float impulse=smoothstep(.50*span,.94*span+.001,abs(dot(c-average,luma)));
 float coverage=edge*max(.52*min(1.,1.6*diagonal),.48*impulse);
 float detail=sharpness*(1.-edge);
 color=vec4(clamp(c+(average-c)*(coverage-detail),low,high),1);
})GLSL";
// Edge-adaptive upsampling: a luma gradient orients an elliptical Lanczos-2 kernel along the local edge so
// diagonal and curved contours stay straight. The approach follows the published idea behind AMD FidelityFX
// Super Resolution 1 (MIT); this is an independent GLSL implementation of it.
inline const char *spatialUpscale = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;
float luma(vec3 c){return dot(c,vec3(.299,.587,.114));}
vec3 fetch(ivec2 at,ivec2 size){return texelFetch(source,clamp(at,ivec2(0),size-ivec2(1)),0).rgb;}
// Polynomial approximation of a Lanczos-2 window evaluated on the squared distance.
float lanczos2(float d2){d2=min(d2,4.);float a=.4*d2-1.,b=.25*d2-1.;return (1.5625*a*a-.5625)*b*b;}
void main(){
 ivec2 size=textureSize(source,0);
 vec2 p=texcoord*vec2(size)-.5;ivec2 base=ivec2(floor(p));vec2 f=p-vec2(base);
 vec3 c[16];float l[16];
 for(int y=0;y<4;y++)for(int x=0;x<4;x++){c[y*4+x]=fetch(base+ivec2(x-1,y-1),size);l[y*4+x]=luma(c[y*4+x]);}
 vec4 bilinear=vec4((1.-f.x)*(1.-f.y),f.x*(1.-f.y),(1.-f.x)*f.y,f.x*f.y);
 const int centre[4]=int[4](5,6,9,10);
 vec2 gradient=vec2(0);
 for(int i=0;i<4;i++){int k=centre[i];gradient+=bilinear[i]*vec2(l[k+1]-l[k-1],l[k+4]-l[k-4]);}
 float lo=1e9,hi=-1e9;
 for(int i=0;i<16;i++){if(i==0||i==3||i==12||i==15)continue;lo=min(lo,l[i]);hi=max(hi,l[i]);}
 float magnitude=length(gradient);
 float strength=clamp(magnitude*2./(hi-lo+.02),0.,1.);
 vec2 across=magnitude>1.e-4?gradient/magnitude:vec2(1,0),along=vec2(-across.y,across.x);
 float stretchAlong=1.-.5*strength,stretchAcross=1.+.6*strength;
 vec3 sum=vec3(0);float total=0.;
 for(int y=0;y<4;y++)for(int x=0;x<4;x++){
  if((x==0||x==3)&&(y==0||y==3))continue;
  vec2 d=vec2(float(x-1),float(y-1))-f;
  float t=dot(d,along)*stretchAlong,n=dot(d,across)*stretchAcross;
  float w=lanczos2(t*t+n*n);
  sum+=c[y*4+x]*w;total+=w;
 }
 vec3 low=min(min(c[5],c[6]),min(c[9],c[10])),high=max(max(c[5],c[6]),max(c[9],c[10]));
 color=vec4(clamp(sum/max(total,1.e-4),low,high),1);
})GLSL";
// Robust contrast-adaptive sharpening: the negative lobe is limited per pixel so the result cannot clip.
inline const char *contrastSharpen = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;uniform float sharpness;
vec3 fetch(ivec2 at,ivec2 size){return texelFetch(source,clamp(at,ivec2(0),size-ivec2(1)),0).rgb;}
void main(){
 ivec2 size=textureSize(source,0),at=ivec2(gl_FragCoord.xy);
 vec3 e=fetch(at,size),b=fetch(at+ivec2(0,-1),size),d=fetch(at+ivec2(-1,0),size),
      f=fetch(at+ivec2(1,0),size),h=fetch(at+ivec2(0,1),size);
 vec3 lowest=min(min(b,d),min(f,h)),highest=max(max(b,d),max(f,h));
 vec3 reachDown=lowest/(4.*highest+.0001),reachUp=(1.-highest)/(4.*lowest-4.-.0001);
 vec3 lobe=max(-reachDown,reachUp);
 float amount=clamp(max(lobe.r,max(lobe.g,lobe.b)),-.1875,0.)*sharpness;
 float contrast=dot(highest-lowest,vec3(.25,.5,.25));
 amount*=1.-.78*smoothstep(.09,.43,contrast);
 color=vec4(clamp((amount*(b+d+f+h)+e)/(4.*amount+1.),min(e,lowest),max(e,highest)),1);
})GLSL";
// Backward-warps the previous and latest frames to time t using the latest frame's motion vectors.
inline const char *interpolateFrame = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D previousFrame,currentFrame,motionMap;uniform float t;
uniform vec2 sceneJitter,jitterDelta;
vec2 motionAt(vec2 uv){
 ivec2 size=textureSize(motionMap,0);
 ivec2 p=clamp(ivec2(floor((uv+sceneJitter)*vec2(size))),ivec2(0),size-1);
 vec4 motion=texelFetch(motionMap,p,0);
 return motion.z>0. && motion.w>0.?motion.xy-jitterDelta:vec2(0);
}
void main(){
 // The motion map is defined in the latest frame, so find the latest-frame position that lands here at time t.
 vec2 latest=texcoord;
 for(int i=0;i<3;i++)latest=clamp(texcoord+motionAt(latest)*(1.-t),vec2(0),vec2(1));
 vec2 earlier=latest-motionAt(latest);
 vec3 now=texture(currentFrame,latest).rgb,before=texture(previousFrame,earlier).rgb;
 bool inside=all(greaterThanEqual(earlier,vec2(0)))&&all(lessThanEqual(earlier,vec2(1)));
 // A large colour change after warping marks a revealed surface that only the latest frame shows.
 float mismatch=inside?smoothstep(.12,.45,length(now-before)):1.;
 color=vec4(mix(mix(before,now,t),now,mismatch),1);
})GLSL";
} // namespace rf::gfx::shader
