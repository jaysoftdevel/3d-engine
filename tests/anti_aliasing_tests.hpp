#pragma once

#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void antiAliasingGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-anti-aliasing-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const auto middle=[](const jsd::Image& image) {
        return image.rgba[(std::size_t(image.height/2)*image.width+image.width/2)*4];
    };
    auto settings=GraphicsSettings::legacy();
    settings.antiAliasing=AntiAliasing::Off;
    settings.sharpening=0.f;
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.viewDistance=64.f;
    renderer.setSettings(settings);
    Camera camera{{0,1,-4},{0,0,1},55,.08f};
    Environment env;
    env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
    env.skyColor=env.groundColor={0,0,0,1};
    Material white;
    white.emissive={5,5,5,1};
    auto thin=renderer.createMesh(makeBox());
    const auto drawBar=[&](float horizontal) {
        renderer.begin(camera,env);
        Transform bar{{horizontal,1,0},{.018f,2.2f,.02f},0.f};
        bar.roll=.44f;
        renderer.submit({thin,bar,white,21});
        renderer.end();
    };
    const auto partial=[](const jsd::Image& image) {
        unsigned count=0;
        for (std::size_t i=0;i<image.rgba.size();i+=4)
            count+=unsigned(image.rgba[i]>28 && image.rgba[i]<215);
        return count;
    };
    drawBar(0.f);
    const unsigned hardEdges=partial(capture());
    settings.antiAliasing=AntiAliasing::TAA;
    settings.temporalWeight=.88f;
    renderer.setSettings(settings);
    for (int i=0;i<19;++i) drawBar(0.f);
    const auto resolved=capture();
    const auto center=(std::size_t(resolved.height/2)*resolved.width+resolved.width/2)*4;
    const auto peak=std::max({resolved.rgba[center-4],resolved.rgba[center],resolved.rgba[center+4]});
    check(partial(resolved)>hardEdges+130 && peak>180,
        "temporal reconstruction resolves partial coverage on a thin diagonal without erasing the centre");
    drawBar(1.1f);
    check(middle(capture())<8,"temporal history releases a newly exposed surface on the first frame");
    renderer.destroyMesh(thin);

    settings.antiAliasing=AntiAliasing::Off;
    renderer.setSettings(settings);
    camera.farPlane=650.f;
    ParticleSprite lamp;
    lamp.position={0,1,521};
    lamp.color={4.f,3.1f,2.2f,1};
    lamp.size=.22f;
    lamp.style=ParticleStyle::Light;
    const auto drawLamp=[&](bool blocked,bool enabled=true) {
        renderer.begin(camera,env);
        if (blocked) renderer.primitive(Primitive::Box,{{0,1,1},{3,3,.14f},0});
        if (enabled) renderer.particles(std::span(&lamp,1));
        renderer.end();
        return middle(capture());
    };
    check(drawLamp(false)>125 && renderer.statistics().lightSprites==1 &&
        renderer.statistics().farthestLightSpriteMetres>524.f && renderer.statistics().localLights==0,
        "a light source is visible at 525 metres beyond the geometry range without an analytic light");
    const int wall=drawLamp(true,false),behindWall=drawLamp(true);
    check(std::abs(behindWall-wall)<=1,"the distant light sprite respects occlusion by scene geometry");
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
