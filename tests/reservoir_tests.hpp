#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void reservoirGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    if (renderer.capabilities().maxFragmentTextureUnits<18) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-restir-"+std::to_string(jsdTestProcessId())+".ppm");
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
    settings.viewDistance=64.f;
    Environment room;
    room.sunIntensity=0.f;
    room.ambientIntensity=.02f;
    room.fogDensity=0.f;
    room.skyColor=room.groundColor={0,0,0,1};
    const auto frame=[&](int lights,float intensity,bool last,bool reverse=false) {
        renderer.begin({{0,4.5f,-6},normalized(V3{0,-.62f,1}),55,.08f},room);
        renderer.primitive(Primitive::Box,{{0,-.1f,3},{14,.2f,14},0},{{.6f,.55f,.5f,1},{},.7f});
        const int columns=std::max(8,int(std::ceil(std::sqrt(double(lights)*1.6))));
        for (int step=0;step<lights;++step) {
            const int i=reverse?lights-1-step:step;
            Light light;
            light.position={-6.f+12.f*float(i%columns)/float(columns),1.1f+.25f*float(i%3),
                            -.5f+7.f*float(i/columns)/float(std::max(1,lights/columns))};
            light.color={.7f+.3f*float(i%2),.85f,.7f+.3f*float((i/2)%2),1};
            light.intensity=intensity;
            light.radius=4.2f;
            renderer.light(light);
        }
        renderer.end();
        return last?capture():jsd::Image{};
    };
    const auto mean=[&](const jsd::Image& image) {
        double sum=0;
        for (int y=image.height/2+10;y<image.height-10;++y)
            for (int x=10;x<image.width-10;++x)
                sum+=luma(image,x,y);
        return sum/(double(image.width-20)*(image.height/2-20));
    };
    const auto difference=[&](const jsd::Image& a,const jsd::Image& b) {
        double sum=0;
        for (int y=a.height/2+10;y<a.height-10;++y)
            for (int x=10;x<a.width-10;++x)
                sum+=std::abs(luma(a,x,y)-luma(b,x,y));
        return sum/(double(a.width-20)*(a.height/2-20));
    };
    // Every pixel evaluates every light: the reference the sampled paths approximate.
    settings.stochasticLighting=false;
    renderer.setSettings(settings);
    const auto reference=frame(48,5.f,true);
    settings.stochasticLighting=true;
    settings.directLightSamples=2;
    settings.reservoirLighting=true;
    renderer.setSettings(settings);
    jsd::Image previous,latest;
    for (int n=0;n<14;++n) {
        previous=latest;
        latest=frame(48,5.f,n>=12);
    }
    check(renderer.statistics().reservoirLighting && renderer.statistics().sceneColorAttachments==7,
          "reservoir resampling stores per-pixel records in an extra scene target");
    check(mean(reference)>8. && std::abs(mean(latest)-mean(reference))<=mean(reference)*.06+1.,
          "reservoir resampling keeps the energy of the reference lighting");
    check(difference(previous,latest)<3.,"accumulated reservoirs are stable between static frames");
    const auto reordered=frame(48,5.f,true,true);
    check(renderer.statistics().reservoirLightsRemapped==48 &&
        std::abs(mean(reordered)-mean(latest))<4.,
        "light history follows the same emitters when the submission order is reversed");

    // Reuse never walks a tile's whole list, so the light budget grows with it.
    bool baselineRejected=false;
    settings.reservoirLighting=false;
    renderer.setSettings(settings);
    try { frame(1100,1.f,false); } catch (const std::runtime_error&) { baselineRejected=true; }
    renderer.begin({{0,4.5f,-6},normalized(V3{0,-.62f,1}),55,.08f},room);
    renderer.end();
    check(baselineRejected,"per-pixel light sampling keeps its 1,024-light budget");
    settings.reservoirLighting=true;
    renderer.setSettings(settings);
    jsd::Image crowded;
    for (int n=0;n<6;++n) crowded=frame(2400,.35f,n==5);
    check(renderer.statistics().localLights==2400 && renderer.statistics().reservoirLighting &&
          mean(crowded)>8.,"reservoir resampling renders a crowd beyond the sampler budget");

    renderer.resetHistory();
    const auto restarted=frame(48,5.f,true);
    check(std::abs(mean(restarted)-mean(reference))<=mean(reference)*.25+3.,
          "reservoirs restart cleanly after the history is reset");

    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
