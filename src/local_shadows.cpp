#include <string>
#include "internal.hpp"
#include "frontier/detail/light_bounds.hpp"
#include <bit>
#include <numeric>
namespace rf::gfx {
float Renderer::Impl::localShadowWeight(unsigned slot) const {
 const auto& shadow=localShadows[slot];
 if(!shadow.ready || shadow.light<0)return 0.f;
 const auto& light=shadow.spec;
 const float blend=light.shadowBlendFrames?
     clamp(float(frameIndex-shadow.firstReadyFrame+1u)/float(light.shadowBlendFrames)):1.f;
 return blend*light.shadowStrength;
}
void Renderer::Impl::bindLocalShadows(unsigned program){
 for(unsigned j=0;j<localShadows.size();j++){
  auto &s=localShadows[j];auto suffix="["+std::to_string(j)+"]";
  integer(program,("localShadowLights"+suffix).c_str(),s.ready?s.light:-1);
  if(!s.ready || s.light<0)continue;
  matrix(program,("localShadowMatrices"+suffix).c_str(),s.matrix);
  auto &l=s.spec;gl.Uniform4f(uniform(program,"localShadowRanges"+suffix),.05f,l.radius,l.sourceRadiusMetres,std::tan(l.outerCone));
  scalar(program,("localShadowBlend"+suffix).c_str(),localShadowWeight(j));
 }
}
void Renderer::Impl::updateLocalShadows(){
 for(auto &s:localShadows)s.light=-1;
 if(!shadowFbo||compactScene)return;
 const auto sceneStamp=[&](const Light& light,const FrustumPlanes& planes){
  uint64_t stamp=1469598103934665603ull;
  const auto add=[&](uint64_t v){stamp=(stamp^v)*1099511628211ull;};
  const auto nearLight=[&](V3 center,float radius){
   const V3 offset=center-light.position;
   const float reach=radius+light.radius;
   return dot(offset,offset)<=reach*reach;
  };
  for(const auto& draw:prepared){
   if(!draw.source)continue;
   const auto& m=draw.source->material;
   if(!m.castShadow||!m.castLocalShadow||m.alphaMode==AlphaMode::Blend||m.alphaMode==AlphaMode::Additive||
      (draw.source->shadowLightId && draw.source->shadowLightId!=light.shadowId) ||
      draw.distanceSquared>settings().viewDistance*settings().viewDistance || outsideFrustum(draw.bounds,planes))continue;
   add(draw.source->mesh.value);add(draw.mesh->vao);add(draw.mesh->revision);add(lodLevel(*draw.mesh,draw.instance));add(unsigned(m.alphaMode));
   if(m.alphaMode==AlphaMode::Mask){
    add(m.albedoTexture.value);add(std::bit_cast<unsigned>(m.alphaCutoff));add(std::bit_cast<unsigned>(m.albedo.a));
    if(const auto map=textures.find(m.albedoTexture.value);map!=textures.end()){
     add(map->second.object);add(unsigned(map->second.residentMip));
    }
   }
   for(float f:draw.instance.model.m)add(std::bit_cast<unsigned>(f));
   if(draw.damageStamp)add(draw.damageStamp);
   if(m.windStrength!=0 || m.waterMotion!=WaterMotion::Still) {
    add(std::bit_cast<unsigned>(environment.atmosphere.time));
    add(std::bit_cast<unsigned>(m.windStrength));add(m.windWeightFromAlpha);
   }
   add(unsigned(m.waterMotion));add(std::bit_cast<unsigned>(m.waveStrength));
   if(draw.source->tireContact.compression>0.f) {
    add(std::bit_cast<unsigned>(draw.source->tireContact.radius));
    add(std::bit_cast<unsigned>(draw.source->tireContact.compression));
   }
  }
  if(terrainRequested&&terrainSpec.material.castShadow&&terrainSpec.material.castLocalShadow){
   add(terrainSpec.seed);add(terrainSpec.revision);
   for(const auto& [key,tile]:tiles){
    if(!nearLight(tile.mesh.center,tile.mesh.radius))continue;
    add(unsigned(key.first));add(unsigned(key.second));add(tile.mesh.vao);
   }
  }
  for(const auto& s:scatterCommands){
   if(!s.material.castShadow||!s.material.castLocalShadow)continue;
   // Scatter computes instance elevations on demand. Its horizontal bounds are known without sampling terrain.
   const float x=std::max(0.f,std::abs(light.position.x-s.center.x)-s.halfExtent.x);
   const float z=std::max(0.f,std::abs(light.position.z-s.center.z)-s.halfExtent.z);
   if(std::hypot(x,z)>light.radius+s.maxScale)continue;
   add(s.id);add(s.revision);add(s.count);add(s.seed);add(s.mesh.value);
   for(float f:{s.center.x,s.center.y,s.center.z,s.halfExtent.x,s.halfExtent.y,s.halfExtent.z,s.minScale,s.maxScale,s.heightOffset})add(std::bit_cast<unsigned>(f));
   if(s.material.windStrength!=0) {
    add(std::bit_cast<unsigned>(environment.atmosphere.time));
    add(std::bit_cast<unsigned>(s.material.windStrength));add(s.material.windWeightFromAlpha);
   }
  }
  return stamp;
 };
 std::vector<size_t> selected;
 for(size_t j=0;j<lights.size();j++){
  auto &l=lights[j];std::array<float,4> bounds;
  if(l.castShadow&&l.shadowStrength>0.f&&l.intensity>0&&detail::lightBounds(transformPoint(view,l.position),l.radius,camera.nearPlane,projection.m[0],projection.m[5],bounds))selected.push_back(j);
 }
 auto weight=[&](size_t j){auto &l=lights[j];const bool cached=std::any_of(localShadows.begin(),localShadows.end(),
     [&](const LocalShadow& s){return s.id==l.shadowId&&s.ready;});
     return (cached?1.12f:1.f)*l.intensity*l.shadowStrength*(.2126f*l.color.r+.7152f*l.color.g+.0722f*l.color.b)/(1+dot(l.position-camera.position,l.position-camera.position));};
 // Compute each candidate's weight once; the comparator below is invoked O(n log n) times during the sort.
 std::vector<float> weights(selected.size());
 for(size_t j=0;j<selected.size();j++)weights[j]=weight(selected[j]);
 std::vector<size_t> order(selected.size());
 std::iota(order.begin(),order.end(),size_t{0});
 std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){float x=weights[a],y=weights[b];return x==y?lights[selected[a]].shadowId<lights[selected[b]].shadowId:x>y;});
 std::vector<size_t> sorted(selected.size());
 for(size_t j=0;j<order.size();j++)sorted[j]=selected[order[j]];
 selected=std::move(sorted);
 if(selected.size()>4)selected.resize(4);
 for(auto index:selected){auto &l=lights[index];auto slot=std::find_if(localShadows.begin(),localShadows.end(),[&](auto&s){return s.id==l.shadowId;});
  if(slot==localShadows.end())slot=std::find_if(localShadows.begin(),localShadows.end(),[&](auto&s){return std::none_of(selected.begin(),selected.end(),[&](size_t j){return lights[j].shadowId==s.id;});});
  bool changed=slot->id!=l.shadowId||slot->revision!=l.shadowRevision||distance(slot->spec.position,l.position)>.00001f||distance(slot->spec.direction,l.direction)>.00001f||slot->spec.outerCone!=l.outerCone||slot->spec.radius!=l.radius;
  if(slot->id!=l.shadowId)slot->lastFrame=slot->firstReadyFrame=0;
  if(changed)slot->ready=false;
  slot->id=l.shadowId;slot->light=int(index);slot->revision=l.shadowRevision;slot->spec=l;
 }
 std::array<uint64_t,4> stamps{};
 std::vector<unsigned> work;
 for(unsigned j=0;j<localShadows.size();++j){
  auto& slot=localShadows[j];
  if(slot.light<0)continue;
  const auto& light=slot.spec;
  if(!slot.ready)
   slot.matrix=perspective(light.outerCone*2,1,.05f,light.radius)*lookAt(light.position,light.position+normalized(light.direction));
  stamps[j]=sceneStamp(light,frustumPlanes(slot.matrix));
  if(!slot.ready||slot.sceneStamp!=stamps[j])work.push_back(j);
 }
 if(work.empty()){
  for(const auto& s:localShadows)if(s.light>=0&&s.ready)stats.localShadowMaps++;
  return;
 }
 std::stable_sort(work.begin(),work.end(),[&](unsigned a,unsigned b){
  return localShadows[a].lastFrame<localShadows[b].lastFrame;
 });
 auto savedVP=lightVP;bool savedCount=countDraws;countDraws=false;
 gl.BindFramebuffer(vl::GL_FRAMEBUFFER,shadowFbo);gl.Enable(0x0B71);gl.DepthMask(1);gl.Enable(0x0C11);gl.Enable(0x8037);gl.PolygonOffset(1.1f,1.5f);
 for(unsigned j=0;j<std::min(size_t(2),work.size());j++){
  auto index=work[j];auto&s=localShadows[index];auto&l=s.spec;
  int edge=shadowSize/2,x=int(index%2)*edge,y=shadowSize+int(index/2)*edge;
  gl.Scissor(x,y,edge,edge);gl.Viewport(x,y,edge,edge);gl.Clear(0x100);lightVP=s.matrix;localShadowDrawLight=l.shadowId;
  drawCommands(shadowProgram,lightVP,true);if(terrainRequested)drawTerrain(true);drawScatter(true);
  if(s.firstReadyFrame==0)s.firstReadyFrame=frameIndex;
  s.ready=true;s.lastFrame=frameIndex;s.sceneStamp=stamps[index];stats.localShadowUpdates++;
 }
 // A map in the same light projection can cover the frame while casters await refresh.
 // A changed light projection marks the slot unready until the new map is drawn.
 gl.Disable(0x0C11);gl.Disable(0x8037);lightVP=savedVP;countDraws=savedCount;localShadowDrawLight=0;
 for(auto &s:localShadows)if(s.light>=0&&s.ready)stats.localShadowMaps++;
}
}
