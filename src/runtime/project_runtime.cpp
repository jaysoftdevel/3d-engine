#include <frontier/punctual.hpp>
#include <string>
#include "jsd/filesystem.hpp"
#include "jsd/project_runtime.hpp"
#include <cstring>
#include <unordered_map>
#include <jsd/timing.hpp>
namespace jsd::project {
namespace {
size_t keyIndex(const Json&keys,float time){size_t lo=0,hi=keys.size();while(lo<hi){size_t m=(lo+hi)/2;if(keys[m][0].get<float>()<=time)lo=m+1;else hi=m;}return lo?lo-1:0;}
const Json& curve(const Json&j,const char*key){static Json none;if(j.contains(key))return j[key];return none;}
V3 vec(const Json&j){return {j.at(0),j.at(1),j.at(2)};}Json v(V3 p){return {p.x,p.y,p.z};}Json col(Color c){return {c.r,c.g,c.b,c.a};}Color color(const Json&j){return {j.at(0),j.at(1),j.at(2),j.size()>3?j.at(3).get<float>():1};}
Mat4 pose(const Document&d,Id id,float t){auto*o=d.find(id);auto m=matrix(evaluate(*o,t));return o->parent?pose(d,o->parent,t)*m:m;}
}
float scalarKeys(const Json&keys,float time,float fallback){if(!keys.is_array()||keys.empty())return fallback;size_t i=keyIndex(keys,time);float a=keys[i][1];if(i+1>=keys.size()||(keys[i].size()>2&&keys[i][2]=="step"))return a;float u=rf::clamp((time-keys[i][0].get<float>())/(keys[i+1][0].get<float>()-keys[i][0].get<float>()));if(keys[i].size()>2&&keys[i][2]=="smooth")u=u*u*(3-2*u);return rf::mix(a,keys[i+1][1].get<float>(),u);}
V3 vectorKeys(const Json&keys,float time,V3 fallback){if(!keys.is_array()||keys.empty())return fallback;size_t i=keyIndex(keys,time);auto a=vec(keys[i][1]);if(i+1>=keys.size())return a;float u=rf::clamp((time-keys[i][0].get<float>())/(keys[i+1][0].get<float>()-keys[i][0].get<float>()));return rf::mix(a,vec(keys[i+1][1]),u);}
Json emitterJson(const VfxSettings&s){return {{"preset",int(s.preset)},{"velocity",v(s.velocity)},{"gravity",v(s.gravity)},{"wind",v(s.wind)},{"start",col(s.start)},{"end",col(s.end)},{"rate",s.rate},{"lifetime",s.lifetime},{"lifetimeVariation",s.lifetimeVariation},{"size",s.size},{"sizeGrowth",s.sizeGrowth},{"spread",s.spread},{"spawnRadius",s.spawnRadius},{"drag",s.drag},{"turbulence",s.turbulence},{"restitution",s.restitution},{"friction",s.friction},{"floor",s.floor},{"softness",s.softness},{"stretch",s.stretch},{"capacity",s.capacity},{"seed",s.seed},{"collision",s.collision}};}
VfxSettings emitterSettings(const Json&j){VfxSettings s;s.preset=VfxPreset(j.value("preset",0));s.velocity=vec(j.value("velocity",v(s.velocity)));s.gravity=vec(j.value("gravity",v(s.gravity)));s.wind=vec(j.value("wind",v(s.wind)));s.start=color(j.value("start",col(s.start)));s.end=color(j.value("end",col(s.end)));
 #define FIELD(name) s.name=j.value(#name,s.name)
 FIELD(rate);FIELD(lifetime);FIELD(lifetimeVariation);FIELD(size);FIELD(sizeGrowth);FIELD(spread);FIELD(spawnRadius);FIELD(drag);FIELD(turbulence);FIELD(restitution);FIELD(friction);FIELD(floor);FIELD(softness);FIELD(stretch);FIELD(capacity);FIELD(seed);FIELD(collision);
 #undef FIELD
 return s;}
gfx::Camera camera(const Document&d,float time){Id requested=d.projectInfo.value("entryCamera",Id{});for(auto&o:d.objects)if(o.kind==Kind::Camera&&active(d,o,time)&&(!requested||requested==o.id)){auto m=pose(d,o.id,time);gfx::Camera c;c.position=rf::transformPoint(m,{});c.direction=rf::normalized(rf::transformVector(m,{0,0,-1}));auto &keys=curve(o.components,"fovKeys");c.fovDegrees=std::clamp(scalarKeys(keys,time,o.cameraFov)+(keys.is_array()&&!keys.empty()?o.cameraFov-keys[0][1].get<float>():0.f),10.f,150.f);c.nearPlane=o.components.value("nearPlane",.08f);if(o.physicalLens)c.optics=o.lens;return c;}return {};}
struct ProjectRenderer::Impl {
 gfx::Renderer&r;std::unordered_map<Id,const Object*> objectIndex;struct Gpu{std::shared_ptr<const Mesh>owner;std::vector<std::pair<unsigned,gfx::MeshId>>parts;};std::map<std::string,Gpu>meshes;std::map<std::pair<std::string,bool>,gfx::TextureId>textures;
 gfx::EnvironmentId image{};std::string environmentKey,warning;uint64_t lastRevision=0,terrainRevision=0;std::shared_ptr<const TerrainData> terrain;
 std::map<Id,std::unique_ptr<VfxEmitter>>emitters;float emitterTime=-1;FrameRateCounter frameRate;std::chrono::steady_clock::time_point previous=std::chrono::steady_clock::now();std::unique_ptr<AudioDevice> device;AudioMixer mixer;std::vector<Sound> sounds;bool audio=false;uint64_t lastAudioRevision=0;
 explicit Impl(gfx::Renderer&renderer):r(renderer){}
 ~Impl(){for(auto&[key,g]:meshes)for(auto [material,id]:g.parts)r.destroyMesh(id);for(auto&[key,id]:textures)r.destroyTexture(id);if(image.value)r.destroyEnvironment(image);}
 gfx::TextureId texture(const std::string&name,bool srgb=true){if(name.empty())return {};auto key=std::pair{name,srgb};if(textures.contains(key))return textures[key];Image im;try{im=loadImage(utf8_path(name));}catch(const std::exception&){warning="Missing project texture: "+name;im={2,2,4,{255,0,255,255,20,20,20,255,20,20,20,255,255,0,255,255}};}return textures[key]=r.createTexture(im.width,im.height,im.rgba,srgb);}
 gfx::Material material(const Surface&s){gfx::Material m;m.albedo=s.color;m.roughness=s.roughness;m.metallic=s.metallic;m.emissive={s.emissive.r*s.emission,s.emissive.g*s.emission,s.emissive.b*s.emission,1};m.clearcoat=s.clearcoat;m.normalScale=s.normalScale;m.doubleSided=s.doubleSided;m.alphaMode=gfx::AlphaMode(s.alphaMode);const int projection=s.engine.value("projection",0);m.projection=projection==int(gfx::TextureProjection::Pavement)||projection==int(gfx::TextureProjection::WeatheredUV)?gfx::TextureProjection(projection):(s.triplanar?gfx::TextureProjection::Triplanar:gfx::TextureProjection::UV);m.textureScale=s.textureScale;m.albedoTexture=texture(s.albedo);m.normalTexture=texture(s.normal,false);m.ormTexture=texture(s.orm,false);m.emissiveTexture=texture(s.emissiveMap);
 m.surface=gfx::SurfaceKind(s.engine.value("surface",0));m.surfaceSeed=s.engine.value("surfaceSeed",0u);m.surfaceWorld=s.engine.value("surfaceWorld",true);m.surfaceUV=s.engine.value("surfaceUV",false);m.wetness=s.engine.value("wetness",0.f);m.dust=s.engine.value("dust",0.f);m.sheen=s.engine.value("sheen",0.f);m.anisotropy=s.engine.value("anisotropy",0.f);
 m.detail={s.engine.value("detailCellsPerMetre",0.f),s.engine.value("detailColor",0.f),
           s.engine.value("detailRelief",0.f),s.engine.value("detailRoughness",0.f)};
 #define EXTRA(name) m.name=s.engine.value(#name,m.name)
 EXTRA(castShadow);EXTRA(castLocalShadow);EXTRA(receiveShadow);EXTRA(alphaCutoff);EXTRA(clearcoatRoughness);EXTRA(macroVariation);EXTRA(windStrength);EXTRA(windWeightFromAlpha);EXTRA(occlusionStrength);EXTRA(temporalReactive);EXTRA(wetnessVariation);EXTRA(surfaceWaterFilm);EXTRA(indirectSpecular);EXTRA(diffuseWrap);EXTRA(grazingOpacity);EXTRA(glassIOR);EXTRA(glassReflectance);EXTRA(glassThickness);EXTRA(interiorDepthMetres);EXTRA(planarReflection);EXTRA(probeReflectionsOnly);
 #undef EXTRA
 return m;}
 Gpu& gpu(const Object& object,int cap,uint64_t revision) {
    const auto suffix=":"+std::to_string(object.mirrorAxis)+":"+std::to_string(std::min(cap,object.subdivision));
    const auto key=object.sharedMesh?
        std::to_string(reinterpret_cast<uintptr_t>(object.sharedMesh.get()))+":"+object.meshRef+suffix:
        std::to_string(object.id)+"@"+std::to_string(revision)+suffix;
    if (auto found=meshes.find(key);found!=meshes.end())return found->second;
    std::optional<Mesh> modified;
    if (object.mirrorAxis>=0 || std::min(cap,object.subdivision)>0)
        modified=evaluated(object,cap);
    const auto& mesh=modified?*modified:geometry(object);
    Gpu gpu;
    gpu.owner=object.sharedMesh;
    if (auto authored=authoredTriangles(mesh)) {
        gpu.parts.emplace_back(authored->material,r.createIndexedMesh(authored->vertices,authored->indices));
    } else {
        for (auto& [mat,vertices]:triangles(mesh))
            if (!vertices.empty())gpu.parts.emplace_back(mat,r.createMesh(vertices));
    }
    return meshes.emplace(key,std::move(gpu)).first->second;
 }
 Mat4 objectPose(Id id,float time)const{const auto&o=*objectIndex.at(id);auto local=matrix(evaluate(o,time));return o.parent?objectPose(o.parent,time)*local:local;}
 bool visible(const Object&object,float time)const{const Object*o=&object;for(;;){if(!o->visible)return false;auto &keys=curve(o->components,"visibility");if(keys.is_array()&&!keys.empty()&&time>=keys[0][0].get<float>()&&!keys[keyIndex(keys,time)][1].get<bool>())return false;if(!o->parent)return true;o=objectIndex.at(o->parent);}}
 void sync(const Document& d,const RenderOptions& options) {
    if (lastRevision!=d.revision) {
        objectIndex.clear();
        std::set<const Mesh*> live;
        for (const auto& object:d.objects) {
            objectIndex.emplace(object.id,&object);
            if (object.sharedMesh)live.insert(object.sharedMesh.get());
        }
        for (auto i=meshes.begin();i!=meshes.end();) {
            if (!i->second.owner || !live.contains(i->second.owner.get())) {
                for (auto [slot,id]:i->second.parts)r.destroyMesh(id);
                i=meshes.erase(i);
            } else {
                ++i;
            }
        }
        emitters.clear();
        emitterTime=-1;
        lastRevision=d.revision;
    }
 if(terrainRevision!=d.terrain.revision||!terrain){terrain=std::make_shared<TerrainData>(d.terrain);terrainRevision=d.terrain.revision;}
 auto key=Json{{"image",d.environment.value("image",std::string{})},{"gain",d.environment.value("imageGain",1.f)},{"lower",d.environment.value("lowerHemisphere",Json{})},{"limit",d.environment.value("highlightLimit",0.f)}}.dump();if(key!=environmentKey){environmentKey=key;if(image.value){r.destroyEnvironment(image);image={};}if(d.environment.contains("image")&&!d.environment["image"].get<std::string>().empty()){auto hdr=loadHdr(d.environment["image"]);float gain=d.environment.value("imageGain",1.f);for(auto&f:hdr.rgb)f*=gain;if(d.environment.contains("lowerHemisphere")){auto c=color(d.environment["lowerHemisphere"]);for(int y=hdr.height/2;y<hdr.height;y++)for(int x=0;x<hdr.width;x++){auto i=(size_t(y)*hdr.width+x)*3;hdr.rgb[i]=c.r;hdr.rgb[i+1]=c.g;hdr.rgb[i+2]=c.b;}}image=r.createEnvironment(hdr.width,hdr.height,hdr.rgb,d.environment.value("highlightLimit",0.f));}}
 if(audio!=options.audio||(audio&&lastAudioRevision!=d.revision)){lastAudioRevision=d.revision;for(auto s:sounds)mixer.stop(s);sounds.clear();device.reset();audio=options.audio;if(audio){device=std::make_unique<AudioDevice>(mixer);for(auto&o:d.objects)if(o.kind==Kind::Audio&&o.visible){auto j=o.components.at("audio");if(!j.value("file",std::string{}).empty())try{sounds.push_back(mixer.play(loadWav(j.at("file")),o.transform.position,j.value("gain",1.f),j.value("loop",true),j.value("spatial",true)));}catch(const std::exception&e){warning=e.what();}}}}
 }
 void effects(const Document&d,float time){if(emitters.empty())for(auto&o:d.objects)if(o.kind==Kind::Emitter&&o.components.contains("emitter")){auto e=std::make_unique<VfxEmitter>(emitterSettings(o.components["emitter"]));auto snapshot=terrain;if(!o.components["emitter"].value("useConfiguredFloor",false))e->setSurface([snapshot](float x,float z){return snapshot->height(x,z);});emitters[o.id]=std::move(e);}
 if(time<emitterTime||time-emitterTime>.5f||emitterTime<0){for(auto&[id,e]:emitters)e->clear();emitterTime=0;}
 while(emitterTime+1e-6f<time){float h=std::min(1.f/120,time-emitterTime);emitterTime+=h;for(auto&[id,e]:emitters){auto*o=objectIndex.at(id);const auto &config=o->components.at("emitter");auto m=objectPose(id,emitterTime);e->setOrigin(rf::transformPoint(m,{}));V3 velocity=vec(config.value("velocity",Json::array({0,.4,0})));auto &velocityKeys=curve(config,"velocityKeys");auto initial=velocityKeys.is_array()&&!velocityKeys.empty()?vec(velocityKeys[0][1]):velocity;e->setVelocity(vectorKeys(velocityKeys,emitterTime,velocity)+velocity-initial);e->setEmitting(visible(*o,emitterTime)&&scalarKeys(curve(config,"enabledKeys"),emitterTime,1)>.5f);e->update(h);}}
 for(auto&[id,e]:emitters){auto*o=objectIndex.at(id);gfx::MeshId gravel{};auto mesh=o->components["emitter"].value("meshRef",std::string{});if(!mesh.empty()){Object temp;temp.meshRef=mesh;temp.sharedMesh=readMesh(utf8_path(d.meshAssets.at(mesh)));auto &g=gpu(temp,0,d.revision);if(!g.parts.empty())gravel=g.parts.front().second;}e->draw(r,gravel);}
 }
 void overlays(const Document&d,float time){for(auto&o:d.objects)if(o.kind==Kind::Overlay&&active(d,o,time)){auto j=o.components.at("overlay");auto rect=j.value("rect",std::vector<float>{0,0,1280,32});auto c=color(j.value("color",Json::array({1,1,1,1})));c.a*=scalarKeys(curve(j,"fadeKeys"),time,1);auto smooth=[](float a,float b,float t){t=rf::clamp((t-a)/(b-a));return t*t*(3-2*t);};if(j.contains("fadeIn"))c.a*=smooth(j["fadeIn"][0],j["fadeIn"][1],time);if(j.contains("fadeOut"))c.a*=1-smooth(j["fadeOut"][0],j["fadeOut"][1],time);if(c.a<=0)continue;auto type=j.value("type","rect");if(type=="image")r.image(texture(j.at("file"),false),rect.at(0),rect.at(1),rect.at(2),rect.at(3),c);else if(type=="text"||type=="fps"){std::string text=type=="fps"?"FPS: "+std::to_string(int(frameRate.fps())):j.value("text","");if(!j.contains("text")&&j.contains("textKeys")&&!j["textKeys"].empty())text=j["textKeys"][keyIndex(j["textKeys"],time)][1];r.text(rect.at(0),rect.at(1),text,j.value("scale",1.1f),c);}else{if(type=="progress")rect[2]*=time/d.duration;r.rect(rect.at(0),rect.at(1),rect.at(2),rect.at(3),c);}}}
};
ProjectRenderer::ProjectRenderer(gfx::Renderer&r):impl(std::make_unique<Impl>(r)){}ProjectRenderer::~ProjectRenderer()=default;
void ProjectRenderer::invalidate(){impl->lastRevision=0;}
void ProjectRenderer::reloadTextures(){for(auto&[key,id]:impl->textures)impl->r.destroyTexture(id);impl->textures.clear();impl->warning.clear();}
std::string ProjectRenderer::warning()const{return impl->warning;}
gfx::Material ProjectRenderer::material(const Surface&s){return impl->material(s);}
void ProjectRenderer::render(const Document&d,const gfx::Camera&camera,float time,float delta,const std::map<Id,Mat4>&world,const RenderOptions&options){auto&i=*impl;auto now=std::chrono::steady_clock::now();i.frameRate.sample(std::chrono::duration<double>(now-i.previous).count());i.previous=now;i.sync(d,options);i.mixer.setListener(camera.position,rf::normalized(rf::cross(camera.direction,{0,1,0})));auto environmentValue=[&](const char*key,float base){const auto&keys=curve(d.environment,key);return std::max(0.f,scalarKeys(keys,time,base)+(keys.is_array()&&!keys.empty()?base-keys[0][1].get<float>():0.f));};gfx::Environment env;env.deltaSeconds=delta;env.sunDirection=d.sunDirection;env.sunColor=d.sunColor;env.sunIntensity=environmentValue("sunIntensityKeys",d.sunIntensity);env.skyColor=d.skyColor;env.ambientIntensity=environmentValue("ambientIntensityKeys",d.ambient);env.fogDensity=environmentValue("fogDensityKeys",d.environment.value("fogDensity",0.f));env.shadowDistance=d.environment.value("shadowDistance",60.f);env.sunAngularRadius=d.environment.value("sunAngularRadius",env.sunAngularRadius);env.imageRotation=d.environment.value("rotation",0.f);env.image=i.image;
 env.imageLightingWeight=environmentValue("imageLightingWeightKeys",d.environment.value("imageLightingWeight",1.f));
 env.imageBackgroundWeight=environmentValue("imageBackgroundWeightKeys",d.environment.value("imageBackgroundWeight",1.f));
 if(const auto aerial=d.environment.find("aerialPerspective");aerial!=d.environment.end()){
  env.aerial.extinctionPerMetre=aerial->value("extinctionPerMetre",0.f);
  env.aerial.referenceHeightMetres=aerial->value("referenceHeightMetres",0.f);
  env.aerial.scaleHeightMetres=aerial->value("scaleHeightMetres",48.f);
  if(aerial->contains("albedo"))env.aerial.albedo=color(aerial->at("albedo"));
 }
 if(d.environment.contains("groundColor"))env.groundColor=color(d.environment["groundColor"]);if(d.environment.contains("atmosphere")){auto a=d.environment["atmosphere"];env.atmosphere.enabled=a.value("enabled",false);env.atmosphere.clouds=gfx::Quality(a.value("cloudQuality",3));env.atmosphere.cloudCoverage=a.value("coverage",.2f);env.atmosphere.cloudDensity=a.value("density",.9f);env.atmosphere.time=time;}
 env.atmosphere.time=time;
 i.r.begin(camera,env);
 for(auto &j:d.environment.value("reflectionProbes",Json::array())){gfx::ReflectionProbe p;p.id=j.value("id",uint64_t(1));p.position=vec(j.at("position"));p.halfExtent=vec(j.at("halfExtent"));p.revision=j.value("revision",0u)^unsigned(d.revision);p.refreshFrames=j.value("refreshFrames",60u);p.blendDistance=j.value("blendDistance",2.f);p.resolution=j.value("resolution",128u);i.r.reflectionProbe(p);}
 if(options.particles)for(auto &j:d.environment.value("fogVolumes",Json::array())){gfx::FogVolume f;f.position=vec(j.at("position"));f.halfExtent=vec(j.at("halfExtent"));f.density=j.value("density",.04f);f.noiseScale=j.value("noiseScale",.6f);f.anisotropy=j.value("anisotropy",.35f);if(j.contains("albedo"))f.albedo=color(j["albedo"]);if(j.contains("emission"))f.emission=color(j["emission"]);if(j.contains("velocity"))f.velocity=vec(j["velocity"]);i.r.fogVolume(f);}
 if(options.terrain&&d.terrain.enabled){gfx::Terrain t;auto snapshot=i.terrain;t.height=[snapshot](float x,float z){return snapshot->height(x,z);};if(!snapshot->colors.empty())t.color=[snapshot](float x,float z){return snapshot->color(x,z);};t.seed=d.terrain.seed;t.revision=unsigned(d.terrain.revision);t.material=i.material(d.materials.at(d.terrain.material));i.r.terrain(t);}
 for(auto&o:d.objects){if(!i.visible(o,time))continue;auto m=world.at(o.id);if(o.kind==Kind::Mesh&&options.geometry){auto&g=i.gpu(o,options.subdivisionCap,d.revision);for(auto[slot,id]:g.parts){gfx::Draw draw;draw.mesh=id;draw.modelMatrix=m;draw.material=i.material(d.materials.at(materialAt(o,slot,time)));if(options.style==1){draw.material.albedo={.58f,.62f,.68f,1.f};draw.material.albedoTexture={};draw.material.normalTexture={};draw.material.ormTexture={};draw.material.emissive={0,0,0,1};}draw.objectId=o.id*4096+slot+1;i.r.submit(draw);}}
 else if((o.kind==Kind::PointLight||o.kind==Kind::SpotLight||o.kind==Kind::DirectionalLight)&&
         (o.lumens>0||o.components.contains("intensityKeys"))){
  gfx::Light l;
  if(o.kind==Kind::DirectionalLight||o.components.value("khrPunctual",false)){
   l.type=o.kind==Kind::DirectionalLight?gfx::LightType::Directional:
          o.kind==Kind::SpotLight?gfx::LightType::Spot:gfx::LightType::Point;
   l.direction={0,0,-1}; l.position={};
   l.innerCone=o.innerCone; l.outerCone=o.outerCone;
   l.color=o.lightColor; l.radius=o.lightRange;
   auto &keys=curve(o.components,"intensityKeys");
   l.intensity=std::max(0.f,scalarKeys(keys,time,o.lumens)+(keys.is_array()&&!keys.empty()?o.lumens-keys[0][1].get<float>():0.f));
   l.falloff=gfx::LightFalloff::Punctual;
   l.stableDirectLighting=true;
   l.contactShadowReach=0;
   l=gfx::transformPunctual(l,m);
  } else if(o.components.value("legacyLight",false)||o.components.value("photometricCandela",false)){l.type=o.kind==Kind::SpotLight?gfx::LightType::Spot:gfx::LightType::Point;l.direction=rf::transformVector(m,{0,0,-1});l.innerCone=o.innerCone;l.outerCone=o.outerCone;l.falloff=o.components.value("photometricCandela",false)?gfx::LightFalloff::InverseSquare:gfx::LightFalloff::Legacy;l.position=rf::transformPoint(m,{});l.color=o.lightColor;l.radius=o.lightRange;auto &keys=curve(o.components,"intensityKeys");l.intensity=std::max(0.f,scalarKeys(keys,time,o.lumens)+(keys.is_array()&&!keys.empty()?o.lumens-keys[0][1].get<float>():0.f));}else l=o.kind==Kind::PointLight?gfx::pointLightLumens(rf::transformPoint(m,{}),o.lumens,o.lightRange,o.lightColor):gfx::spotLightLumens(rf::transformPoint(m,{}),rf::transformVector(m,{0,0,-1}),o.lumens,o.lightRange,o.innerCone,o.outerCone,o.lightColor);if(o.components.contains("colorKeys")){auto &keys=o.components["colorKeys"];if(!keys.empty()){auto sampled=color(keys[keyIndex(keys,time)][1]),initial=color(keys[0][1]);l.color={std::max(0.f,sampled.r+o.lightColor.r-initial.r),std::max(0.f,sampled.g+o.lightColor.g-initial.g),std::max(0.f,sampled.b+o.lightColor.b-initial.b),1};}}l.sourceRadiusMetres=o.components.value("sourceRadiusMetres",.05f);l.fogScattering=o.components.value("fogScattering",1.f);l.lensFlare=o.components.value("lensFlare",0.f);if(o.components.contains("sourceSpan"))l.sourceSpan=rf::transformVector(m,vec(o.components["sourceSpan"]));l.castShadow=o.kind==Kind::SpotLight&&l.radius>0.f&&l.outerCone<rf::pi/2&&o.components.value("castShadow",false);l.shadowId=o.id;l.shadowRevision=unsigned(d.revision);if(l.intensity>0 && l.color.r+l.color.g+l.color.b>0)i.r.light(l);}}
 if(options.particles)i.effects(d,time);if(options.overlays)i.overlays(d,time);if(options.beforeEnd)options.beforeEnd();i.r.end();
}
}
