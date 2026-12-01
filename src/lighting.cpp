#include "internal.hpp"
#include "shaders.hpp"
#include "lighting_shaders.hpp"
#include "scatter_shader.hpp"
#include "direct_denoise_shader.hpp"
#include <bit>
#include <stdexcept>
namespace rf::gfx {
using namespace vl;
namespace {
bool finite(V3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
Mat4 cubeView(V3 p,int face){
 const V3 directions[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
 const V3 ups[]={{0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0}};
 V3 f=directions[face],s=normalized(cross(f,ups[face])),u=cross(s,f);Mat4 m=Mat4::identity();
 m.m[0]=s.x;m.m[4]=s.y;m.m[8]=s.z;m.m[1]=u.x;m.m[5]=u.y;m.m[9]=u.z;
 m.m[2]=-f.x;m.m[6]=-f.y;m.m[10]=-f.z;m.m[12]=-dot(s,p);m.m[13]=-dot(u,p);m.m[14]=dot(f,p);return m;
}
}
void Renderer::reflectionProbe(const ReflectionProbe&p){
 if(!p.id||!finite(p.position)||!finite(p.halfExtent)||p.halfExtent.x<=0||p.halfExtent.y<=0||p.halfExtent.z<=0||
    !std::isfinite(p.blendDistance)||p.blendDistance<0||p.refreshFrames>1000000||
    !std::has_single_bit(p.resolution)||p.resolution<64||p.resolution>256)throw std::invalid_argument("Invalid reflection probe");
 auto&i=*impl;if(i.rendered)throw std::logic_error("Submit probes before rendering");
 const auto rank=[&](const ReflectionProbe& probe) {
     return std::pair{distance(probe.position,i.camera.position),probe.id};
 };
 for (auto& slot:i.requestedProbes) {
     if (slot && slot->id==p.id) { slot=p; return; }
 }
 auto candidate=std::optional{p};
 for (auto& slot:i.requestedProbes) {
     if (!slot || rank(*candidate)<rank(*slot)) std::swap(candidate,slot);
     if (!candidate) break;
 }
}
void Renderer::fogVolume(const FogVolume&v){
 if(!finite(v.position)||!finite(v.halfExtent)||!finite(v.velocity)||v.halfExtent.x<=0||v.halfExtent.y<=0||v.halfExtent.z<=0||
    !std::isfinite(v.density)||v.density<0||v.density>4||!std::isfinite(v.noiseScale)||v.noiseScale<=0||
    !std::isfinite(v.anisotropy)||std::abs(v.anisotropy)>.9f)throw std::invalid_argument("Invalid fog volume");
 for(float f:{v.albedo.r,v.albedo.g,v.albedo.b,v.emission.r,v.emission.g,v.emission.b})
  if(!std::isfinite(f)||f<0)throw std::invalid_argument("Invalid fog color");
 if(impl->rendered)throw std::logic_error("Submit fog before rendering");
 if(impl->fogVolumes.size()>=8)throw std::runtime_error("Fog volume budget exceeded");
 impl->fogVolumes.push_back(v);
}
void Renderer::Impl::initializeLighting(){
 const auto gi=settings().globalIllumination;
 const bool probes=settings().reflections!=Quality::Off || gi!=GlobalIllumination::Off;
 schedule(directDenoiseProgram,settings().stochasticLighting,shader::fullscreen,lighting::directDenoise);
 schedule(scatterProgram,false,lighting::scatterVertex,shader::sceneFragment);
 schedule(scatterMinimalProgram,false,lighting::scatterVertex,shader::minimalFragment);
 schedule(scatterShadowProgram,false,lighting::scatterVertex,shader::shadowFragment);
 schedule(probeSkyProgram,probes,shader::fullscreen,lighting::probeSky);
 schedule(probeFilterProgram,probes,shader::fullscreen,lighting::probeFilter);
}
void Renderer::Impl::releaseProbe(ProbeCache& p){
 for(auto t:{p.raw,p.specular,p.irradiance,p.pendingSpecular,p.pendingIrradiance})if(t)gl.DeleteTextures(1,&t);
 if(p.fbo)gl.DeleteFramebuffers(1,&p.fbo);
 if(p.depth)gl.DeleteRenderbuffers(1,&p.depth);
 p={};
}
void Renderer::Impl::releaseLighting(){
 for(auto&[id,p]:probeCache){(void)id;releaseProbe(p);}
 for(auto &[id,s]:scatterCache){(void)id;if(s.height)gl.DeleteTextures(1,&s.height);}scatterCache.clear();
 probeCache.clear();
}
void Renderer::Impl::bindProbe(unsigned p){
 const auto shade=[&](const ProbeCache* probe,const char* position,const char* extent,const char* blend,
                      const char* readiness,const char* maxLod,const char* specular,const char* irradiance,int specUnit,int irrUnit) {
     const bool ready=probe && probe->ready && !probeCapture;
     const auto spec=ready?probe->spec:ReflectionProbe{};
     scalar(p,readiness,ready?std::min(1.f,float(frameIndex-probe->firstPublish+1)/14.f):0.f);
     vector(p,position,spec.position);
     vector(p,extent,spec.halfExtent);
     scalar(p,blend,spec.blendDistance);
     scalar(p,maxLod,float(std::bit_width(spec.resolution)-1));
     bind(p,specular,ready?probe->specular:0,specUnit,0x8513);
     bind(p,irradiance,ready?probe->irradiance:0,irrUnit,0x8513);
 };
 shade(activeProbes[0],"probePosition","probeExtent","probeBlend","probeReady","probeMaxLod","localProbe","localIrradiance",14,5);
 if (p==lightingProgram)
     shade(activeProbes[1],"secondPosition","secondExtent","secondBlend","secondReady","secondMaxLod","secondProbe","secondIrradiance",12,15);
}
void Renderer::Impl::drawShadows(){
 const int previousCount=cascadeCount;
 cascadeCount=0;
 if(!shadowFbo || environment.sunIntensity<=0.f){sunShadowsValid=false;return;}
 const bool low=settings().shadows==Quality::Low;
 cascadeCount=low?2:4;stats.shadowCascades=unsigned(cascadeCount);
 float far=environment.shadowDistance>0?std::clamp(environment.shadowDistance,16.f,250.f):std::min(settings().viewDistance*.7f,180.f);
 const float fractions[]={.10f,.25f,.52f,1.f};
 const float lowFractions[]={.32f,1.f};
 const float casterReach=std::max(156.f,far*1.52f);
 float begin=camera.nearPlane, previousEnd=begin;
 V3 f=normalized(camera.direction),sun=normalized(environment.sunDirection);if(length(sun)<.1f)sun={.3f,.8f,.2f};
 const auto previousMatrices = shadowMatrices;
 const bool paged = pagedShadowsActive();
 pagedCasters.clear();
 for(int c=0;c<cascadeCount;c++){
  const float end=far*(low?lowFractions[c]:fractions[c]);
  shadowSplits[c]=end;
  shadowBlendStarts[c]=end-(end-previousEnd)*(c==cascadeCount-1?.26f:.28f);
  if(paged)shadowMatrices[c]=pagedCascadeMatrix(c,end,casterReach,sun);else{
  V3 center=camera.position+f*((begin+end)*.5f);
  float h=end*std::tan(camera.fovDegrees*pi/360),w=h*float(outputWidth)/outputHeight;
  const float extent=std::ceil((std::sqrt(h*h+w*w+std::pow((end-begin)*.5f,2.f))+2.15f)*16.f)/16.f;
  auto lv=lookAt(center+sun*(extent+casterReach),center);const auto origin=transformPoint(lv,{});
  float texel=2*extent/std::max(1,shadowSize/2);
  lv.m[12]+=std::round(origin.x/texel)*texel-origin.x;lv.m[13]+=std::round(origin.y/texel)*texel-origin.y;
  shadowMatrices[c]=orthographic(-extent,extent,-extent,extent,.1f,2*(extent+casterReach))*lv;
  }
  begin=std::max(camera.nearPlane,shadowBlendStarts[c]-1.20f);
  previousEnd=end;
 }
 lightVP=shadowMatrices[cascadeCount-1];

 // The upper atlas belongs to the sun. Reuse it only when the exact projection
 // and every input to the mesh depth pass match. Streaming terrain and GPU
 // scatter have independent mesh lifetimes, so they always render here.
 const bool cacheable = !terrainRequested && scatterCommands.empty();
 bool animated = false;
 sunShadowCasters.clear();
 if(cacheable){
     for(size_t index:opaqueOrder){
         const auto &draw = prepared[index];
         const auto &material = draw.source->material;
         if(!material.castShadow || draw.source->shadowLightId)continue;
         const bool masked = material.alphaMode == AlphaMode::Mask;
         const unsigned maskTexture = masked && material.surface == SurfaceKind::Textured
             ? material.albedoTexture.value : 0u;
         const auto texture=textures.find(maskTexture);
         animated |= material.windStrength != 0 || material.waterMotion!=WaterMotion::Still;
         sunShadowCasters.push_back({draw.source->mesh.value, draw.mesh->revision, maskTexture,
             texture==textures.end()?0u:texture->second.object,texture==textures.end()?-1:texture->second.residentMip,
             material.alphaMode, masked ? material.alphaCutoff : 0.f,
             masked ? material.albedo.a : 0.f, material.windStrength, material.waveStrength,
             material.waterMotion, draw.instance.model.m,draw.damageStamp,
             draw.source->tireContact.radius,draw.source->tireContact.compression});
         if(paged&&draw.distanceSquared<=settings().viewDistance*settings().viewDistance)
             pagedCasters.push_back({pagedCasterHash(sunShadowCasters.back(),lodLevel(*draw.mesh,draw.instance)),draw.bounds,
                 material.windStrength!=0||material.waterMotion!=WaterMotion::Still});
     }
 }
 if(paged && cacheable){renderPagedShadows(previousCount);return;}
 // Every other route redraws the whole sun atlas, so no clipmap page survives it.
 pagedCascades={};
 const std::array shadowView{camera.position.x, camera.position.y, camera.position.z,
     camera.fovDegrees, camera.nearPlane, settings().viewDistance,
     animated ? environment.atmosphere.time : 0.f};
 const bool sameMatrices = std::equal(shadowMatrices.begin(), shadowMatrices.end(),
     previousMatrices.begin(), [](const Mat4 &a, const Mat4 &b){return a.m == b.m;});
 if(cacheable && sunShadowsValid && previousCount==cascadeCount && sameMatrices && shadowView == previousSunShadowView &&
    sunShadowCasters == previousSunShadowCasters)return;

 sunShadowsValid = false;
 gl.BindFramebuffer(GL_FRAMEBUFFER,shadowFbo);
 gl.Enable(0x0C11);gl.Scissor(0,0,shadowSize,shadowSize);gl.Clear(0x100);gl.Disable(0x0C11);
 {
     gl.Enable(0x8037);gl.PolygonOffset(.92f,1.75f);
     for(int c=0;c<cascadeCount;c++){
         lightVP=shadowMatrices[c];
         gl.Viewport((c%2)*shadowSize/2,(c/2)*shadowSize/2,shadowSize/2,shadowSize/2);
         drawCommands(shadowProgram,lightVP,true);
         if(terrainRequested)drawTerrain(true);
         drawScatter(true);
     }
     gl.Disable(0x8037);
 }
 lightVP=shadowMatrices[cascadeCount-1];
 if(cacheable){
     previousSunShadowView = shadowView;
     previousSunShadowCasters.swap(sunShadowCasters);
     sunShadowsValid = true;
 }
}
void Renderer::Impl::updateProbe(){
 activeProbes={};if(!requestedProbes[0]||compactScene)return;
 const auto sunDirection=normalized(environment.sunDirection);
 const bool imageLit=environment.image.value && environment.imageLightingWeight>.12f;
 const auto recordLighting=[&](ProbeCache& probe) {
     probe.sun=environment.sunIntensity;
     probe.storm=environment.storm;
     probe.imageWeight=environment.imageLightingWeight;
     probe.imageRotation=environment.imageRotation;
     probe.sunDirection=sunDirection;
     probe.environment=environment.image.value;
 };
 ProbeCache* work=nullptr;
 for (unsigned i=0;i<requestedProbes.size() && requestedProbes[i];++i) {
     const auto& spec=*requestedProbes[i];
     if (!probeCache.contains(spec.id) && probeCache.size()>=8) {
         auto oldest=probeCache.end();
         for (auto it=probeCache.begin();it!=probeCache.end();++it) {
             if (std::any_of(requestedProbes.begin(),requestedProbes.end(),
                 [&](const auto& request){return request && request->id==it->first;})) continue;
             if (oldest==probeCache.end() || it->second.lastRequested<oldest->second.lastRequested) oldest=it;
         }
         releaseProbe(oldest->second);
         probeCache.erase(oldest);
     }
     auto& cached=probeCache[spec.id];
     if(cached.raw && cached.spec.resolution!=spec.resolution)releaseProbe(cached);
     const bool changed=cached.spec.revision!=spec.revision || cached.environment!=environment.image.value ||
         distance(cached.spec.position,spec.position)>.001f;
     const bool lightingChanged=std::abs(cached.sun-environment.sunIntensity)>.52f ||
         std::abs(cached.storm-environment.storm)>.36f ||
         (environment.image.value && std::abs(cached.imageWeight-environment.imageLightingWeight)>.22f) ||
         (imageLit && std::cos(cached.imageRotation-environment.imageRotation)<.977f) ||
         (environment.sunIntensity>.1f && distance(cached.sunDirection,sunDirection)>.24f);
     cached.spec=spec;
     cached.lastRequested=frameIndex;
     if (changed || lightingChanged) {
         if (changed) cached.ready=false;
         cached.nextFace=cached.filterTask=0;
         cached.refreshing=true;
         recordLighting(cached);
     }
     const bool due=spec.refreshFrames && frameIndex-cached.lastFrame>=spec.refreshFrames;
     if (!cached.ready || due) cached.refreshing=true;
     if (cached.refreshing && (!work || (!work->nextFace && cached.nextFace))) work=&cached;
     activeProbes[i]=&cached;
     stats.activeReflectionProbes+=unsigned(cached.ready);
 }
 if (!work) return;
 auto& p=*work;
 const auto& spec=p.spec;
 const int size=int(spec.resolution),mips=int(std::bit_width(spec.resolution));
 if(!p.raw){
  auto cube=[&](int edge,int levels){unsigned t;gl.GenTextures(1,&t);gl.BindTexture(0x8513,t);
   for(int mip=0;mip<levels;mip++)for(int face=0;face<6;face++)gl.TexImage2D(0x8515+face,mip,GL_RGBA16F,std::max(1,edge>>mip),std::max(1,edge>>mip),0,GL_RGBA,GL_FLOAT,nullptr);
   gl.TexParameteri(0x8513,GL_TEXTURE_MIN_FILTER,levels>1?0x2703:GL_LINEAR);gl.TexParameteri(0x8513,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
   for(auto e:{0x2802,0x2803,0x8072})gl.TexParameteri(0x8513,e,GL_CLAMP_TO_EDGE);gl.TexParameteri(0x8513,0x813D,levels-1);return t;};
  p.raw=cube(size,mips);p.specular=cube(size,mips);p.irradiance=cube(16,1);p.pendingSpecular=cube(size,mips);p.pendingIrradiance=cube(16,1);
  gl.GenFramebuffers(1,&p.fbo);gl.GenRenderbuffers(1,&p.depth);gl.BindRenderbuffer(0x8D41,p.depth);gl.RenderbufferStorage(0x8D41,0x81A6,size,size);
 }
 auto savedCamera=camera;auto savedView=view,savedProjection=projection,savedVP=vp,savedInvVp=invVp,savedInv=invProjection;
 auto savedPreviousVP=previousVP,savedPreviousView=previousView;int savedWidth=width,savedHeight=height;
 bool savedCount=countDraws;countDraws=false;probeCapture=true;depthPrepassed=false;
 camera.position=spec.position;camera.fovDegrees=90;camera.nearPlane=.08f;width=height=size;
 projection=perspective(pi*.5f,1,.08f,settings().viewDistance);invProjection=inverse(projection);
 gl.BindFramebuffer(GL_FRAMEBUFFER,p.fbo);gl.FramebufferRenderbuffer(GL_FRAMEBUFFER,0x8D00,0x8D41,p.depth);gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
 unsigned faceBudget=1;
 for(unsigned update=0;update<faceBudget&&p.nextFace<6;update++,p.nextFace++){
  int face=int(p.nextFace);view=cubeView(camera.position,face);vp=projection*view;invVp=inverse(vp);previousVP=vp;previousView=view;
  camera.direction={-view.m[2],-view.m[6],-view.m[10]};uploadLights();
  gl.BindFramebuffer(GL_FRAMEBUFFER,p.fbo);gl.FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,0x8515+face,p.raw,0);gl.Viewport(0,0,size,size);
  if(gl.CheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw std::runtime_error("Reflection capture incomplete");
  gl.Disable(GL_BLEND);gl.Enable(0x0B71);gl.DepthFunc(0x0201);gl.DepthMask(1);gl.ClearColor(environment.skyColor.r,environment.skyColor.g,environment.skyColor.b,1);gl.Clear(GL_COLOR_BUFFER_BIT|0x100);
  drawCommands(sceneProgram,vp,false);if(terrainRequested)drawTerrain(false);drawScatter(false);
  gl.DepthFunc(0x0203);gl.DepthMask(0);gl.UseProgram(probeSkyProgram);matrix(probeSkyProgram,"invViewProjection",inverse(vp));vector(probeSkyProgram,"eye",camera.position);
  bindSky(probeSkyProgram);fullscreen(probeSkyProgram,p.fbo);gl.DepthMask(1);gl.DepthFunc(0x0201);stats.reflectionProbeFaces++;
 }
 if(p.nextFace==6&&stats.reflectionProbeFaces==0){
  gl.Disable(0x0B71);gl.BindTexture(0x8513,p.raw);if(p.filterTask==0)gl.GenerateMipmap(0x8513);
  gl.UseProgram(probeFilterProgram);bind(probeFilterProgram,"source",p.raw,0,0x8513);
  gl.FramebufferRenderbuffer(GL_FRAMEBUFFER,0x8D00,0x8D41,0);
  const unsigned diffuseTask=unsigned(mips)*6u,end=diffuseTask+6u;
  for(unsigned work=0;work<6&&p.filterTask<end;work++,p.filterTask++){
   unsigned task=p.filterTask;int mode=task>=diffuseTask,mip=mode?0:int(task/6),face=int(task%6);
   gl.FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,0x8515+face,mode?p.pendingIrradiance:p.pendingSpecular,mip);
   integer(probeFilterProgram,"face",face);integer(probeFilterProgram,"irradiance",mode);scalar(probeFilterProgram,"roughness",float(mip)/float(mips-1));
   int edge=mode?16:std::max(1,size>>mip);gl.Viewport(0,0,edge,edge);gl.BindVertexArray(fullscreenVao);gl.DrawArrays(GL_TRIANGLES,0,3);stats.reflectionProbeFilters++;
  }
  if(p.filterTask==end){
   std::swap(p.specular,p.pendingSpecular);std::swap(p.irradiance,p.pendingIrradiance);
   if(!p.ready){p.firstPublish=frameIndex;++stats.activeReflectionProbes;}
   p.ready=true;p.refreshing=false;p.nextFace=0;p.filterTask=0;p.lastFrame=frameIndex;
   recordLighting(p);
  }
 }
 camera=savedCamera;view=savedView;projection=savedProjection;vp=savedVP;invVp=savedInvVp;invProjection=savedInv;previousVP=savedPreviousVP;previousView=savedPreviousView;
 width=savedWidth;height=savedHeight;countDraws=savedCount;probeCapture=false;
 gl.Viewport(0,0,width,height);
}
}
