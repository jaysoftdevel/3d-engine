#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void worldIlluminationGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto& caps=renderer.capabilities();
    if (!caps.volumeTargets || caps.maxFragmentTextureUnits<18) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-world-gi-"+std::to_string(jsdTestProcessId())+".ppm");
    auto settings=GraphicsSettings::legacy();
    settings.globalIllumination=GlobalIllumination::Hybrid;
    settings.illuminationQuality=Quality::High;
    settings.reflections=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.shadows=Quality::Off;
    settings.autoExposure=false;
    settings.bloom=Quality::Off;
    settings.localExposure=0.f;
    settings.viewDistance=80.f;
    Environment env;
    env.sunIntensity=0.f;
    env.ambientIntensity=0.f;
    env.skyColor={0,0,0,1};
    env.groundColor={0,0,0,1};
    env.fogDensity=0.f;
    // The only light is a red emissive wall. One view sees it; the other looks straight down at floor four metres
    // away with the wall outside the picture.
    const Camera facing{{0,1.5f,-2},{0,0,1},60,.1f};
    const Camera downward{{0,4,1.5f},normalized(V3{0,-1,.12f}),60,.1f};
    const auto frame=[&](const Camera& camera) {
        renderer.begin(camera,env);
        Material floor;
        floor.albedo={.8f,.8f,.8f,1};
        floor.roughness=1.f;
        renderer.primitive(Primitive::Box,{{0,-.1f,0},{40,.2f,40},0},floor);
        Material wall;
        wall.albedo={0,0,0,1};
        wall.emissive={6,.2f,.1f,1};
        renderer.primitive(Primitive::Box,{{0,2,6},{12,4,.3f},0},wall);
        renderer.end();
        renderer.check();
    };
    struct Level { double r=0,g=0,b=0; };
    const auto centre=[&] {
        renderer.screenshot(screenshot);
        const auto image=jsd::loadImage(screenshot);
        Level level;
        int count=0;
        for (int y=image.height/2-20;y<image.height/2+20;++y)
            for (int x=image.width/2-30;x<image.width/2+30;++x) {
                const auto* p=&image.rgba[(std::size_t(y)*image.width+x)*4];
                level.r+=p[0];
                level.g+=p[1];
                level.b+=p[2];
                ++count;
            }
        level.r/=count;
        level.g/=count;
        level.b/=count;
        return level;
    };
    const auto look=[&](bool world,int framesFacing,int framesAway) {
        settings.worldIllumination=world;
        renderer.setSettings(settings);
        renderer.resetHistory();
        for (int i=0;i<framesFacing;++i) frame(facing);
        for (int i=0;i<framesAway;++i) frame(downward);
        return centre();
    };

    env.deltaSeconds=1.f/60.f;
    const auto without=look(false,30,10);
    check(!renderer.statistics().worldIllumination && without.r<3.,
          "without the volume the floor beside an off-screen emitter stays dark");
    const auto with=look(true,30,10);
    check(renderer.statistics().worldIllumination,"the indirect gather reports that it marched the volume");
    check(with.r>=60. && with.r>with.g*3. && with.r>with.b*3.,
          "light from a wall that left the view still tints the floor red");
    const auto settled=look(true,150,10);
    check(settled.r>with.r*.9 && settled.r<with.r*1.1,"feeding the volume with its own output settles instead of growing");
    const auto lingering=look(true,30,100);
    check(lingering.r>with.r*.6,"remembered light persists for a while after its source leaves the view");
    env.deltaSeconds=.25f;
    const auto faded=look(true,30,100);
    check(faded.r<with.r*.25,"remembered light fades once enough time has passed");
    env.deltaSeconds=1.f/60.f;
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
