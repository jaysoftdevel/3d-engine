#include "internal.hpp"
#include "frontier/detail/sun_shadow_grid.hpp"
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
    if (inspection_.stage<InspectionStage::Lighting) return;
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
    if (inspection_.stage<InspectionStage::Effects) return;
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
 gl.Enable(0x884F); // GL_TEXTURE_CUBE_MAP_SEAMLESS, including probe-only scenes.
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
 const float casterReach=detail::sunCasterReach(far);
 float begin=camera.nearPlane, previousEnd=begin;
 V3 f=normalized(camera.direction),sun=normalized(environment.sunDirection);if(length(sun)<.1f)sun={.3f,.8f,.2f};
 const auto previousMatrices = shadowMatrices;
 const bool paged = pagedShadowsActive();
 pagedCasters.clear();
 for(int c=0;c<cascadeCount;c++){
  // Keep the car and road splits sharp as the skyline coverage grows.
  const float extentLimit=low?78.f:195.f;
  const float splitBase=c==cascadeCount-1?far:std::min(far,extentLimit);
  const float end=splitBase*(low?lowFractions[c]:fractions[c]);
  shadowSplits[c]=end;
  shadowBlendStarts[c]=end-(end-previousEnd)*(c==cascadeCount-1?.26f:.28f);
  if(paged)shadowMatrices[c]=pagedCascadeMatrix(c,end,casterReach,sun);else{
  V3 center=camera.position+f*((begin+end)*.5f);
  float h=end*std::tan(camera.fovDegrees*pi/360),w=h*float(outputWidth)/outputHeight;
  const float extent=std::ceil((std::sqrt(h*h+w*w+std::pow((end-begin)*.5f,2.f))+2.15f)*16.f)/16.f;
  const float texel=2*extent/std::max(1,shadowSize/2);
  const auto lv=detail::SunShadowGrid(sun).snapped(center,texel,extent+casterReach,camera.position);
  shadowMatrices[c]=orthographic(-extent,extent,-extent,extent,.1f,2*(extent+casterReach))*lv;
  }
  begin=std::max(camera.nearPlane,shadowBlendStarts[c]-1.20f);
  previousEnd=end;
 }
 lightVP=shadowMatrices[cascadeCount-1];

 // Track each tile's exact caster inputs. A distant moving caster should
 // not invalidate the foreground tile, and lighting-only edits leave depth intact.
 const bool cacheable=!terrainRequested && scatterCommands.empty();
 std::array<bool,4> dirty{true,true,true,true};
 if(cacheable){
     auto& frame=sunShadowFrame;
     frame.casters.clear();
     for(auto& members:frame.members)members.clear();
     frame.sampleTimes.fill(0.f);
     std::array<std::optional<CullingFrustum>,4> frusta;
     for(int c=0;c<cascadeCount;++c)frusta[c].emplace(shadowMatrices[c]);
     const float rangeSquared=settings().viewDistance*settings().viewDistance;
     for(const auto index:opaqueOrder){
         const auto& draw=prepared[index];
         const auto& material=draw.source->material;
         if(!material.castShadow || draw.source->shadowLightId || draw.distanceSquared>rangeSquared)continue;
         const bool animated=material.windStrength!=0.f ||
             (material.waterMotion!=WaterMotion::Still && material.waveStrength>0.f);
         if(!paged){
             // Account for CPU/GPU rounding at the same shadow frustum edge.
             constexpr V3 margin{.004f,.004f,.004f};
             const DrawBounds bounds{draw.bounds.center,draw.bounds.halfExtent+margin};
             bool contributes=false;
             for(int c=0;c<cascadeCount;++c)if(frusta[c]->intersects(bounds)){
                 frame.members[c].push_back(frame.casters.size());
                 if(animated)frame.sampleTimes[c]=environment.atmosphere.time;
                 contributes=true;
             }
             if(!contributes)continue;
         }
         const bool masked=material.alphaMode==AlphaMode::Mask;
         const unsigned maskTexture=masked && material.surface==SurfaceKind::Textured
             ? material.albedoTexture.value:0u;
         const auto texture=textures.find(maskTexture);
         const auto lod=lodLevel(*draw.mesh,draw.instance);
         frame.casters.push_back({draw.source->mesh.value,draw.mesh->revision,maskTexture,
             texture==textures.end()?0u:texture->second.object,texture==textures.end()?-1:texture->second.residentMip,
             material.alphaMode,masked?material.alphaCutoff:0.f,
             masked?material.albedo.a:0.f,material.windStrength,material.waveStrength,
             material.waterMotion,material.windWeightFromAlpha,draw.instance.model.m,draw.damageStamp,
             draw.source->tireContact.radius,draw.source->tireContact.compression,lod});
         if(paged)pagedCasters.push_back({pagedCasterHash(frame.casters.back(),lod),draw.bounds,animated});
     }
     if(paged){
         sunShadowsValid=false;
         renderPagedShadows(previousCount);
         return;
     }
     if(sunShadowsValid && previousCount==cascadeCount){
         const auto& previous=previousSunShadowFrame;
         for(int c=0;c<cascadeCount;++c)dirty[c]=shadowMatrices[c].m!=previousMatrices[c].m ||
             frame.sampleTimes[c]!=previous.sampleTimes[c] ||
             !std::ranges::equal(frame.members[c],previous.members[c],[&](std::size_t now,std::size_t before){
                 return frame.casters[now]==previous.casters[before];
             });
     }
 }
 // Conventional cascade renders can overwrite page data.
 pagedCascades={};
 if(std::none_of(dirty.begin(),dirty.begin()+cascadeCount,[](bool changed){return changed;}))return;

 sunShadowsValid=false;
 gl.BindFramebuffer(GL_FRAMEBUFFER,shadowFbo);
 gl.Enable(0x0C11);
 gl.Enable(0x8037);
 gl.PolygonOffset(.92f,1.75f);
 const int tileSize=shadowSize/2;
 for(int c=0;c<cascadeCount;++c)if(dirty[c]){
     const int x=(c%2)*tileSize,y=(c/2)*tileSize;
     gl.Viewport(x,y,tileSize,tileSize);
     gl.Scissor(x,y,tileSize,tileSize);
     gl.Clear(0x100);
     lightVP=shadowMatrices[c];
     if(!cacheable || !sunShadowFrame.members[c].empty())drawCommands(shadowProgram,lightVP,true);
     if(terrainRequested)drawTerrain(true);
     drawScatter(true);
 }
 gl.Disable(0x8037);
 gl.Disable(0x0C11);
 lightVP=shadowMatrices[cascadeCount-1];
 if(cacheable){
     std::swap(previousSunShadowFrame,sunShadowFrame);
     sunShadowsValid=true;
 }
}
Renderer::Impl::ProbeChange Renderer::Impl::probeChange(const ProbeCache& cached,const ReflectionProbe& spec,
                                                       V3 sunDirection) const {
    const bool imageLit=environment.image.value && environment.imageLightingWeight>.12f;
    return {
        cached.spec.revision!=spec.revision || cached.environment!=environment.image.value ||
            distance(cached.spec.position,spec.position)>.001f,
        std::abs(cached.sun-environment.sunIntensity)>.52f ||
            std::abs(cached.storm-environment.storm)>.36f ||
            (environment.image.value && std::abs(cached.imageWeight-environment.imageLightingWeight)>.22f) ||
            (imageLit && std::cos(cached.imageRotation-environment.imageRotation)<.977f) ||
            (environment.sunIntensity>.1f && distance(cached.sunDirection,sunDirection)>.24f)
    };
}
std::array<std::optional<V3>,2> Renderer::Impl::probeCapturePositions() const {
    std::array<std::optional<V3>,2> positions{};
    if (compactScene || !requestedProbes[0]) return positions;
    const auto sunDirection=normalized(environment.sunDirection);
    for (unsigned i=0;i<requestedProbes.size() && requestedProbes[i];++i) {
        const auto& spec=*requestedProbes[i];
        const auto read=probeCache.find(spec.id);
        if (read==probeCache.end() || !read->second.raw || read->second.spec.resolution!=spec.resolution) {
            positions[i]=spec.position;
            continue;
        }
        const auto& cached=read->second;
        const auto change=probeChange(cached,spec,sunDirection);
        const bool due=spec.refreshFrames && frameIndex-cached.lastFrame>=spec.refreshFrames;
        // Filtering a completed cubemap and sampling an idle cached probe need no scene geometry.
        if (change.content || change.lighting || (cached.nextFace<6 && (cached.refreshing || due || !cached.ready)))
            positions[i]=spec.position;
    }
    return positions;
}
void Renderer::Impl::updateProbe(){
 activeProbes={};if(!requestedProbes[0]||compactScene)return;
 const auto sunDirection=normalized(environment.sunDirection);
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
     const auto change=probeChange(cached,spec,sunDirection);
     cached.spec=spec;
     cached.lastRequested=frameIndex;
     if (change.content || change.lighting) {
         if (change.content) cached.ready=false;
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
   for(auto e:{0x2802,0x2803,0x8072}) gl.TexParameteri(0x8513,e,GL_CLAMP_TO_EDGE);
   gl.TexParameteri(0x8513,0x813D,levels-1);
   return t;
  };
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

std::optional<Renderer::Impl::PlanarView> Renderer::Impl::planarView(float farDistance) const {
    if (compactScene || customMaterialShader || settings().wireframe || !reflectionHistory.raw.fbo ||
        !environment.reflectionPlaneHeight) return {};
    const float plane=*environment.reflectionPlaneHeight;
    if (camera.position.y<plane+.18f) return {};
    const auto age=frameIndex-planar.frame;
    const float moved=distance(camera.position,planar.camera.position);
    const float aligned=dot(camera.direction,planar.camera.direction);
    const float fovChange=std::abs(camera.fovDegrees-planar.camera.fovDegrees);
    const bool reusable=planar.ready && planar.plane==plane && moved<2.8f && aligned>.993f && fovChange<1.6f;
    if (reusable && (age<2u || (age<8u && moved<.25f && aligned>.9998f && fovChange<.16f))) {
        PlanarView cached{};
        cached.reuse=true;
        return cached;
    }
    Camera reflected=camera;
    reflected.position.y=2.f*plane-camera.position.y;
    reflected.direction.y=-camera.direction.y;
    const auto mirrorView=lookAt(reflected.position,reflected.position+reflected.direction);
    const float reach=std::min(farDistance,220.f);
    if (reach<=camera.nearPlane) return {};
    auto mirrorProjection=perspective(camera.fovDegrees*pi/180.f,float(outputWidth)/outputHeight,
        camera.nearPlane,reach);
    const auto skyVP=mirrorProjection*mirrorView;
    // Replace the mirrored camera's near plane with the water surface. The rest
    // of the frustum keeps the normal perspective, including objects above the real view.
    const auto normal=transformVector(mirrorView,{0,1,0});
    const float offset=reflected.position.y-plane-.016f;
    const V3 corner{std::copysign(1.f,normal.x)/mirrorProjection.m[0],
        std::copysign(1.f,normal.y)/mirrorProjection.m[5],-1.f};
    const float cornerW=(1.f+mirrorProjection.m[10])/mirrorProjection.m[14];
    const float denominator=dot(normal,corner)+offset*cornerW;
    if (denominator<=.001f) return {};
    const float scale=2.f/denominator;
    mirrorProjection.m[2]=normal.x*scale;
    mirrorProjection.m[6]=normal.y*scale;
    mirrorProjection.m[10]=normal.z*scale+1.f;
    mirrorProjection.m[14]=offset*scale;
    return PlanarView{plane,reflected,mirrorView,mirrorProjection,mirrorProjection*mirrorView,skyVP};
}

void Renderer::Impl::updatePlanarReflection(const std::optional<PlanarView>& capture) {
    planar.visible=false;
    if (!capture || std::none_of(prepared.begin(),prepared.end(),[](const auto& draw) {
        return draw.source && draw.cameraVisible && draw.source->material.planarReflection;
    })) return;
    if (capture->reuse) {
        planar.visible=true;
        return;
    }
    const int divisor=settings().reflections>=Quality::High?3:4;
    const int w=std::clamp(width/divisor,8,960),h=std::clamp(height/divisor,8,540);
    if (!planar.target.fbo) {
        planar.width=w;
        planar.height=h;
        planar.target=target(GL_RGBA16F,GL_RGBA,w,h);
        gl.GenRenderbuffers(1,&planar.depth);
        gl.BindRenderbuffer(0x8D41,planar.depth);
        gl.RenderbufferStorage(0x8D41,0x81A6,w,h);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER,0x8D00,0x8D41,planar.depth);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Planar reflection framebuffer incomplete");
    }

    const auto savedCamera=camera;
    const auto savedView=view,savedProjection=projection,savedVP=vp,savedInv=invVp;
    const auto savedPrevious=previousVP,savedPreviousView=previousView;
    const int savedWidth=width,savedHeight=height;
    const bool savedCount=countDraws,savedPrepass=depthPrepassed;
    camera=capture->camera;
    view=previousView=capture->view;
    projection=capture->projection;
    vp=previousVP=capture->viewProjection;
    invVp=inverse(vp);
    width=planar.width;
    height=planar.height;
    probeCapture=true;
    planarCapture=true;
    depthPrepassed=countDraws=false;
    uploadLights();
    gl.BindFramebuffer(GL_FRAMEBUFFER,planar.target.fbo);
    gl.Viewport(0,0,width,height);
    gl.Disable(GL_BLEND);
    gl.Enable(0x0B71);
    gl.DepthFunc(0x0201);
    gl.DepthMask(1);
    gl.ClearColor(0,0,0,1);
    gl.Clear(GL_COLOR_BUFFER_BIT|0x100);
    drawCommands(sceneProgram,vp,false);
    if (terrainRequested) drawTerrain(false);
    drawScatter(false);
    gl.DepthFunc(0x0203);
    gl.DepthMask(0);
    gl.UseProgram(probeSkyProgram);
    matrix(probeSkyProgram,"invViewProjection",inverse(capture->skyViewProjection));
    vector(probeSkyProgram,"eye",camera.position);
    bindSky(probeSkyProgram);
    fullscreen(probeSkyProgram,planar.target.fbo);
    gl.DepthMask(1);
    gl.DepthFunc(0x0201);

    // Filter the HDR capture once. Reused captures keep their specular mips,
    // so surface roughness costs one trilinear lookup instead of a five-tap blur.
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D,planar.target.texture);
    gl.GenerateMipmap(GL_TEXTURE_2D);
    gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,0x2703); // GL_LINEAR_MIPMAP_LINEAR

    planar.projection=capture->skyViewProjection;
    planar.camera=savedCamera;
    planar.plane=capture->plane;
    planar.frame=frameIndex;
    planar.ready=planar.visible=true;
    ++stats.planarReflectionCaptures;
    width=savedWidth;
    height=savedHeight;
    camera=savedCamera;
    view=savedView;
    projection=savedProjection;
    vp=savedVP;
    invVp=savedInv;
    previousVP=savedPrevious;
    previousView=savedPreviousView;
    countDraws=savedCount;
    depthPrepassed=savedPrepass;
    planarCapture=false;
    probeCapture=false;
    gl.Viewport(0,0,width,height);
}
}
