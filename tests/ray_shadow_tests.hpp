#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void rayShadowGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    if (renderer.capabilities().maxFragmentTextureUnits<19) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-ray-shadow-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const auto luma=[](const jsd::Image& image,int x,int y) {
        const auto* p=&image.rgba[(std::size_t(y)*image.width+x)*4];
        return int(p[0])*3/10+int(p[1])*6/10+int(p[2])/10;
    };
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.sharpening=0.f;
    settings.viewDistance=80.f;
    Environment env;
    env.sunIntensity=3.f;
    env.sunDirection=normalized(V3{-.55f,.6f,-.3f});
    env.ambientIntensity=.06f;
    env.fogDensity=0.f;
    env.useReflectionGeometry=true;
    const Camera camera{{0,7,-12},normalized(V3{0,-.5f,1}),60,.1f};
    // The occluder is only a reflection proxy: there is no mesh for the shadow map to render.
    const ReflectionBox tower{{0,2.5f,2},{1,2.5f,1},0.f,{.5f,.5f,.5f,1},0.f};
    const auto frame=[&](bool receive=true) {
        renderer.begin(camera,env);
        Material floor{{.55f,.5f,.45f,1}};
        floor.receiveShadow=receive;
        renderer.primitive(Primitive::Box,{{0,-.5f,4},{24,1,24},0},floor);
        renderer.end();
        return capture();
    };
    // The tower stands left of centre; the sun is low behind it, so its shadow falls on the far floor.
    const auto shadowMean=[&](const jsd::Image& image) {
        double sum=0;
        const int x0=image.width*37/100,x1=image.width*51/100,y0=image.height*44/100,y1=image.height*51/100;
        for (int y=y0;y<y1;++y)
            for (int x=x0;x<x1;++x)
                sum+=luma(image,x,y);
        return sum/double((x1-x0)*(y1-y0));
    };

    renderer.setReflectionGeometry({});
    settings.worldRayShadows=false;
    renderer.setSettings(settings);
    const auto plain=frame();
    check(!renderer.statistics().rayTracedShadows,"ray-traced shadows are off unless requested");
    renderer.setReflectionGeometry(std::span<const ReflectionBox>(&tower,1));
    settings.worldRayShadows=true;
    renderer.setSettings(settings);
    const auto traced=frame();
    check(renderer.statistics().rayTracedShadows,"the sun is traced against the proxy hierarchy");
    int widest=0;
    for (int y=0;y<plain.height;++y)
        for (int x=0;x<plain.width;++x)
            widest=std::max(widest,std::abs(luma(plain,x,y)-luma(traced,x,y)));
    check(widest>40,"a proxy-only occluder darkens the floor behind it");
    check(shadowMean(traced)<shadowMean(plain)*.8,"the traced shadow lands where the occluder blocks the sun");

    // Surfaces that face away from the occluder keep their shading: the far corner is unchanged.
    check(std::abs(luma(plain,20,plain.height-20)-luma(traced,20,plain.height-20))<=3,
          "unshadowed floor matches the shadow-map-free render");

    check(std::abs(shadowMean(frame(false))-shadowMean(plain))<=1.,
          "receivers that opt out of shadows are unchanged by proxy rays");
    settings.shadows=Quality::High;
    env.shadowDistance=64.f;
    settings.worldRayShadows=false;
    renderer.setSettings(settings);
    const auto mapped=frame();
    settings.worldRayShadows=true;
    renderer.setSettings(settings);
    const auto both=frame();
    check(both.rgba==mapped.rgba,"proxy shadow visibility leaves the mapped cascade interiors unchanged");

    env.sunIntensity=0.f;
    const auto dark=frame();
    check(!renderer.statistics().rayTracedShadows && dark.width==plain.width,
          "tracing is skipped when the sun is off");
    env.sunIntensity=3.f;
    renderer.setReflectionGeometry({});
    check(!(frame(),renderer.statistics().rayTracedShadows),"tracing stops when the proxy geometry is removed");

    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
