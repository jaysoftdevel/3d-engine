#pragma once
namespace rf::gfx::advanced {
inline const char *motionBlur = R"GLSL(#version 330 core
in vec2 texcoord;
out vec4 color;
uniform sampler2D source,motionMap,surfaceMap;
uniform vec2 size,jitterDelta;
uniform int maxSamples;
uniform float exposure,maxPixels;

ivec2 pixelAt(vec2 uv) {
    return clamp(ivec2(floor(uv*size)),ivec2(0),ivec2(size)-1);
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
    vec2 motion=shutterMotion(surface);
    float span=length(motion);
    if (span<.65 || reactive>.72) return;

    // Use an odd number of taps so the center is always sampled. More taps resolve long, fast streaks.
    int radius=min(maxSamples/2,max(1,int(ceil(span*.24))));
    vec3 result=color.rgb;
    float weightSum=1.;
    for (int i=-12;i<=12;++i) {
        if(abs(i)>radius || i==0) continue;
        float offset=float(i)/float(2*radius);
        vec2 uv=texcoord+motion*offset/size;
        if(any(lessThan(uv,vec2(0))) || any(greaterThan(uv,vec2(1)))) continue;
        ivec2 samplePixel=pixelAt(uv);
        vec4 tap=texelFetch(motionMap,samplePixel,0);
        vec2 tapMotion=shutterMotion(tap);
        float difference=length(tapMotion-motion);
        float agreement=1.-smoothstep(max(1.4,span*.20),max(3.6,span*.58),difference);
        float tolerance=max(.075,surface.w*(.015+.36*abs(offset)*span/size.y));
        float depth=1.-smoothstep(tolerance,tolerance*3.4,abs(tap.w-surface.w));
        float weight=depth*agreement*(1.-step(.5,texelFetch(surfaceMap,samplePixel,0).a))*
            (1.-1.4*offset*offset);
        // Near a silhouette use the validated pixel instead of bilinearly pulling in the other surface.
        vec3 sampleColor=mix(texelFetch(source,samplePixel,0).rgb,texture(source,uv).rgb,depth*agreement);
        result+=sampleColor*weight;
        weightSum+=weight;
    }
    color.rgb=mix(color.rgb,result/weightSum,smoothstep(.65,2.5,span)*(1.-reactive));
})GLSL";
inline const char *taa = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;
uniform sampler2D source,history,motionMap,surfaceMap;
uniform vec2 pixel;uniform vec4 jitter;uniform float weight;uniform int valid;
vec3 toYCoCg(vec3 c){return vec3(dot(c,vec3(.25,.5,.25)),.5*(c.r-c.b),.5*c.g-.25*(c.r+c.b));}
vec3 toRGB(vec3 c){return vec3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z);}
void main(){
 vec2 uv=texcoord+jitter.xy;
 vec3 current=texture(source,uv).rgb;
 ivec2 size=textureSize(motionMap,0),at=clamp(ivec2(floor(uv*vec2(size))),ivec2(0),size-1);
 vec4 motion=texelFetch(motionMap,at,0);
 color=vec4(current,motion.w);
 if(valid==0||motion.z<=0.||motion.w<=0.)return;
 vec2 velocity=motion.xy-jitter.xy+jitter.zw,oldUV=texcoord-velocity;
 if(any(isnan(oldUV))||any(lessThan(oldUV,vec2(0)))||any(greaterThan(oldUV,vec2(1))))return;

 // Filter only previous samples that belong to the reprojected surface.
 ivec2 historySize=textureSize(history,0);
 vec2 p=oldUV*vec2(historySize)-.5,f=fract(p);
 ivec2 origin=ivec2(floor(p));
 float depthTolerance=max(.06,motion.z*.014),coverage=0.;
 vec3 oldColor=vec3(0);
 for(int y=0;y<2;++y)for(int x=0;x<2;++x){
  vec4 tap=texelFetch(history,clamp(origin+ivec2(x,y),ivec2(0),historySize-1),0);
  float tapWeight=(x==0?1.-f.x:f.x)*(y==0?1.-f.y:f.y);
  tapWeight*=1.-smoothstep(depthTolerance,depthTolerance*2.,abs(tap.a-motion.z));
  oldColor+=tap.rgb*tapWeight;
  coverage+=tapWeight;
 }
 float motionPixels=length(velocity/pixel);
 // Retain partial coverage on static hairlines that move in and out of a sample with jitter.
 float silhouette=(1.-coverage)*.52*(1.-smoothstep(.08,.85,motionPixels));
 if(silhouette>0.){
  oldColor+=texture(history,oldUV).rgb*silhouette;
  coverage+=silhouette;
 }
 if(coverage<.06)return;
 vec3 center=toYCoCg(current),low=center,high=center,mean=vec3(0),square=vec3(0);
 for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
  vec3 tap=toYCoCg(texture(source,uv+vec2(x,y)*pixel).rgb);
  low=min(low,tap);high=max(high,tap);mean+=tap/9.;square+=tap*tap/9.;
 }
 vec3 spread=sqrt(max(vec3(0),square-mean*mean))*1.65+vec3(.006,.004,.004);
 vec3 bounded=clamp(toYCoCg(oldColor/coverage),max(low,mean-spread),min(high,mean+spread));
 float reactive=step(.5,texture(surfaceMap,uv).a);
 float blend=weight*sqrt(coverage)*(1.-reactive)/(1.+motionPixels*.065);
 color.rgb=clamp(mix(current,toRGB(bounded),blend),0.,1.);
})GLSL";
inline const char *upscale = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;uniform float sharpening;uniform vec2 pixel;uniform int sameSize;
vec4 cubic(float v){float v2=v*v,v3=v2*v;return vec4(-.5*v+v2-.5*v3,1.-2.5*v2+1.5*v3,.5*v+2.*v2-1.5*v3,-.5*v2+.5*v3);}
vec3 sampleCubic(vec2 uv){vec2 size=vec2(textureSize(source,0)),p=uv*size-.5,base=floor(p),f=fract(p);vec4 cx=cubic(f.x),cy=cubic(f.y);vec3 c=vec3(0);for(int y=0;y<4;y++)for(int x=0;x<4;x++)c+=texture(source,(base+vec2(x-1,y-1)+.5)/size).rgb*cx[x]*cy[y];return c;}
void main(){
 vec3 base=texture(source,texcoord).rgb;
 if(sameSize!=0&&sharpening<=0.){color=vec4(base,1);return;}
 vec3 a=texture(source,texcoord+vec2(pixel.x,0)).rgb,b=texture(source,texcoord-vec2(pixel.x,0)).rgb;
 vec3 c=texture(source,texcoord+vec2(0,pixel.y)).rgb,d=texture(source,texcoord-vec2(0,pixel.y)).rgb;
 vec3 low=min(base,min(min(a,b),min(c,d))),high=max(base,max(max(a,b),max(c,d)));
 float contrast=dot(high-low,vec3(.25,.5,.25));
 vec3 center=sameSize!=0?base:clamp(sampleCubic(texcoord),low,high);
 float amount=sharpening*(1.-.86*smoothstep(.07,.38,contrast));
 color=vec4(clamp(center+(center-(a+b+c+d)*.25)*amount,low,high),1);
})GLSL";
inline const char *bloom = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,exposureMap;uniform float threshold,exposureEV;uniform int first,autoExposure;
void main(){vec2 pixel=1./vec2(textureSize(source,0));vec3 c=vec3(0);for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++)c+=texture(source,texcoord+vec2(x,y)*pixel).rgb/9.;
 if(first!=0){float exposure=exp2(exposureEV)*(autoExposure!=0?texture(exposureMap,vec2(.5)).r:1.);
  float limit=threshold/max(exposure,.00001),knee=max(limit*.5,.00001),bright=max(c.r,max(c.g,c.b));
  float soft=clamp(bright-limit+knee,0.,2.*knee);soft=soft*soft/(4.*knee+.00001);c*=max(soft,bright-limit)/max(bright,.001);
 }color=vec4(clamp(c,vec3(0),vec3(60000)),1);})GLSL";
inline const char *blur = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,smaller;uniform vec2 direction;uniform int combine;
void main(){vec3 c=texture(source,texcoord).rgb*.227027;c+=(texture(source,texcoord+direction*1.38461538).rgb+texture(source,texcoord-direction*1.38461538).rgb)*.3162162;c+=(texture(source,texcoord+direction*3.23076704).rgb+texture(source,texcoord-direction*3.23076704).rgb)*.07027;if(combine!=0)c+=texture(smaller,texcoord).rgb*.65;color=vec4(clamp(c,vec3(0),vec3(60000)),1);})GLSL";
inline const char *luminance = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,depthMap;
void main(){float l=dot(max(texture(source,texcoord).rgb,vec3(0)),vec3(.2126,.7152,.0722));
 vec2 p=texcoord-.5;float weight=(.15+exp(-dot(p,p)*9.))*(texture(depthMap,texcoord).r>=.999999?.05:1.);
 // Deep black paint and tiny intense emitters should not drive the whole view.
 weight*=clamp(l/(l+.03)/(1.+l/64.),.025,1.);
 float value=log(clamp(l,.000244140625,4096.));color=vec4(value*weight,weight,value,1);})GLSL";
inline const char *exposure = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source,previous;uniform float level,dt,speed,minEV,maxEV;uniform int valid;
void main(){vec2 meter=textureLod(source,vec2(.5),level).rg;float logAverage=meter.x/max(meter.y,.00001);
 float target=clamp(log2(.18)-logAverage*1.442695,minEV,maxEV),old=log2(max(texture(previous,vec2(.5)).r,.000001));
 float rate=speed*(target>old?.45:1.),value=valid!=0?mix(old,target,1.-exp(-dt*rate)):target;color=vec4(exp2(value),0,0,1);})GLSL";
inline const char *environment = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;uniform sampler2D source;uniform int face,irradiance;uniform float roughness;
float radical(uint bits){bits=(bits<<16u)|(bits>>16u);bits=((bits&0x55555555u)<<1u)|((bits&0xAAAAAAAAu)>>1u);bits=((bits&0x33333333u)<<2u)|((bits&0xCCCCCCCCu)>>2u);bits=((bits&0x0F0F0F0Fu)<<4u)|((bits&0xF0F0F0F0u)>>4u);bits=((bits&0x00FF00FFu)<<8u)|((bits&0xFF00FF00u)>>8u);return float(bits)*2.3283064365386963e-10;}
vec3 direction(vec2 uv){vec2 p=uv*2.-1.;if(face==0)return normalize(vec3(1,-p.y,-p.x));if(face==1)return normalize(vec3(-1,-p.y,p.x));if(face==2)return normalize(vec3(p.x,1,p.y));if(face==3)return normalize(vec3(p.x,-1,-p.y));if(face==4)return normalize(vec3(p.x,-p.y,1));return normalize(vec3(-p.x,-p.y,-1));}
vec3 sampleEnv(vec3 d,float lod){vec2 uv=vec2(atan(d.z,d.x)/6.283185+.5,acos(clamp(d.y,-1.,1.))/3.14159265);return textureLod(source,uv,lod).rgb;}
void main(){vec3 n=direction(texcoord),up=abs(n.y)<.99?vec3(0,1,0):vec3(1,0,0),t=normalize(cross(up,n)),b=cross(n,t);vec3 total=vec3(0);float weight=0.;for(uint i=0u;i<64u;i++){vec2 xi=vec2(float(i)/64.,radical(i));float angle=6.283185*xi.x;float cosTheta=irradiance!=0?sqrt(1.-xi.y):sqrt((1.-xi.y)/(1.+(pow(max(roughness,.001),4.)-1.)*xi.y));vec3 h=normalize(t*cos(angle)*sqrt(1.-cosTheta*cosTheta)+b*sin(angle)*sqrt(1.-cosTheta*cosTheta)+n*cosTheta);vec3 l=irradiance!=0?h:normalize(2.*dot(n,h)*h-n);float w=max(dot(n,l),0.);if(irradiance!=0)w=1.;if(w>0.){float nh=max(dot(n,h),.001),vh=nh,a2=pow(max(roughness,.001),4.),denom=nh*nh*(a2-1.)+1.,D=a2/max(3.14159265*denom*denom,.000001);float pdf=irradiance!=0?max(dot(n,l),.001)/3.14159265:D*nh/max(4.*vh,.001);float sampleSolidAngle=1./(64.*pdf+.0001),texelSolidAngle=12.56637/float(textureSize(source,0).x*textureSize(source,0).y);float lod=irradiance==0&&roughness<.001?0.:max(0.,.5*log2(sampleSolidAngle/texelSolidAngle));total+=sampleEnv(l,lod)*w;weight+=w;}}color=vec4(clamp(total/max(weight,.001),vec3(0),vec3(60000)),1);})GLSL";
inline const char *brdf = R"GLSL(#version 330 core
in vec2 texcoord;out vec4 color;
float radical(uint bits){bits=(bits<<16u)|(bits>>16u);bits=((bits&0x55555555u)<<1u)|((bits&0xAAAAAAAAu)>>1u);bits=((bits&0x33333333u)<<2u)|((bits&0xCCCCCCCCu)>>2u);bits=((bits&0x0F0F0F0Fu)<<4u)|((bits&0xF0F0F0F0u)>>4u);bits=((bits&0x00FF00FFu)<<8u)|((bits&0xFF00FF00u)>>8u);return float(bits)*2.3283064365386963e-10;}
void main(){float nv=max(texcoord.x,.001),r=texcoord.y;vec3 v=vec3(sqrt(1.-nv*nv),0,nv);vec2 sum=vec2(0);for(uint i=0u;i<64u;i++){float x=float(i)/64.,y=radical(i),ct=sqrt((1.-y)/(1.+(pow(r,4.)-1.)*y));vec3 h=vec3(cos(6.283185*x)*sqrt(1.-ct*ct),sin(6.283185*x)*sqrt(1.-ct*ct),ct),l=normalize(2.*dot(v,h)*h-v);float nl=max(l.z,0.),nh=max(h.z,0.),vh=clamp(dot(v,h),0.,1.);if(nl>0.){float k=r*r*.5,G=nv/(nv*(1.-k)+k)*nl/(nl*(1.-k)+k),visibility=G*vh/max(nh*nv,.001),f=pow(1.-vh,5.);sum+=vec2((1.-f)*visibility,f*visibility);}}color=vec4(sum/64.,0,1);})GLSL";
} // namespace rf::gfx::advanced
