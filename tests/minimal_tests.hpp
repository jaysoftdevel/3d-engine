#pragma once
#include <string>
#include <jsd/engine.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include "process_id.hpp"
template<class Check>
void compactSurfaceDepthTests(Check check,rf::gfx::Renderer& renderer) {
    using namespace rf::gfx;
    const auto original=renderer.settings().requested;
    renderer.setSettings(GraphicsSettings::minimal());
    Environment environment;
    environment.ambientIntensity=environment.sunIntensity=environment.fogDensity=0.f;
    environment.skyColor=environment.groundColor={0,0,0,1};
    const auto render=[&](AlphaMode mode,float opacity) {
        renderer.begin({{0,0,0},{0,0,1},56.f,.08f},environment);
        Material backdrop,front;
        // Keep the sentinels below the display gamut shoulder. Bright
        // monochromatic HDR highlights are intentionally desaturated.
        backdrop.emissive={.68f,0,0,1};
        front.emissive={0,.68f,0,1};
        front.alphaMode=mode;
        front.albedo.a=opacity;
        renderer.primitive(Primitive::Box,{{0,0,6},{7,7,.2f}},backdrop);
        renderer.primitive(Primitive::Box,{{0,0,3},{3,3,.2f}},front);
        renderer.end();
        renderer.check();
        const auto frame=renderer.captureRgba();
        const auto center=(std::size_t(frame.height/2)*frame.width+frame.width/2)*4;
        return std::array{int(frame.rgba[center]),int(frame.rgba[center+1])};
    };
    const auto holes=render(AlphaMode::Mask,0.f);
    const auto leaves=render(AlphaMode::Mask,1.f);
    const auto glass=render(AlphaMode::Blend,.45f);
    const auto solid=render(AlphaMode::Opaque,0.f);
    check(holes[0]>180 && holes[0]-holes[1]>120 && leaves[1]>180 && leaves[1]-leaves[0]>120 &&
        glass[0]>leaves[0]+45 && glass[0]<holes[0]-25 && glass[1]>holes[1]+60 &&
        std::abs(solid[0]-leaves[0])<=4 && std::abs(solid[1]-leaves[1])<=4,
        "compact opaque depth leaves cutouts open and preserves blended glass coverage");
    renderer.setSettings(original);
}
template<class Check>void minimalSettingsTests(Check check){using namespace rf::gfx;auto s=GraphicsSettings::minimal();check(s.viewDistance==320&&s.textureQuality==TextureQuality::Lowest&&s.renderScale==1,"minimal extends visibility fourfold with native output and lowest textures");check(textureEdgeLimit(TextureQuality::Lowest)==256&&textureEdgeLimit(TextureQuality::Low)==512&&int(TextureQuality::Ultra)==3,"lowest texture budget preserves existing quality IDs and limits");Capabilities c;c.maxTextureSize=256;auto r=resolveSettings(GraphicsSettings::high(),c);check(r.effective.textureQuality==TextureQuality::Lowest,"small texture capability selects actual lowest supported tier");std::string error;auto p=std::filesystem::temp_directory_path()/("jsd-minimal-settings-"+std::to_string(jsdTestProcessId()));check(saveSettings(p,s,error),"lowest texture settings save");auto restored=GraphicsSettings::high();check(loadSettings(p,restored,error)&&restored==s,"lowest texture settings roundtrip");std::filesystem::remove(p);}
template<class Check>
void minimalLightFalloffTest(Check check,rf::gfx::Renderer& renderer) {
    using namespace rf;
    using namespace rf::gfx;
    Environment environment;
    environment.ambientIntensity=0.f;
    environment.sunIntensity=0.f;
    environment.skyColor={0,0,0,1};
    environment.groundColor=environment.skyColor;
    environment.fogDensity=0.f;
    const Camera camera{{0,1,-4},{0,0,1},60.f,.08f};
    renderer.begin(camera,environment);
    Material surface;
    surface.albedo={.48f,.48f,.48f,1.f};
    surface.roughness=.85f;
    renderer.primitive(Primitive::Box,{{0,1,3},{9,7,1},0.f},surface);
    renderer.light(pointLightLumens({0,1,1.5f},2400.f,2.2f,{1.f,.85f,.7f,1.f}));
    renderer.end();
    const auto frame=renderer.captureRgba();
    const auto view=lookAt(camera.position,camera.position+camera.direction);
    const auto projection=perspective(camera.fovDegrees*pi/180.f,float(frame.width)/float(frame.height),
        camera.nearPlane,renderer.settings().effective.viewDistance);
    const auto sample=[&](float x) {
        const auto clip=transformPoint(projection*view,{x,1,2.5f});
        const int u=std::clamp(int((clip.x*.5f+.5f)*float(frame.width)),0,frame.width-1);
        return int(frame.rgba[(std::size_t(frame.height/2)*frame.width+u)*4]);
    };
    const float cutoff=std::sqrt(2.2f*2.2f-1.f);
    const int center=sample(0.f),edge=sample(cutoff*.976f),outside=sample(cutoff*1.05f);
    check(center>140 && edge<center*2/3 && outside<5,
        "photometric lights fade smoothly towards their radius in the minimal pipeline");
}
template<class Check>void minimalGraphicsTests(Check check,rf::gfx::Renderer&r){using namespace rf;using namespace rf::gfx;auto initial=r.settings().requested;auto highBefore=initial;highBefore.textureQuality=TextureQuality::High;r.setSettings(highBefore);std::vector<unsigned char>ormPixels(4*4*4,255);for(unsigned n=0;n<16;n++){ormPixels[n*4+1]=180;ormPixels[n*4+2]=0;}auto orm=r.createTexture(4,4,ormPixels,false);auto s=GraphicsSettings::minimal();r.setSettings(s);minimalLightFalloffTest(check,r);std::vector<unsigned char>pixels(1024*512*4,160);auto tex=r.createTexture(1024,512,pixels);check(r.textureDimensions(tex)==std::pair{256,128},"lowest resizes real GPU textures to 256 px edge");auto frame=[&](bool terrain=false){r.begin({{0,3,0},{0,0,1},60,.08f});Material m;m.emissive={2,.2f,.05f,1};m.albedoTexture=tex;m.ormTexture=orm;m.metallic=1;r.primitive(Primitive::Box,{{0,3,250},{30,30,30},0},m);if(terrain){Terrain t;t.height=[](float x,float z){return std::sin(x*.02f)*std::cos(z*.02f);};r.terrain(t);}r.end();r.check();r.validateFrame();};frame();check(r.statistics().lightweightRendering&&r.statistics().sceneColorAttachments==1,"minimal uses compact forward rendering without deferred attachments");check(r.statistics().triangles>=12,"minimal renders distant object beyond old 80 m cutoff");auto minimalPasses=r.statistics().postPasses;s.ambientOcclusion=Quality::Low;r.setSettings(s);frame();check(!r.statistics().lightweightRendering&&r.statistics().sceneColorAttachments==5&&r.statistics().postPasses>minimalPasses,"enabling effects restores full buffers and rendering pipeline");auto fullDump=std::filesystem::temp_directory_path()/("jsd-minimal-orm-"+std::to_string(jsdTestProcessId()));r.captureBuffers(fullDump);auto material=jsd::loadImage(fullDump/"material.ppm");auto center=(size_t(material.height/2)*material.width+material.width/2)*4;check(material.rgba[center+1]==0&&material.rgba[center]>100,"lowest preserves averaged material parameters when switching from small full-quality ORM maps");std::filesystem::remove_all(fullDump);s=GraphicsSettings::minimal();r.setSettings(s);frame(true);check(r.statistics().lightweightRendering&&r.statistics().triangles<40000&&r.statistics().visibleTerrainTiles>0,"long distance minimal terrain stays within coarse geometry budget");auto p=std::filesystem::temp_directory_path()/("jsd-minimal-buffers-"+std::to_string(jsdTestProcessId()));r.captureBuffers(p);std::ifstream f(p/"pipeline.txt");std::string label;std::getline(f,label);check(label.find("lightweight forward")!=std::string::npos&&std::filesystem::exists(p/"normal.ppm"),"compact diagnostics explicitly label neutral deferred placeholders");r.check();std::filesystem::remove_all(p);r.begin({{0,3,0},{0,0,1},60,.08f});r.image(tex,0,0,100,100);r.end();r.check();r.validateFrame();check(r.textureDimensions(tex)==std::pair{1024,512},"screen images retain readable source detail on minimal");auto high=GraphicsSettings::high();r.setSettings(high);frame();check(!r.statistics().lightweightRendering&&r.statistics().sceneColorAttachments==6,"high with stochastic lighting restores the sixth graphics attachment");r.destroyTexture(tex);r.destroyTexture(orm);r.setSettings(initial);}

template<class Check>
void compactLightingTests(Check check, rf::gfx::Renderer& renderer) {
    using namespace rf;
    using namespace rf::gfx;
    const auto original=renderer.settings().requested;
    auto settings=GraphicsSettings::minimal();
    settings.renderScale=.65f;
    settings.upscaler=Upscaler::Spatial;
    renderer.setSettings(settings);
    Environment night;
    night.ambientIntensity=night.sunIntensity=night.fogDensity=0.f;
    night.groundColor=night.skyColor={0,0,0,1};
    const auto frame=[&](bool clustered) {
        renderer.begin({{0,1,-4},{0,0,1},60.f,.08f},night);
        Material receiver;
        receiver.albedo={.45f,.45f,.45f,1};
        // Front face exactly at the 8 m depth boundary.
        renderer.primitive(Primitive::Box,{{0,1,4.5f},{8,6,1}},receiver);
        renderer.light(pointLightLumens({0,1,3},1600.f,2.4f,{1.f,.7f,.5f,1}));
        if (clustered) for (int i=0;i<32;++i)
            renderer.light(pointLightLumens({0,1,60},2200.f,1.f,{.2f,.5f,1.f,1}));
        renderer.end();
        renderer.check();
        return renderer.captureRgba();
    };
    const auto single=frame(false);
    const auto many=frame(true);
    const auto& stats=renderer.statistics();
    check(stats.lightweightRendering && stats.lightClusterDepthSlices>1u && !stats.lightTileOverflows &&
          stats.spatialUpscaling && stats.renderWidth<many.width && stats.renderHeight<many.height,
          "compact spatial rendering uses a depth grid and full-size output");
    const auto middle=(std::size_t(many.height/2)*many.width+many.width/2)*4u;
    check(many.rgba[middle]>100 && single.rgba==many.rgba,
          "depth clustering preserves light across a slice boundary with 32 background emitters");

    const auto pavement=[&](float wetness) {
        renderer.begin({{0,1.3f,-3},{0,-.17f,1},60.f,.08f},night);
        Material m;
        m.albedo={.10f,.11f,.12f,1};
        m.roughness=.81f;
        m.surfaceWaterFilm=true;
        m.wetness=wetness;
        renderer.primitive(Primitive::Box,{{0,-.15f,6},{25,.3f,24}},m);
        renderer.light(pointLightLumens({0,2.6f,6},820.f,16.f,{1.f,.7f,.5f,1}));
        renderer.end();
        renderer.check();
        return renderer.captureRgba();
    };
    const auto dry=pavement(0.f);
    const auto wet=pavement(.84f);
    const auto repeated=pavement(.84f);
    std::size_t dimmer=0,brighter=0;
    for (std::size_t i=0;i<dry.rgba.size();i+=4u) {
        const int difference=int(wet.rgba[i])-int(dry.rgba[i]);
        dimmer+=difference < -2;
        brighter+=difference > 4;
    }
    check(brighter>16u && dimmer>16u && wet.rgba==repeated.rgba,
          "parked wet pavement has stable direct highlights and darker absorbing patches");
    renderer.setSettings(original);
}
