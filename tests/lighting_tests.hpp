#pragma once
#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include <jsd/strands.hpp>
#include "process_id.hpp"
#include <iostream>
template<class Check>void lightingGraphicsTests(rf::gfx::Renderer&r,Check check){
 using namespace rf;using namespace rf::gfx;
 auto initial=r.settings().requested;auto path=std::filesystem::temp_directory_path()/("jsd-lighting-"+std::to_string(jsdTestProcessId())+".ppm");
 auto image=[&]{r.check();r.screenshot(path);return jsd::loadImage(path);};
 auto center=[](const jsd::Image&i,int channel){double sum=0;int n=0;for(int y=i.height/2-8;y<i.height/2+8;y++)for(int x=i.width/2-8;x<i.width/2+8;x++){sum+=i.rgba[(size_t(y)*i.width+x)*4+channel];n++;}return sum/n;};
 auto settings=GraphicsSettings::legacy();settings.textureQuality=TextureQuality::High;settings.globalIllumination=GlobalIllumination::Hybrid;settings.reflections=Quality::Medium;settings.viewDistance=80;r.setSettings(settings);
 Camera camera{{0,1,-4},{0,0,1},60,.08f};Environment env;env.sunIntensity=0;env.ambientIntensity=0;env.skyColor={0,0,0,1};env.groundColor={0,0,0,1};env.fogDensity=0;
 ReflectionProbe probe;probe.id=340;probe.position={0,1,0};probe.halfExtent={10,7,10};probe.refreshFrames=0;probe.blendDistance=.5f;
 auto nearby=probe;
 nearby.id=341;nearby.position.x=3.f;
 const auto sceneBox=r.createMesh(makeBox());
 auto reflected=[&](bool capture,bool overlap=false,bool sceneryInProbe=true){
  r.begin(camera,env);if(capture)r.reflectionProbe(probe);
  if(overlap)r.reflectionProbe(nearby);
  Material mirror;mirror.albedo={.8f,.8f,.8f,1};mirror.metallic=1;mirror.roughness=.12f;
  r.primitive(Primitive::Box,{{0,1,3},{2,2,1},0},mirror);
  Material wall;wall.emissive={3,.01f,.005f,1};
  Draw scenery{sceneBox,{{0,1,-6},{16,8,.1f},0},wall,0,{},sceneryInProbe};
  r.submit(scenery);
  r.end();return image();
 };
 auto noProbe=reflected(false);auto withProbe=noProbe;unsigned faces=0;bool bounded=true,delayed=false;
 for(int frame=0;frame<15;frame++){withProbe=reflected(true);auto stats=r.statistics();faces+=stats.reflectionProbeFaces;bounded&=stats.reflectionProbeFaces<=1&&stats.reflectionProbeFilters<=6;if(frame==0)delayed=stats.activeReflectionProbes==0;}
 check(faces==6&&bounded&&delayed&&r.statistics().activeReflectionProbes==1,"probe publication waits for a complete capture with bounded per-frame capture/filter work");
 for(int frame=0;frame<14;frame++)withProbe=reflected(true,true);
 check(center(withProbe,0)>center(noProbe,0)+35&&center(withProbe,0)>center(withProbe,2)+35,"offscreen red scenery appears in a box-projected reflection");
 reflected(true,true);
 check(r.statistics().activeReflectionProbes==2,"overlapping probes become resident together within the shared capture budget");
 reflected(true);check(r.statistics().reflectionProbeFaces==0,"static scene probes reuse cached captures");
 probe.revision++;reflected(true);check(r.statistics().reflectionProbeFaces==1&&r.statistics().activeReflectionProbes==0,"probe edits start an incremental refresh without a six-face stall");
 for(int frame=0;frame<15;frame++)reflected(true);
 probe.refreshFrames=1;reflected(true);check(r.statistics().reflectionProbeFaces==1,"dynamic probe refresh amortizes one face per frame");
 settings.reflections=Quality::Off;settings.globalIllumination=GlobalIllumination::AmbientProbe;r.setSettings(settings);
 probe.id=342;probe.resolution=256;probe.refreshFrames=0;
 auto highProbe=noProbe;
 for(int frame=0;frame<30;frame++)highProbe=reflected(true);
 check(r.statistics().activeReflectionProbes==1&&center(highProbe,0)>center(noProbe,0)+35,
       "256-pixel probes deliver specular radiance with screen tracing disabled");
 probe.id=343;
 auto excludedProbe=noProbe;
 for(int frame=0;frame<30;frame++)excludedProbe=reflected(true,false,false);
 check(r.statistics().activeReflectionProbes==1&&center(excludedProbe,0)+35<center(highProbe,0),
       "excluded moving meshes stay out of the local reflection capture");
 r.destroyMesh(sceneBox);
 {
  auto raySettings=settings;
  raySettings.reflections=Quality::Medium;
  raySettings.worldRayReflections=true;
  r.setSettings(raySettings);
  const std::array proxy{ReflectionBox{{0,2.5f,10.f},{4.f,2.4f,1.f},.18f,{7.f,.015f,.015f,1},1.f}};
  r.setReflectionGeometry(proxy);
  auto reflectionWorld=env;
  reflectionWorld.ambientIntensity=1.f;
  reflectionWorld.skyColor={.24f,.23f,.22f,1.f};
  reflectionWorld.groundColor={.17f,.16f,.15f,1.f};
  reflectionWorld.sunDirection={0,-1,0};
  const auto rayFrame=[&](bool enabled){
   reflectionWorld.useReflectionGeometry=enabled;
   r.resetHistory();
   r.begin({{0,1.3f,-8.f},normalized(V3{0,-1.3f,8.f}),49.f,.06f},reflectionWorld);
   Material surface;surface.albedo={.17f,.17f,.17f,1};surface.roughness=.22f;
   surface.clearcoat=.92f;surface.clearcoatRoughness=.09f;
   r.primitive(Primitive::Box,{{0,-.13f,6.f},{27.f,.26f,39.f},0},surface);
   r.end();
   return image();
  };
  const auto skyOnly=rayFrame(false),trace=rayFrame(true);
  check(r.statistics().worldReflectionTracing && center(trace,0)>center(skyOnly,0)+9 &&
        center(trace,0)>center(trace,2)+9,"world reflection rays recover an offscreen proxy on a glossy surface");
  r.setReflectionGeometry({});
 }
 settings.reflections=Quality::Off;settings.globalIllumination=GlobalIllumination::Off;r.setSettings(settings);
 auto glazing=[&](float opacity, bool angled){
  const V3 target{0,1,0},eye=angled?V3{-7,1,-1.4f}:V3{0,1,-4};
  r.begin({eye,normalized(target-eye),38,.08f},env);
  Material interior;interior.albedo={0,0,0,1};interior.emissive={.62f,.08f,.014f,1};
  r.primitive(Primitive::Box,{{0,1,.36f},{15,7,.10f},0},interior);
  Material pane;pane.albedo={.18f,.27f,.34f,.22f};pane.alphaMode=AlphaMode::Blend;pane.grazingOpacity=opacity;
  r.primitive(Primitive::Box,{{0,1,0},{10,7,.015f},0},pane);
  r.end();return image();
 };
 const auto straightGlass=glazing(0,false),straightCoat=glazing(.92f,false);
 const auto angledGlass=glazing(0,true),angledCoat=glazing(.92f,true);
 check(std::abs(center(straightCoat,0)-center(straightGlass,0))<1
       &&center(angledGlass,0)>center(angledCoat,0)+14,
       "grazing opacity preserves a head-on view through a pane and reduces transmission at shallow angles");
 auto dielectric=[&](float ior,bool angled,float coating=0.f){
  const V3 target{0,1,0},eye=angled?V3{-7,1,-1.4f}:V3{0,1,-4};
  auto sky=env;sky.ambientIntensity=1;sky.skyColor={.015f,.09f,1.5f,1};sky.groundColor={.003f,.012f,.35f,1};
  r.resetHistory();r.begin({eye,normalized(target-eye),36,.08f},sky);
  Material cabin;cabin.albedo={0,0,0,1};cabin.emissive={.18f,.015f,0,1};
  r.primitive(Primitive::Box,{{0,1,.36f},{15,7,.10f},0},cabin);
  Material pane;pane.albedo={.02f,.025f,.03f,.06f};pane.alphaMode=AlphaMode::Blend;pane.glassIOR=ior;pane.glassReflectance=coating;
  r.primitive(Primitive::Box,{{0,1,0},{10,7,.015f},0},pane);
  r.end();return image();
 };
 const auto clearPane=dielectric(0,false),facing=dielectric(1.52f,false),grazing=dielectric(1.52f,true);
 const auto coatedPane=dielectric(1.52f,false,.24f);
 check(center(coatedPane,2)>center(facing,2)+13&&center(coatedPane,0)+9<center(facing,0),
       "coated glass raises normal-incidence reflection and reduces transmitted cabin light");
 std::cout<<"Thin glass reflected blue="<<center(clearPane,2)<<'/'<<center(facing,2)<<'/'<<center(grazing,2)<<'\n';
 check(center(facing,2)>center(clearPane,2)+5 && center(grazing,2)>center(facing,2)+18 &&
       center(facing,0)>center(clearPane,0)*.85,"thin glass adds off-axis reflection and retains head-on cabin transmission");
 auto compact=GraphicsSettings::minimal();r.setSettings(compact);
 const auto through=dielectric(1.52f,false),edge=dielectric(1.52f,true);
 check(center(through,0)>center(edge,0)+12 && center(edge,2)>center(through,2)+16,
       "compact renderer composites Fresnel glazing from the first frame");
 const auto linearBuffers=std::filesystem::temp_directory_path()/("jsd-additive-"+std::to_string(jsdTestProcessId()));
 auto additive=[&](bool overlay){
  r.begin(camera,env);Material red;red.emissive={.26f,0,0,1};
  r.primitive(Primitive::Box,{{0,1,1},{6,6,.1f},0},red);
  if(overlay){Material blue;blue.albedo.a=.58f;blue.emissive={0,0,.4f,1};blue.alphaMode=AlphaMode::Additive;
      r.primitive(Primitive::Box,{{0,1,0},{6,6,.1f},0},blue);}
  r.end();
  r.captureBuffers(linearBuffers);
  return jsd::loadImage(linearBuffers/"scene.ppm");
 };
 const auto background=additive(false),layered=additive(true);
 std::filesystem::remove_all(linearBuffers);
 check(std::abs(center(background,0)-center(layered,0))<2 && center(layered,2)>center(background,2)+15,
       "compact additive draw keeps the destination radiance");
 r.begin(camera,env);r.end();const auto empty=r.statistics().triangles;
 r.begin(camera,env);r.primitive(Primitive::Box,{{15,1,0},{.06f,28.f,.25f},0},{});r.end();
 check(r.statistics().triangles==empty,"a tall thin mesh beyond the side plane is culled using its actual width");
 r.beginUi({.06f,.09f,.12f,1});r.rect(512,256,256,208,{.10f,.76f,.16f,1});r.end();
 const auto ui=image();
 check(r.statistics().triangles==0 && r.statistics().postPasses==0 && r.statistics().drawCalls==1 && center(ui,1)>150,
       "UI-only frames clear and draw directly without rendering a world pass");
 std::array<unsigned char,8*4*4> atlasPixels{};
 for (unsigned i=0;i<8u*4u;++i) {
  atlasPixels[i*4+(i%8u>=4u?1u:0u)]=255;
  atlasPixels[i*4+3]=255;
 }
 const auto uiAtlas=r.createTexture(8,4,atlasPixels,false);
 r.beginUi({0,0,0,1});
 r.imageRegion(uiAtlas,456,215,368,287,{.12f,.16f,.37f,.83f});
 r.imageRegion(uiAtlas,456,215,368,287,{.63f,.16f,.88f,.83f},{1,1,1,.75f});
 r.end();
 const auto sprites=image();
 check(r.statistics().drawCalls==1&&center(sprites,0)>45&&center(sprites,0)<83&&center(sprites,1)>176,
       "atlas images use one draw and keep their subregion and blending order");
 r.destroyTexture(uiAtlas);
 r.setSettings(settings);
 auto lights=[&](bool sampled){settings.stochasticLighting=sampled;settings.directLightSamples=4;r.setSettings(settings);r.resetHistory();r.begin(camera,env);
  Material matte;matte.albedo={.5f,.4f,.3f,1};r.primitive(Primitive::Box,{{0,1,3},{4,4,1},0},matte);
  for(int j=0;j<40;j++){Light l;l.position={0,2,-1};l.radius=15;l.intensity=.22f;r.light(l);}r.end();return image();};
 auto exact=lights(false),sampled=lights(true);
 std::cout<<"Equal-light energy reference="<<center(exact,0)<<" sampled="<<center(sampled,0)<<" budget="<<r.statistics().stochasticLightSamples<<"\n";
 check(std::abs(center(exact,0)-center(sampled,0))<2&&r.statistics().stochasticLightSamples==4,"importance sampling preserves energy for equal overlapping lights");
 // The blocker is outside this narrow camera view, but intersects the light's
 // path to the visible wall. A screen-space ray cannot supply this shadow.
 settings.stochasticLighting=false;settings.shadows=Quality::High;r.setSettings(settings);
 Camera shadowCamera{{0,1,-4},{0,0,1},30,.08f};
 const auto shadowBox=r.createMesh(makeBox());
 auto spot=[&](bool shadowed,bool blocked,unsigned revision=0,float moving=0.f,unsigned fade=0,uint64_t shadowLight=0){
  r.begin(shadowCamera,env);Material wall;wall.albedo={.45f,.45f,.45f,1};wall.roughness=.85f;
  r.primitive(Primitive::Box,{{0,1,3},{6,6,1},0},wall);
  r.submit({shadowBox,{{blocked?3.f:5.f,3,.25f},{1.2f,1.2f,.8f},0},wall,0,{},true,shadowLight});
  auto movingProp=wall;movingProp.castLocalShadow=false;
  r.primitive(Primitive::Box,{{3.f+moving,3,.25f},{1.2f,1.2f,.8f},0},movingProp);
  r.primitive(Primitive::Box,{{2.f+moving,3,30.f},{1,1,1},0},wall);
  Light l;l.type=LightType::Spot;l.position={6,5,-2};l.direction=normalized(V3{0,1,2.5f}-l.position);l.radius=18;l.intensity=1200;l.falloff=LightFalloff::InverseSquare;l.innerCone=.35f;l.outerCone=.65f;l.sourceRadiusMetres=.18f;l.castShadow=shadowed;l.shadowId=fade?901:900;l.shadowRevision=revision;l.shadowBlendFrames=fade;r.light(l);r.end();return image();
 };
 auto contactOnly=spot(false,true),mapped=spot(true,true);
 std::cout<<"Offscreen blocker contact="<<center(contactOnly,0)<<" shadow="<<center(mapped,0)<<'\n';
 check(center(contactOnly,0)>80&&center(mapped,0)<center(contactOnly,0)*.4,"spotlight shadow maps block light from an offscreen occluder");
 spot(true,true);check(r.statistics().localShadowMaps==1&&r.statistics().localShadowUpdates==0,"unchanged spotlight and caster geometry reuse the cached shadow map");
 auto opened=spot(true,false);check(center(opened,0)>center(mapped,0)+50&&r.statistics().localShadowUpdates==1,"moving a caster refreshes the shadow and opens the previously occluded light path");
 auto moved=spot(true,false,0,-.14f);
 check(r.statistics().localShadowUpdates==0&&std::abs(center(moved,0)-center(opened,0))<2,
       "moving an excluded prop through a spotlight and a caster outside its range leaves the map stable");
 spot(true,false,1);check(r.statistics().localShadowUpdates==1,"explicit light revision invalidates its cached shadow map");
 auto fading=spot(true,true,0,0,6),faded=fading;
 for(int frame=0;frame<6;++frame)faded=spot(true,true,0,0,6);
 check(center(fading,0)>center(faded,0)+35&&std::abs(center(faded,0)-center(mapped,0))<2,
       "newly selected spotlight shadows fade to their full coverage while reusing the captured map");
 const auto excludedCaster=spot(true,true,0,0,0,902);
 const auto assignedCaster=spot(true,true,0,0,0,900);
 check(center(excludedCaster,0)>center(assignedCaster,0)+45&&std::abs(center(assignedCaster,0)-center(mapped,0))<2,
       "a restricted caster shadows only its selected spotlight");
 r.destroyMesh(shadowBox);
 r.setSettings(settings);bool budget=true;
 for(int frame=0;frame<3;frame++){
  r.begin(shadowCamera,env);r.primitive(Primitive::Box,{{0,1,3},{6,6,1},0});
  for(int j=0;j<8;j++){Light l;l.type=LightType::Spot;l.position={0,4,-1};l.direction={0,-.4f,1};l.radius=20;l.intensity=2;l.innerCone=.3f;l.outerCone=.7f;l.castShadow=true;l.shadowId=1000+j;r.light(l);}r.end();r.check();
  budget&=r.statistics().localShadowUpdates<=2&&r.statistics().localShadowMaps<=4;
 }
 check(budget&&r.statistics().localShadowMaps==4&&r.statistics().localShadowUpdates==0,"many shadow requests retain four maps with at most two updates per frame and settle into cache reuse");
 bool continuous=true;
 for(int frame=0;frame<6;frame++){
  r.begin(shadowCamera,env);
  r.primitive(Primitive::Box,{{float(frame)*.18f,2,1.25f},{1.4f,1.f,1.f},0});
  for(int j=0;j<4;j++){
   auto l=spotLightLumens({0,4,-1},{0,-.4f,1},150.f,20.f,.3f,.7f);
   l.castShadow=true;
   l.shadowId=1000+j;
   r.light(l);
  }
  r.end();
  continuous&=r.statistics().localShadowUpdates==2 && r.statistics().localShadowMaps==4;
 }
 check(continuous,"moving casters preserve all published static spotlight maps within the refresh budget");
 settings.shadows=Quality::Off;r.setSettings(settings);
 auto glossyEmitter=[&](float radius,V3 span=V3{}){r.begin(camera,env);Material m;m.albedo={.7f,.7f,.7f,1};m.metallic=1;m.roughness=.1f;
  r.primitive(Primitive::Box,{{0,1,3},{4,4,1},0},m);Light l;l.position={0,1,-2};l.intensity=.15f;l.radius=15;l.sourceRadiusMetres=radius;l.sourceSpan=span;l.falloff=LightFalloff::InverseSquare;r.light(l);r.end();r.validateFrame();return image();};
 auto pointEmitter=glossyEmitter(.001f),wideEmitter=glossyEmitter(.5f);
 auto highlightPixels=[](auto &i){unsigned count=0;for(size_t p=0;p<i.rgba.size();p+=4)if(i.rgba[p]>20)count++;return count;};
 std::cout<<"Emitter highlight footprint="<<highlightPixels(pointEmitter)<<'/'<<highlightPixels(wideEmitter)<<'\n';
 check(highlightPixels(wideEmitter)>highlightPixels(pointEmitter)*1.2,"finite emitter radius broadens glossy highlights instead of behaving like a point source");
 auto horizontalEmitter=glossyEmitter(.05f,{1.4f,0,0});
 auto verticalEmitter=glossyEmitter(.05f,{0,1.4f,0});
 auto horizontalHighlights=[](const jsd::Image &im){unsigned count=0;
  for(int x=0;x<im.width;++x)if(im.rgba[(size_t(im.height/2)*im.width+x)*4]>20)++count;
  return count;
 };
 std::cout<<"Linear emitter horizontal pixels="<<horizontalHighlights(horizontalEmitter)<<'/'<<horizontalHighlights(verticalEmitter)<<'\n';
 check(horizontalHighlights(horizontalEmitter)>horizontalHighlights(verticalEmitter)*1.4,
       "turning a linear emitter rotates the glossy highlight footprint");
 r.begin(camera,env);Material polished;polished.albedo={.95f,.95f,.95f,1};polished.metallic=1;polished.roughness=.06f;
 r.primitive(Primitive::Box,{{0,1,3},{4,4,1},0},polished);Light intense;intense.position={0,1,-1};intense.intensity=1000000;intense.radius=15;intense.falloff=LightFalloff::InverseSquare;r.light(intense);r.end();r.validateFrame();
 check(true,"strong emitter highlights remain finite in half-float scene and lighting buffers");
 settings.shadows=Quality::Off;settings.autoExposure=true;settings.minExposureEV=settings.maxExposureEV=1;r.setSettings(settings);
 auto exposureWall=[&](float emission){r.begin(camera,env);Material m;m.albedo={0,0,0,1};m.emissive={emission,emission,emission,1};r.primitive(Primitive::Box,{{0,1,3},{20,20,1},0},m);r.end();return image();};
 auto boundedExposure=exposureWall(.2f);settings.autoExposure=false;settings.exposureCompensation=1;r.setSettings(settings);auto fixedExposure=exposureWall(.2f);
 check(std::abs(center(boundedExposure,0)-center(fixedExposure,0))<1,"bounded logarithmic auto exposure matches an equivalent manual exposure");
 settings.autoExposure=true;settings.exposureCompensation=0;settings.minExposureEV=-4;settings.maxExposureEV=4;r.setSettings(settings);exposureWall(.04f);auto flash=exposureWall(4);
 jsd::Image adapted;for(int frame=0;frame<45;frame++)adapted=exposureWall(4);
 check(center(flash,0)>center(adapted,0)+20&&center(adapted,0)>60,"eye adaptation converges smoothly after a dark-to-bright lighting change");
 settings.autoExposure=false;settings.localExposure=0;settings.globalIllumination=GlobalIllumination::AmbientProbe;env.ambientIntensity=1;env.skyColor={.7f,.7f,.7f,1};env.groundColor={.7f,.7f,.7f,1};
 auto occlusion=[&](bool enabled,bool emissive){settings.ambientOcclusion=enabled?Quality::High:Quality::Off;r.setSettings(settings);r.begin(camera,env);
  // A black dielectric still reflects the environment. Isolate emission from that specular contribution.
  Material m;m.albedo=emissive?Color{0,0,0,1}:Color{.5f,.5f,.5f,1};m.emissive=emissive?Color{.25f,.25f,.25f,1}:Color{0,0,0,1};
  if(emissive)m.indirectSpecular=0.f;
  r.primitive(Primitive::Box,{{0,1,3},{4,4,1},0},m);Material dark;dark.albedo={.05f,.05f,.05f,1};
  for(float side:{-1.f,1.f})r.primitive(Primitive::Box,{{side*.7f,1,2.1f},{.3f,4,1.2f},0},dark);
  r.end();return image();};
 auto emitClear=occlusion(false,true),emitAO=occlusion(true,true),diffuseClear=occlusion(false,false),diffuseAO=occlusion(true,false);
 std::cout<<"AO emission="<<center(emitClear,0)<<'/'<<center(emitAO,0)<<" diffuse="<<center(diffuseClear,0)<<'/'<<center(diffuseAO,0)<<'\n';
 check(std::abs(center(emitClear,0)-center(emitAO,0))<1&&center(diffuseClear,0)>center(diffuseAO,0)+2,"ambient occlusion darkens indirect illumination while preserving emissive energy");
 // The two long occluders are uniform in Y. Keep the real horizontal
 // contact gradient, and measure only the repeatable vertical ripple.
 // Four cycles reject isolated rounding noise in the 8-bit readback.
 {
  double variance=0.;
  for(int x=diffuseAO.width/2-18;x<diffuseAO.width/2+18;++x){
   double mean=0.,squared=0.;
   for(int phase=0;phase<32;++phase){
    double level=0.;
    for(int repeat=0;repeat<4;++repeat){
     const int y=diffuseAO.height/2-64+32*repeat+phase;
     level+=.25*diffuseAO.rgba[(size_t(y)*diffuseAO.width+x)*4];
    }
    mean+=level/32.;
    squared+=level*level/32.;
   }
   variance+=squared-mean*mean;
  }
  const double ripple=std::sqrt(std::max(0.,variance/36.));
  std::cout<<"AO vertical ripple="<<ripple<<'\n';
  check(ripple<.35,"smooth panels have no visible repeating occlusion grid");
 }
 env.ambientIntensity=0;env.skyColor={0,0,0,1};env.groundColor={0,0,0,1};settings.ambientOcclusion=Quality::Off;settings.globalIllumination=GlobalIllumination::Off;
 settings.stochasticLighting=false;settings.volumetricFog=Quality::Low;settings.fogDensity=0;r.setSettings(settings);
 auto volume=[&](int mode){r.begin(camera,env);Material m;m.emissive={.05f,.05f,.05f,1};r.primitive(Primitive::Box,{{0,1,3},{4,4,1},0},m);
  if(mode){FogVolume f;f.position={0,1,mode==1?6.f:0.f};f.halfExtent={2,2,1};f.density=.7f;f.emission={1,.02f,.005f,1};r.fogVolume(f);}r.end();return image();};
 auto clear=volume(0),behind=volume(1),front=volume(2);
 check(std::abs(center(clear,0)-center(behind,0))<1,"opaque depth blocks volumetric emission behind a surface");
 check(center(front,0)>center(clear,0)+20&&r.statistics().fogVolumes==1,"bounded emissive volumetrics scatter in front of scene geometry");
 r.begin(camera,env);
 Material back;back.emissive={.05f,.05f,.05f,1};
 r.primitive(Primitive::Box,{{0,1,38},{18,18,1},0},back);
 FogVolume small;small.position={0,1,6.2f};small.halfExtent={1.f,1.f,.14f};
 small.density=2.f;small.emission={1,.02f,.005f,1};r.fogVolume(small);
 r.end();
 check(center(image(),0)>center(clear,0)+25,"volumetric integration retains shallow volumes between coarse step centers");
 check(r.statistics().shadowCascades==0,"an unlit sun skips cascades while local shadows remain available");
 auto sunlit=env;sunlit.sunIntensity=1.f;
 settings.volumetricFog=Quality::Off;settings.shadows=Quality::Medium;r.setSettings(settings);r.begin(camera,sunlit);r.primitive(Primitive::Box,{{0,1,3},{2,2,1},0});r.end();r.check();
 check(r.statistics().shadowCascades==4,"sun shadows use four stabilized atlas cascades");
 settings.shadows=Quality::Low;r.setSettings(settings);r.begin(camera,sunlit);
 r.primitive(Primitive::Box,{{0,1,3},{2,2,1},0});r.end();r.check();
 check(r.statistics().shadowCascades==2,"low-tier sun shadows use a near and far cascade");
 {
  const auto previous=settings;
  settings=GraphicsSettings::legacy();settings.viewDistance=135.f;
  const Camera avenue{{0,3.1f,-4},{0,-.205f,1},47,.08f};
  Environment daylight=env;daylight.sunDirection=normalized({.63f,.78f,.19f});
  daylight.sunIntensity=2.6f;daylight.sunColor={1,1,1,1};daylight.shadowDistance=87.f;
  daylight.sunAngularRadius=.017f;
  for(auto quality:{Quality::High,Quality::Ultra}) {
   settings.shadows=quality;r.setSettings(settings);
   r.begin(avenue,daylight);
   Material asphalt;asphalt.albedo={.46f,.46f,.46f,1};asphalt.castShadow=false;
   r.primitive(Primitive::Box,{{0,-.125f,50},{22,.25f,118},0},asphalt);
   r.primitive(Primitive::Box,{{1.55f,1.67f,43},{.56f,3.34f,107},0},asphalt);
   r.end();const auto open=image();
   r.begin(avenue,daylight);
   r.primitive(Primitive::Box,{{0,-.125f,50},{22,.25f,118},0},asphalt);
   asphalt.castShadow=true;
   r.primitive(Primitive::Box,{{1.55f,1.67f,43},{.56f,3.34f,107},0},asphalt);
   r.end();const auto shaded=image();
   const auto view=lookAt(avenue.position,avenue.position+avenue.direction);
   const auto vp=perspective(avenue.fovDegrees*pi/180.f,float(open.width)/open.height,avenue.nearPlane,135.f)*view;
   const auto pixel=[&](const jsd::Image& shot,float metres,float side) {
    const auto screen=transformPoint(vp,{side,.003f,metres});
    const auto x=std::clamp(int((screen.x*.5f+.5f)*shot.width),0,shot.width-1);
    const auto y=std::clamp(int((.5f-screen.y*.5f)*shot.height),0,shot.height-1);
    return int(shot.rgba[(std::size_t(y)*shot.width+x)*4]);
   };
   const float depthAtZero=-transformPoint(view,{}).z;
   for (float split:{.10f,.25f,.52f}) {
    const float z=(87.f*split-depthAtZero)/-view.m[10];
    const int before=pixel(shaded,z-.85f,.16f),after=pixel(shaded,z+.85f,.16f);
    check(std::abs(before-after)<24 && before+31<pixel(open,z-.85f,.16f) && after+31<pixel(open,z+.85f,.16f),
        "high-tier sun shadow crosses cascade boundaries without a lighter band");
   }
  }
  settings=previous;
 }
 settings.shadows=Quality::Off;r.setSettings(settings);
 {
  const auto restore=settings;
  settings.globalIllumination=GlobalIllumination::AmbientProbe;
  settings.exposureCompensation=0;
  r.setSettings(settings);
  Environment authored=env;
  authored.skyColor={.055f,.10f,.39f,1};
  authored.groundColor=authored.skyColor;
  authored.ambientIntensity=1;
  std::array<float,16*8*3> red{};
  for (std::size_t i=0;i<red.size();i+=3) {
   red[i]=1.3f;red[i+1]=.06f;red[i+2]=.025f;
  }
  authored.image=r.createEnvironment(16,8,red);
  const auto skyFrame=[&](float light,float backdrop,bool geometry) {
   authored.imageLightingWeight=light;
   authored.imageBackgroundWeight=backdrop;
   r.begin(camera,authored);
   if (geometry) {
    Material diffuse;diffuse.albedo={.55f,.55f,.55f,1};diffuse.roughness=.95f;
    r.primitive(Primitive::Box,{{0,1,3},{4,4,1},0},diffuse);
   }
   r.end();return image();
  };
  const auto procedural=skyFrame(1,0,false),photo=skyFrame(0,1,false);
  const auto ambient=skyFrame(0,1,true),imageLit=skyFrame(1,0,true);
  check(center(photo,0)>center(procedural,0)+40&&center(imageLit,0)>center(ambient,0)+25,
      "photographic backdrop and image-based ambient lighting can be weighted independently");
  r.destroyEnvironment(authored.image);
  authored.image={};
  authored.aerial={.04f,1.f,9.f,{.88f,.91f,1,1}};
  const auto hazeFrame=[&](float height,float distance,float extinction) {
   authored.aerial.extinctionPerMetre=extinction;
   auto elevated=camera;elevated.position.y=height;
   r.begin(elevated,authored);
   Material marker;marker.albedo={0,0,0,1};marker.emissive={.65f,.65f,.65f,1};
   r.primitive(Primitive::Box,{{0,height,distance},{15,15,.3f},0},marker);
   r.end();return image();
  };
  const auto distantClear=hazeFrame(1,46,0),distantHaze=hazeFrame(1,46,.04f);
  const auto nearbyHaze=hazeFrame(1,3,.04f),highHaze=hazeFrame(30,46,.04f);
  check(center(distantClear,0)>center(distantHaze,0)+40&&
        center(nearbyHaze,0)>center(distantHaze,0)+25&&center(highHaze,0)>center(distantHaze,0)+25,
      "analytic aerial perspective attenuates distant geometry and falls off with height");
  settings=restore;
  r.setSettings(settings);
 }
 auto dense=r.createLodMesh(makeSphere(96,48),1.5f);
 auto detail=[&](float z){r.begin({{0,0,z},{0,0,1},60,.08f},env);r.submit({dense,{},Material{},0,{}});r.end();r.check();return r.statistics();};
 auto near=detail(-1.2f),far=detail(-60);
 check(far.lodInstances>0&&far.lodTrianglesSaved>0&&far.triangles<near.triangles,"screen-space mesh error selects less geometry for distant scenery");r.destroyMesh(dense);
 auto pebble=r.createMesh(makeBox());ProceduralScatter scatter;scatter.id=341;scatter.mesh=pebble;scatter.center={0,0,2};scatter.halfExtent={3,0,3};scatter.count=400;scatter.seed=17;scatter.minScale=.1f;scatter.maxScale=.3f;scatter.heightOffset=.5f;scatter.height=[](float,float){return 0.f;};scatter.material.emissive={1,.4f,.02f,1};
 auto scatterFrame=[&](bool excluded){r.begin({{0,5,-4},normalized(V3{0,-4,6}),60,.08f},env);
  if(excluded)scatter.exclusions[0]={{-10,-10,-10},{10,10,10}};else scatter.exclusions={};r.scatter(scatter);r.end();return image();};
 auto first=scatterFrame(false),again=scatterFrame(false),excluded=scatterFrame(true);
 check(first.rgba==again.rgba&&first.rgba!=excluded.rgba&&r.statistics().proceduralInstances==400,"GPU scatter is deterministic and respects authored exclusion regions");r.destroyMesh(pebble);
 auto streamed=r.stageMesh(makeBox());
 const std::vector<unsigned char> texels(128*128*4,255);
 auto mip=r.stageTexture(128,128,texels);
 check(r.textureDimensions(mip)==std::pair{32,32},"streamed textures initially allocate a complete coarse mip tail");
 auto atlas=r.stageTexture(128,128,texels,true,true,96);
 check(r.textureDimensions(atlas)==std::pair{64,64},"an atlas can retain a larger coarse mip while finer detail streams");
 r.begin(camera,env);
 check(!r.requestMesh(streamed,4.f),"staged meshes become resident during the upload phase");
 r.requestTexture(mip,128);
 r.end();r.check();
 check(r.textureDimensions(mip)==std::pair{128,128} && r.statistics().mipUploadBytes>0 &&
       r.statistics().streamedMeshes==1,"mesh and mip requests upload against their frame budgets");
 r.begin(camera,env);
 check(r.requestMesh(streamed,4.f),"resident mesh keeps its original handle");
 Material finish;finish.albedoTexture=mip;
 r.submit({streamed,{{0,1,2},{2,2,2},0},finish,0,{}});
 r.end();r.validateFrame();
 auto channels=texels;
 for (std::size_t i=3;i<channels.size();i+=4) channels[i]=0;
 auto retention=r.stageTexture(128,128,channels,false,false);
 auto wet=finish;
 wet.albedoTexture={};
 wet.ormTexture=retention;
 wet.wetness=1.f;
 const auto maps=std::filesystem::temp_directory_path()/("jsd-wetness-"+std::to_string(jsdTestProcessId()));
 const auto coated=[&](float variation,int edge,float detailScale) {
  r.begin(camera,env);
  r.requestTexture(retention,edge,3.f);
  wet.wetnessVariation=variation;wet.detail={detailScale,.32f,.48f,.32f};
  r.primitive(Primitive::Box,{{0,1,3},{4,4,1},0},wet);
  r.end();r.check();r.validateFrame();r.captureBuffers(maps);
  return jsd::loadImage(maps/"material.ppm");
 };
 auto coarseDry=coated(1.f,32,0.f),finestDry=coated(1.f,128,0.f);
 auto unmasked=coated(0.f,128,0.f),detailed=coated(1.f,128,3.f);
 check(r.textureDimensions(retention)==std::pair{128,128} && finestDry.rgba==coarseDry.rgba &&
       center(finestDry,0)>center(unmasked,0)+32,"packed mip streaming preserves linear water retention through all mip levels");
 check(detailed.rgba!=finestDry.rgba,"metre-scale detail affects material roughness over the authored map");
 std::filesystem::remove_all(maps);
 r.destroyTexture(retention);
 {
  const std::vector<unsigned char> large(512u*512u*4u,255);
  auto fine=r.stageTexture(512,512,large,false,false);
  bool bounded=true,partial=false;
  for (int frame=0;frame<5;++frame) {
   r.begin(camera,env);r.requestTexture(fine,512);r.end();r.check();
   bounded&=r.statistics().mipUploadBytes<=512u*1024u;
   partial|=r.textureDimensions(fine).first<512;
  }
  check(bounded && partial && r.textureDimensions(fine)==std::pair{512,512},
        "large uncompressed mips stay hidden until completely uploaded within the per-frame budget");
  r.destroyTexture(fine);
 }
 r.destroyTexture(atlas);
 r.destroyMesh(streamed);
 r.destroyTexture(mip);
 r.setSettings(initial);r.resetHistory();std::filesystem::remove(path);
}

template<class Check>void lightingUnitTests(Check check){
 using namespace rf::gfx;auto warm=lightColorTemperature(3000),cool=lightColorTemperature(9000);
 auto luma=[](auto c){return .2126f*c.r+.7152f*c.g+.0722f*c.b;};
 check(warm.r>warm.b&&cool.b>cool.r&&std::abs(luma(warm)-1)<.00001f&&std::abs(luma(cool)-1)<.00001f,"Planckian light colors preserve luminance across warm and cool temperatures");
 bool valid=true;for(float t:{1000.f,2000.f,6500.f,15000.f,25000.f}){auto c=lightColorTemperature(t);valid&=std::isfinite(c.r+c.g+c.b)&&c.r>=0&&c.g>=0&&c.b>=0;}
 check(valid,"temperature colors remain finite and nonnegative across their supported range");
 bool rejected=false;try{lightColorTemperature(999);}catch(const std::invalid_argument&){rejected=true;}check(rejected,"invalid light temperatures are rejected");
 auto settings=GraphicsSettings::high();settings.minExposureEV=3;settings.maxExposureEV=-2;settings.localExposure=2;
 auto effective=resolveSettings(settings,{}).effective;
 check(effective.minExposureEV==-2&&effective.maxExposureEV==3&&effective.localExposure==1,"exposure controls normalize reversed bounds and excessive local strength");
}
template<class Check>void strandTests(Check check){
 using namespace jsd;std::vector<V3> rest;for(int j=0;j<13;j++)rest.push_back({j*.15f,1.5f,0});
 StrandChain strand;strand.reset(rest);PhysicsWorld world({0,0,0},1);BodySettings floor;floor.motion=MotionType::Static;floor.position={0,-.5f,0};floor.halfExtent={10,.5f,10};world.box(floor);
 for(int j=0;j<360;j++)strand.advance(1.f/120,{0,1.5f,0},{.2f,-9.80665f,0},3,&world,{},.01f);
 float error=0,lowest=10;auto points=strand.points();for(size_t j=1;j<points.size();j++){error=std::max(error,std::abs(rf::distance(points[j],points[j-1])-.15f));lowest=std::min(lowest,points[j].y);}
 check(rf::distance(points[0],{0,1.5f,0})<1e-5f&&error<.025f,"strand dynamics preserve the pinned root and segment lengths");
 check(lowest>=-.005f&&lowest<.2f,"strand points respond to actual scene collision surfaces");
 auto mesh=strandRibbon(points,{0,2,-3},.01f);bool finite=true;for(auto &v:mesh)finite&=std::isfinite(v.p.x+v.p.y+v.p.z)&&rf::length(v.n)>.9f;
 check(finite&&mesh.size()==(points.size()-1)*6,"hair-compatible guide chains render as finite tapered ribbons");
}
