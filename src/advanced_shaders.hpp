#pragma once
#include <string>
#include "temporal_color.hpp"
namespace rf::gfx::advanced {
inline const char* speedEffects=R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D source,sharpScene,speedDepth;
uniform vec2 depthTerms,sceneJitter;
// Sample nearest depth even when rendering below the display resolution.
// Reconstruct positive view metres, never blur the clear plane.
float closeWeight(vec2 uv) {
 ivec2 extent=textureSize(speedDepth,0);
 ivec2 pixel=clamp(ivec2((uv+sceneJitter)*vec2(extent)),ivec2(0),extent-1);
 float device=texelFetch(speedDepth,pixel,0).r;
 float denom=device*2.-1.+depthTerms.x;
 float z=abs(denom)>1e-8?depthTerms.y/denom:0.;
 return z>0.?1.-smoothstep(12.,40.,z):0.;
}
uniform float radialBlur,streakStrength,stretch,phase,aspect,vignette;
uniform vec4 subject;
uniform int restoreSubject;
float variation(float id){return fract(sin(id*127.1+.63)*43758.5453);}
float protection(vec2 uv) {
 if(subject.z>0. && subject.w>0.) {
  float radius=length((uv-subject.xy)/subject.zw);
  return 1.-smoothstep(1.,1.24,radius);
 }
 return (1.-smoothstep(.26,.64,abs(uv.x-.5)*2.))*smoothstep(-.045,.22,.5-uv.y);
}
void main(){
 vec2 p=texcoord-.5;
 float side=abs(p.x)*2.;
 float radius=length(p*vec2(2.,1.72));
 float inFocus=protection(texcoord),clear=1.-inFocus;
 vec3 scene=texture(source,texcoord).rgb;
 if(restoreSubject!=0 && inFocus>.001)
  scene=mix(scene,texture(sharpScene,texcoord).rgb,inFocus);
 float middle=smoothstep(.14,.55,radius),outer=smoothstep(.45,1.10,radius);
 // Lower image space in GL is the approach to the camera. Keep the
 // horizon crisp. The vector pass handles camera rotation separately.
 float ground=smoothstep(.04,.44,-p.y);
 float closeRange=closeWeight(texcoord);
 float blur=closeRange*radialBlur*min(1.,.51*middle+.49*outer+.63*ground)*clear;
 if(blur>.002){
  // A short optical pull on injection. The long exposure is already
  // integrated along geometry motion, including when the camera turns.
  vec2 offset=p*(radialBlur*closeRange*(.043*middle+.108*outer+.092*ground));
  int samples=outer>.32?12:6;
  vec3 filtered=scene*.46;
  float weights=.46;
  for(int i=1;i<=samples;++i){
   float t=(float(i)-.34)/float(samples);
   vec2 tap=texcoord-offset*t;
   // Never drag the sharp car or cockpit out into the blurred surroundings.
   float weight=(1.-.56*t)*(1.-protection(tap))*closeWeight(tap);
   // Integrate actual lamp and wet-road radiance with bounded gain.
   // Normalize the kernel so a flat bright surface cannot get brighter.
   vec3 sampleLight=textureLod(source,tap,0.).rgb;
   float peak=max(sampleLight.r,max(sampleLight.g,sampleLight.b));
   weight*=1.+.64*smoothstep(.70,2.50,peak);
   filtered+=sampleLight*weight;
   weights+=weight;
  }
  scene=mix(scene,filtered/weights,blur);
 }
 if(streakStrength>0.){
  // Keep the center clear. The streaks move toward the edge and stretch along their travel.
  float sector=atan(p.y,p.x*aspect+.0000001)*(28./6.2831853);
  float ray=floor(sector+.5),pattern=variation(ray);
  float progress=fract(phase*(1.+step(.68,pattern))+variation(ray+89.));
  float lengthScale=1.+.62*stretch;
  float end=.69+.52*progress,length_=(.085+.15*pattern)*lengthScale;
  float width_=(.052+.034*pattern)/lengthScale,dist=abs(sector-ray);
  float edge=smoothstep(.57,.84,radius)*(1.-smoothstep(1.13,1.38,radius))*smoothstep(.38,.72,side)*clear;
  float along=smoothstep(end-length_,end-length_*.56,radius)*
      (1.-smoothstep(end-.014,end+.015,radius));
  float stroke=1.-smoothstep(width_*.28,width_+max(fwidth(sector)*.36,.018),dist);
  float fade=smoothstep(0.,.24,progress)*(1.-smoothstep(.80,1.,progress));
  scene+=vec3(.22,.46,.66)*streakStrength*closeRange*edge*along*stroke*fade*mix(.56,1.,pattern);
 }
 scene*=1.-vignette*smoothstep(.48,1.24,radius)*clear;
 color=vec4(clamp(scene,vec3(0),vec3(60000)),1);
}
)GLSL";
inline const char *motionBlur = R"GLSL(#version 460 core
in vec2 texcoord;
out vec4 color;
uniform sampler2D source,motionMap,surfaceMap;
uniform vec2 size,sceneJitter,jitterDelta;
uniform int maxSamples;
uniform float exposure,maxPixels,travel;
uniform vec4 subject;

ivec2 pixelAt(vec2 uv) {
    ivec2 motionSize=textureSize(motionMap,0);
    return clamp(ivec2(floor((uv+sceneJitter)*vec2(motionSize))),ivec2(0),motionSize-1);
}
vec2 shutterMotion(vec4 motion) {
    vec2 velocity=(motion.xy-jitterDelta)*size*exposure;
    if (motion.z<=0. || motion.w<=0. || any(isnan(velocity)) || any(isinf(velocity))) return vec2(0);
    return velocity*min(1.,maxPixels/max(.001,length(velocity)));
}
void main() {
    color=texture(source,texcoord);
    ivec2 pixel=pixelAt(texcoord);
    vec4 surface=texelFetch(motionMap,pixel,0);
    float reactive=step(.5,texelFetch(surfaceMap,pixel,0).a);
    float nearField=surface.w>0.?1.-smoothstep(12.,40.,surface.w):0.;
    vec2 motion=shutterMotion(surface)*nearField;
    float roadExposure=1.,slope=0.,tail=0.;
    if (travel>0.) {
        vec2 delta=(texcoord-.5)*vec2(2.,1.72);
        vec2 offset=(texcoord-subject.xy)/max(vec2(.05),subject.zw);
        float mask=subject.z>0.?(1.-smoothstep(.82,1.36,dot(offset,offset)))*
            (1.-smoothstep(10.,17.,surface.w)):0.;
        float flow=travel*(2.-travel);
        float edge=smoothstep(.06,1.06,dot(delta,delta));
        float road=nearField*smoothstep(.035,.41,.5-texcoord.y);
        float sweep=.34+edge*(.83+nearField*.91)+road*1.32;
        roadExposure=mix(1.,sweep,flow)*(1.-mask);
        roadExposure=min(roadExposure,maxPixels/max(.001,length(motion)));
        motion*=roadExposure;
        // Project each tap onto the local depth plane. A flat depth test
        // truncates the streak on the road directly beside the camera.
        vec2 grad=vec2(dFdx(surface.w),dFdy(surface.w));
        float dz=dot(grad,motion)/max(.01,surface.w);
        slope=abs(dz)<.46?dz*flow:0.;
        tail=flow*(.36*edge+.11*road);
    }
    float span=length(motion);
    if (span<.75 || reactive>.5) return;

    // Use an odd number of taps so the center is always sampled. More taps resolve long, fast streaks.
    int radius=min(maxSamples/2,max(2,int(ceil(span*.23))));
    vec3 result=color.rgb;
    float weightSum=1.;
    vec3 revealed=vec3(0);
    float revealedWeight=0.,shutterWeight=1.;
    for (int i=-radius;i<=radius;++i) {
        if(i==0) continue;
        float phase=float(i)/float(2*radius);
        // Current minus previous in GL. Bias toward the previous sample.
        float offset=phase-abs(phase)*tail;
        vec2 uv=texcoord+motion*offset/size;
        if(any(lessThan(uv,vec2(0))) || any(greaterThan(uv,vec2(1)))) continue;
        ivec2 samplePixel=pixelAt(uv);
        vec4 tap=texelFetch(motionMap,samplePixel,0);
        if (!(tap.w>0. && tap.w<40.)) continue;
        float kernel=(1.-2.4*phase*phase)*(1.-sign(phase)*tail)*(1.-smoothstep(12.,40.,tap.w));
        shutterWeight+=kernel;
        if (texelFetch(surfaceMap,samplePixel,0).a>=.5) continue;
        float expected=surface.w/(1.-slope*offset);
        float tolerance=max(.06,expected*(.011+.30*abs(offset)*span/size.y));
        ivec2 sourcePixel=clamp(ivec2(floor(uv*size)),ivec2(0),ivec2(size)-1);
        if (tap.w<=0. || tap.w>expected+tolerance*2.7) {
            // A moving foreground uncovers the scenery behind it during the shutter interval.
            // Bound this coverage separately, so a nearby foreground cannot bleed into a far surface.
            revealed+=texelFetch(source,sourcePixel,0).rgb*kernel;
            revealedWeight+=kernel;
            continue;
        }
        if (tap.z<=0.) continue;
        vec2 tapMotion=shutterMotion(tap)*roadExposure*nearField;
        float difference=length(tapMotion-motion);
        float agreement=1.-smoothstep(max(1.25,span*.16),max(3.,span*.48),difference);
        float depth=1.-smoothstep(tolerance,tolerance*2.7,abs(tap.w-expected));
        float weight=depth*agreement*kernel;
        if(weight<.003) continue;
        // A small reconstruction footprint smooths the shutter without giving an adjacent surface the whole tap.
        vec3 tapColor=depth*agreement>.86?textureLod(source,uv,0.).rgb:
            texelFetch(source,sourcePixel,0).rgb;
        result+=tapColor*weight;
        weightSum+=weight;
    }
    vec3 shutterColor=mix(result/weightSum,revealed/max(.001,revealedWeight),
        min(.16,.42*revealedWeight/shutterWeight));
    // Keep an emissive core on small moving lamps and reflective signs.
    float peak=max(color.r,max(color.g,color.b));
    float streak=max(shutterColor.r,max(shutterColor.g,shutterColor.b));
    float core=smoothstep(.8,2.4,peak)*smoothstep(.16,.67,(peak-streak)/max(.08,peak));
    color.rgb=mix(color.rgb,shutterColor,smoothstep(.75,2.8,span)*(1.-.56*core));
})GLSL";
inline const std::string taa = std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D source,history,motionMap,surfaceMap;
uniform vec2 pixel;uniform vec4 jitter;uniform float weight;uniform int valid,upscale,detailed;
)GLSL")+temporal::colorSpace+R"GLSL(
vec3 reconstruct(vec2 uv,ivec2 size){
 // Use the central 2x2 footprint to limit ringing at HDR silhouettes.
 vec2 p=uv*vec2(size)-.5,f=fract(p);
 ivec2 origin=ivec2(floor(p));
 vec3 low=vec3(60000.),high=vec3(0.),sum=vec3(0.);
 vec2 f2=f*f,f3=f2*f;
 vec4 x=vec4(-.5*f.x+f2.x-.5*f3.x,1.-2.5*f2.x+1.5*f3.x,.5*f.x+2.*f2.x-1.5*f3.x,-.5*f2.x+.5*f3.x);
 vec4 y=vec4(-.5*f.y+f2.y-.5*f3.y,1.-2.5*f2.y+1.5*f3.y,.5*f.y+2.*f2.y-1.5*f3.y,-.5*f2.y+.5*f3.y);
 for(int j=0;j<4;++j)for(int i=0;i<4;++i){
  vec3 c=texelFetch(source,clamp(origin+ivec2(i-1,j-1),ivec2(0),size-1),0).rgb;
  sum+=c*x[i]*y[j];
  if(i>=1&&i<=2&&j>=1&&j<=2){low=min(low,c);high=max(high,c);}
 }
 return clamp(sum,low,high);
}
void main(){
 vec2 uv=texcoord+jitter.xy;
 ivec2 size=textureSize(motionMap,0),at=clamp(ivec2(floor(uv*vec2(size))),ivec2(0),size-1);
 vec3 current=upscale!=0?reconstruct(uv,size):texture(source,uv).rgb;
 vec4 motion=texelFetch(motionMap,at,0);
 // Decode the reactive bit BEFORE filtering. Ordinary low-specular asphalt
 // and planar water carry unrelated material flags in the lower seven bits.
 vec2 footprint=uv*vec2(size)-.5,phase=fract(footprint);
 vec4 taps=vec4(1.-phase.x,phase.x,phase.x,1.-phase.x)*vec4(phase.yy,1.-phase.yy);
 vec4 flags=textureGather(surfaceMap,uv,3);
 bool reactive=dot(taps,step(vec4(.5),flags))>.001;
 // Mark rejected history too, so spray or a passing headlamp cannot leak
 // into the first frame after the underlying opaque surface is uncovered.
 color=vec4(current,reactive?-1.:motion.w);
 if(reactive||valid==0||motion.z<=0.||motion.w<=0.)return;
 float separation=0.;
 if(upscale!=0||detailed!=0){
  ivec2 origin=ivec2(floor(footprint));
  vec4 primary=motion;
  for(int j=0;j<2;++j)for(int i=0;i<2;++i){
   vec4 tap=texelFetch(motionMap,clamp(origin+ivec2(i,j),ivec2(0),size-1),0);
   if(detailed!=0){
    // A road and a moving car can share a depth at the contact patch.
    // Detect conflicting motion without penalizing coherent camera pans.
    float w=(i==0?1.-phase.x:phase.x)*(j==0?1.-phase.y:phase.y);
    // The sky has no object velocity. A stationary pole against the
    // sky should still accumulate partial coverage under camera jitter.
    vec2 neighbour=tap.w>0.&&tap.z>0.?tap.xy:jitter.xy-jitter.zw;
    vec2 delta=(neighbour-primary.xy)/pixel;
    float conflict=smoothstep(.36,9.,dot(delta,delta));
    separation=max(separation,conflict*smoothstep(.005,.2,w));
   }else if(tap.w>0.&&tap.w<motion.w&&tap.w>motion.w*.90)motion=tap;
  }
 }
 color.a=motion.w;
 if(motion.z<=0.)return;
 vec2 velocity=motion.xy-jitter.xy+jitter.zw,oldUV=texcoord-velocity;
 if(any(isnan(oldUV))||any(lessThan(oldUV,vec2(0)))||any(greaterThan(oldUV,vec2(1))))return;

 // Filter only previous samples that belong to the reprojected surface.
 ivec2 historySize=textureSize(history,0);
 vec2 p=oldUV*vec2(historySize)-.5,f=fract(p);
 ivec2 origin=ivec2(floor(p));
 float depthTolerance=max(.06,motion.z*.014),coverage=0.;
 vec3 oldColor=vec3(0),fringeColor=vec3(0);
 float fringeCoverage=0.;
 for(int y=0;y<2;++y)for(int x=0;x<2;++x){
  vec4 tap=texelFetch(history,clamp(origin+ivec2(x,y),ivec2(0),historySize-1),0);
  float tapWeight=(x==0?1.-f.x:f.x)*(y==0?1.-f.y:f.y);
  if(tap.a<0.)continue;
  // Filter in bounded HDR space so a fractional overlap with a bright
  // sign cannot dominate the entire reprojected pixel.
  vec3 radiance=detailed!=0?temporalEncode(tap.rgb):tap.rgb;
  fringeColor+=radiance*tapWeight;
  fringeCoverage+=tapWeight;
  tapWeight*=1.-smoothstep(depthTolerance,depthTolerance*2.,abs(tap.a-motion.z));
  oldColor+=radiance*tapWeight;
  coverage+=tapWeight;
 }
 float motionPixels=length(velocity*vec2(historySize));
 // Retain partial coverage on static hairlines that move in and out of a sample with jitter.
 float silhouette=(1.-coverage)*.52*(1.-smoothstep(.08,.85,motionPixels));
 if(detailed!=0){
  // Do not refill holes from unrelated geometry. Only a jittered,
  // partially matched static edge benefits from a little extra coverage.
  silhouette*=smoothstep(.02,.35,coverage)*(1.-separation);
  if(all(equal(jitter.xy,jitter.zw)))silhouette=0.;
 }
 oldColor+=fringeColor*silhouette;
 coverage+=fringeCoverage*silhouette;
 if(coverage<.06)return;
 vec3 center=temporalEncode(current),low=center,high=center,mean=vec3(0),square=vec3(0);
 for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
  vec3 tap=temporalEncode(texture(source,uv+vec2(x,y)*pixel).rgb);
  low=min(low,tap);high=max(high,tap);mean+=tap/9.;square+=tap*tap/9.;
 }
 float radius=mix(1.65,.96,separation);
 vec3 spread=sqrt(max(vec3(0),square-mean*mean))*radius+vec3(.006,.004,.004);
 vec3 previous=detailed!=0?oldColor/coverage:temporalEncode(oldColor/coverage);
 vec3 minimum=min(center,max(low,mean-spread)),maximum=max(center,min(high,mean+spread));
 vec3 bounded=temporalClip(previous,minimum,maximum);
 if(detailed!=0){
  // Clip along the actual chroma transition rather than toward the center
  // of the box. A red light crossing a blue sign must not leave new hues.
  vec3 delta=previous-center;
  vec3 room=mix(center-minimum,maximum-center,step(vec3(0),delta));
  vec3 amount=mix(vec3(1),clamp(room/max(abs(delta),vec3(.00001)),0.,1.),step(vec3(.00001),abs(delta)));
  bounded=center+delta*min(amount.x,min(amount.y,amount.z));
 }
 // A clipped bright trail must not be re-used at the trailing edge of a pan.
 // Preserve converged street markings when the reprojected colour agrees.
 float correction=abs(previous.x-bounded.x)/max(.045,max(center.x,bounded.x));
 float agreement=1.-smoothstep(.14,.62,correction);
 float movingEdge=smoothstep(.72,5.,motionPixels)*smoothstep(.09,.31,high.x-low.x);
 agreement*=1.-.50*movingEdge*smoothstep(.08,.38,abs(previous.x-center.x));
 if(detailed!=0){
  float tintChange=length(previous.yz-bounded.yz);
  agreement*=(1.-.84*separation)*(1.-smoothstep(.035,.22,tintChange));
 }
 float blend=weight*sqrt(coverage)*agreement/(1.+motionPixels*.051);
 color.rgb=temporalDecode(mix(center,bounded,blend));
})GLSL";
inline const char *upscale = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,reactiveMap;uniform float sharpening,edgeStrength;
uniform vec2 pixel,sceneJitter;uniform int sameSize;
vec4 cubic(float v){float v2=v*v,v3=v2*v;return vec4(-.5*v+v2-.5*v3,1.-2.5*v2+1.5*v3,.5*v+2.*v2-1.5*v3,-.5*v2+.5*v3);}
vec3 sampleCubic(vec2 uv){vec2 size=vec2(textureSize(source,0)),p=uv*size-.5,base=floor(p),f=fract(p);vec4 cx=cubic(f.x),cy=cubic(f.y);vec3 c=vec3(0);for(int y=0;y<4;y++)for(int x=0;x<4;x++)c+=texture(source,(base+vec2(x-1,y-1)+.5)/size).rgb*cx[x]*cy[y];return c;}
float luma(vec3 c){return dot(c,vec3(.299,.587,.114));}
)GLSL"
#define JSD_AA_ARGS
#define JSD_AA_RGB vec3
#define JSD_AA_LUMA(value) luma(value)
#define JSD_AA_TAP(x,y) luma(textureLod(source,texcoord+vec2(x,y)*pixel,0.).rgb)
#define JSD_AA_BLEND(a,b,t) mix(a,b,t)
#define JSD_AA_STRING(...) #__VA_ARGS__
#define JSD_AA_TEXT(...) JSD_AA_STRING(__VA_ARGS__)
#include "dx12/shaders/diagonal_coverage.inc"
#undef JSD_AA_TEXT
#undef JSD_AA_STRING
#undef JSD_AA_BLEND
#undef JSD_AA_TAP
#undef JSD_AA_LUMA
#undef JSD_AA_RGB
#undef JSD_AA_ARGS
R"GLSL(
void main(){
 vec3 base=texture(source,texcoord).rgb;
 // Additive particles are already filtered and do not have valid opaque-surface edges.
 if(edgeStrength>0.&&texture(reactiveMap,texcoord+sceneJitter).a>=.5){color=vec4(base,1);return;}
 if(sameSize!=0&&sharpening<=0.&&edgeStrength<=0.){color=vec4(base,1);return;}
 vec3 a=texture(source,texcoord+vec2(pixel.x,0)).rgb,b=texture(source,texcoord-vec2(pixel.x,0)).rgb;
 vec3 c=texture(source,texcoord+vec2(0,pixel.y)).rgb,d=texture(source,texcoord-vec2(0,pixel.y)).rgb;
 vec3 low=min(base,min(min(a,b),min(c,d))),high=max(base,max(max(a,b),max(c,d)));
 vec3 center=sameSize!=0?base:clamp(sampleCubic(texcoord),low,high);
 if(edgeStrength>0.)center=diagonalResolve(center,b,a,d,c,edgeStrength);
 float contrast=dot(high-low,vec3(.25,.5,.25));
 float amount=sharpening*(1.-.94*smoothstep(.055,.32,contrast));
 color=vec4(clamp(center+(center-(a+b+c+d)*.25)*amount,low,high),1);
})GLSL";
#define JSD_BLOOM_RGB vec3
#define JSD_BLOOM_UV vec2
#define JSD_BLOOM_ARGUMENT
#define JSD_BLOOM_PARAMETER
#define JSD_BLOOM_SAMPLE(uv) textureLod(source, uv, 0.).rgb
#define JSD_BLOOM_VEC4 vec4
#define JSD_BLOOM_DEPTH sampler2D
#define JSD_BLOOM_SKY(uv) step(1.,textureGather(depthMap,uv))
#define JSD_BLOOM_STRING(...) #__VA_ARGS__
#define JSD_BLOOM_TEXT(...) JSD_BLOOM_STRING(__VA_ARGS__)
#define JSD_BLOOM_SCATTER_TEXT(...) JSD_BLOOM_STRING(__VA_ARGS__)
inline constexpr char bloomOptics[] =
#include "dx12/shaders/bloom_threshold.inc"
#include "dx12/shaders/bloom_optics.inc"
;
#undef JSD_BLOOM_SCATTER_TEXT
#undef JSD_BLOOM_TEXT
#undef JSD_BLOOM_STRING
#undef JSD_BLOOM_SAMPLE
#undef JSD_BLOOM_VEC4
#undef JSD_BLOOM_DEPTH
#undef JSD_BLOOM_SKY
#undef JSD_BLOOM_PARAMETER
#undef JSD_BLOOM_ARGUMENT
#undef JSD_BLOOM_UV
#undef JSD_BLOOM_RGB

inline const std::string bloom = std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,exposureMap;uniform float threshold,exposureEV;
uniform vec2 targetSize;uniform int autoExposure;
uniform sampler2D sceneDepth;uniform vec4 solarAperture;uniform vec2 solarJitter;
)GLSL")+bloomOptics+R"GLSL(
void main(){
 vec2 size=vec2(textureSize(source,0));
 float exposure=exp2(exposureEV)*(autoExposure!=0?texelFetch(exposureMap,ivec2(0),0).r:1.);
 float sunlight=0.;
 if(solarAperture.w>0. && all(lessThan(gl_FragCoord.xy,vec2(1))))
  sunlight=solarVisibility(sceneDepth,vec2(textureSize(sceneDepth,0)),solarJitter,solarAperture,size.x/size.y,exposure);
 vec2 scale=size/targetSize,begin=floor(gl_FragCoord.xy)*scale;
 vec3 sum=vec3(0);
 if(all(equal(size,targetSize*2.))){
  ivec2 origin=ivec2(begin);
  for(int y=0;y<2;++y)for(int x=0;x<2;++x)
   sum+=bloomHighlight(texelFetch(source,origin+ivec2(x,y),0).rgb,exposure,threshold);
  color=vec4(sum*.25,sunlight);
  return;
 }
 // Threshold discrete HDR texels before averaging to retain thin emitters.
 vec2 end=min(begin+scale,size);
 ivec2 firstPixel=ivec2(begin),lastPixel=ivec2(ceil(end));
 for(int y=firstPixel.y;y<lastPixel.y;++y)for(int x=firstPixel.x;x<lastPixel.x;++x){
  vec2 tap=vec2(x,y);
  vec2 coverage=min(end,tap+1.)-max(begin,tap);
  sum+=bloomHighlight(texelFetch(source,ivec2(tap),0).rgb,exposure,threshold)*coverage.x*coverage.y;
 }
 color=vec4(clamp(sum/(scale.x*scale.y),vec3(0),vec3(60000)),sunlight);
})GLSL";
inline const std::string bloomBlur = std::string(R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;uniform vec2 pixel;uniform float quality;
uniform vec2 sunUV;uniform vec3 solarTint;uniform float lensAspect;
)GLSL")+bloomOptics+R"GLSL(
void main(){
 vec3 halo=bloomScatter(texcoord,pixel,quality);
 float sunlight=texelFetch(source,ivec2(0),0).a;
 if(sunlight>0.)halo+=sunlight*solarFlare(texcoord,sunUV,solarTint,lensAspect);
 color=vec4(clamp(halo,vec3(0),vec3(60000)),1);
}
)GLSL";
inline const char *luminance = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,depthMap;uniform vec2 sceneJitter;
uniform int roadMeter;
void main(){float l=dot(max(texture(source,texcoord).rgb,vec3(0)),vec3(.2126,.7152,.0722));
 // GL uses a bottom-left origin. Meter below the horizon as on D3D12.
 vec2 p=texcoord-vec2(.5,roadMeter!=0?.40:.5);
 float weight=(.15+exp(-dot(p,p)*9.))*(texture(depthMap,texcoord+sceneJitter).r>=.999999?.05:1.);
 if(roadMeter!=0)weight*=1.-.76*smoothstep(.66,6.,l);
 // Deep black paint and tiny intense emitters should not drive the whole view.
 weight*=clamp(l/(l+.03)/(1.+l/64.),.025,1.);
 float value=log(clamp(l,.000244140625,4096.));color=vec4(value*weight,weight,value,1);})GLSL";
inline const char *exposure = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,previous;uniform float level,dt,speed,minEV,maxEV,exposureKey;uniform int valid,roadMeter;
void main(){vec2 meter=textureLod(source,vec2(.5),level).rg;float logAverage=meter.x/max(meter.y,.00001);
 float target=clamp(log2(exposureKey)-logAverage*1.442695,minEV,maxEV),old=log2(max(texture(previous,vec2(.5)).r,.000001));
 float rate=speed*(roadMeter!=0?(target>old?.70:1.35):(target>old?.45:1.));
 float value=valid!=0?mix(old,target,1.-exp(-dt*rate)):target;color=vec4(exp2(value),0,0,1);})GLSL";
inline const char *environment = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;uniform int face,irradiance;uniform float roughness;
float radical(uint bits){bits=(bits<<16u)|(bits>>16u);bits=((bits&0x55555555u)<<1u)|((bits&0xAAAAAAAAu)>>1u);bits=((bits&0x33333333u)<<2u)|((bits&0xCCCCCCCCu)>>2u);bits=((bits&0x0F0F0F0Fu)<<4u)|((bits&0xF0F0F0F0u)>>4u);bits=((bits&0x00FF00FFu)<<8u)|((bits&0xFF00FF00u)>>8u);return float(bits)*2.3283064365386963e-10;}
vec3 direction(vec2 uv){vec2 p=uv*2.-1.;if(face==0)return normalize(vec3(1,-p.y,-p.x));if(face==1)return normalize(vec3(-1,-p.y,p.x));if(face==2)return normalize(vec3(p.x,1,p.y));if(face==3)return normalize(vec3(p.x,-1,-p.y));if(face==4)return normalize(vec3(p.x,-p.y,1));return normalize(vec3(-p.x,-p.y,-1));}
vec3 sampleEnv(vec3 d,float lod){vec2 uv=vec2(atan(d.z,d.x)/6.283185+.5,acos(clamp(d.y,-1.,1.))/3.14159265);return textureLod(source,uv,lod).rgb;}
void main(){vec3 n=direction(texcoord),up=abs(n.y)<.99?vec3(0,1,0):vec3(1,0,0),t=normalize(cross(up,n)),b=cross(n,t);vec3 total=vec3(0);float weight=0.;for(uint i=0u;i<64u;i++){vec2 xi=vec2(float(i)/64.,radical(i));float angle=6.283185*xi.x;float cosTheta=irradiance!=0?sqrt(1.-xi.y):sqrt((1.-xi.y)/(1.+(pow(max(roughness,.001),4.)-1.)*xi.y));vec3 h=normalize(t*cos(angle)*sqrt(1.-cosTheta*cosTheta)+b*sin(angle)*sqrt(1.-cosTheta*cosTheta)+n*cosTheta);vec3 l=irradiance!=0?h:normalize(2.*dot(n,h)*h-n);float w=max(dot(n,l),0.);if(irradiance!=0)w=1.;if(w>0.){float nh=max(dot(n,h),.001),vh=nh,a2=pow(max(roughness,.001),4.),denom=nh*nh*(a2-1.)+1.,D=a2/max(3.14159265*denom*denom,.000001);float pdf=irradiance!=0?max(dot(n,l),.001)/3.14159265:D*nh/max(4.*vh,.001);float sampleSolidAngle=1./(64.*pdf+.0001),texelSolidAngle=12.56637/float(textureSize(source,0).x*textureSize(source,0).y);float lod=irradiance==0&&roughness<.001?0.:max(0.,.5*log2(sampleSolidAngle/texelSolidAngle));total+=sampleEnv(l,lod)*w;weight+=w;}}color=vec4(clamp(total/max(weight,.001),vec3(0),vec3(60000)),1);})GLSL";
inline const char *brdf = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
float radical(uint bits){bits=(bits<<16u)|(bits>>16u);bits=((bits&0x55555555u)<<1u)|((bits&0xAAAAAAAAu)>>1u);bits=((bits&0x33333333u)<<2u)|((bits&0xCCCCCCCCu)>>2u);bits=((bits&0x0F0F0F0Fu)<<4u)|((bits&0xF0F0F0F0u)>>4u);bits=((bits&0x00FF00FFu)<<8u)|((bits&0xFF00FF00u)>>8u);return float(bits)*2.3283064365386963e-10;}
void main(){float nv=max(texcoord.x,.001),r=texcoord.y;vec3 v=vec3(sqrt(1.-nv*nv),0,nv);vec2 sum=vec2(0);for(uint i=0u;i<64u;i++){float x=float(i)/64.,y=radical(i),ct=sqrt((1.-y)/(1.+(pow(r,4.)-1.)*y));vec3 h=vec3(cos(6.283185*x)*sqrt(1.-ct*ct),sin(6.283185*x)*sqrt(1.-ct*ct),ct),l=normalize(2.*dot(v,h)*h-v);float nl=max(l.z,0.),nh=max(h.z,0.),vh=clamp(dot(v,h),0.,1.);if(nl>0.){float k=r*r*.5,G=nv/(nv*(1.-k)+k)*nl/(nl*(1.-k)+k),visibility=G*vh/max(nh*nv,.001),f=pow(1.-vh,5.);sum+=vec2((1.-f)*visibility,f*visibility);}}color=vec4(sum/64.,0,1);})GLSL";
} // namespace rf::gfx::advanced
