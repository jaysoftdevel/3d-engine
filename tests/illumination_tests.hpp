#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void illuminationGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    if (renderer.capabilities().maxFragmentTextureUnits<17) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-bounce-"+std::to_string(jsdTestProcessId())+".ppm");
    auto settings=GraphicsSettings::legacy();
    settings.globalIllumination=GlobalIllumination::Hybrid;
    settings.illuminationQuality=Quality::High;
    settings.reflections=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.shadows=Quality::Off;
    settings.viewDistance=80.f;
    Environment env;
    env.sunIntensity=0.f;
    env.ambientIntensity=0.f;
    env.skyColor={0,0,0,1};
    env.groundColor={0,0,0,1};
    env.fogDensity=0.f;
    // Only an emitter lights this wall-and-floor corner. Floor and wall face each other, so light that reaches the
    // wall beside the lamp is passed on to the floor and back, well beyond the single-bounce gather radius.
    const auto frame=[&](bool multiBounce,int frames) {
        settings.multiBounceIllumination=multiBounce;
        renderer.setSettings(settings);
        renderer.resetHistory();
        jsd::Image image;
        for (int i=0;i<frames;++i) {
            renderer.begin({{0,3.5f,-6},normalized(V3{0,-.3f,1}),60,.1f},env);
            Material surface;
            surface.albedo={.9f,.9f,.9f,1};
            surface.roughness=1.f;
            renderer.primitive(Primitive::Box,{{0,2.5f,3},{30,8,.3f},0},surface);
            renderer.primitive(Primitive::Box,{{0,-.15f,-1},{30,.3f,20},0},surface);
            Material lamp;
            lamp.albedo={0,0,0,1};
            lamp.emissive={30,30,30,1};
            renderer.primitive(Primitive::Box,{{3.2f,.8f,2.6f},{.8f,1.4f,.2f},0},lamp);
            renderer.end();
            renderer.check();
        }
        renderer.screenshot(screenshot);
        image=jsd::loadImage(screenshot);
        return image;
    };
    // Mean level of one column slice on the middle row; world +x appears on the left of the picture.
    const auto slice=[](const jsd::Image& image,int index) {
        double sum=0;
        int count=0;
        for (int row=image.height/2-6;row<image.height/2+6;++row)
            for (int x=index*image.width/20;x<(index+1)*image.width/20;++x) {
                const auto* p=&image.rgba[(std::size_t(row)*image.width+x)*4];
                sum+=.2126*p[0]+.7152*p[1]+.0722*p[2];
                ++count;
            }
        return sum/count;
    };
    const auto single=frame(false,40);
    check(!renderer.statistics().multiBounceIllumination,"single-bounce gather is the default");
    const auto multiple=frame(true,40);
    check(renderer.statistics().multiBounceIllumination,"feedback runs once temporal history exists");
    bool brighter=true;
    double reach=0;
    for (int i=0;i<20;++i) {
        const double a=slice(single,i),b=slice(multiple,i);
        brighter&=b>=a-.6;
        // Slices left of the lamp are far outside the single-bounce gather radius.
        if (i<4) reach+=b-a;
    }
    check(brighter,"feedback never darkens the single-bounce result");
    check(reach>=3.,"further bounces light surfaces beyond the single-bounce reach");
    // A runaway loop would keep growing; each bounce keeps under a third of the energy it receives.
    const auto settled=frame(true,90);
    int drift=0;
    for (std::size_t i=0;i<settled.rgba.size()&&i<multiple.rgba.size();++i)
        drift=std::max(drift,std::abs(int(settled.rgba[i])-int(multiple.rgba[i])));
    check(drift<=2,"the bounce feedback settles to a fixed point");
    // The first frame has no history, so it must match the single-bounce result exactly.
    const auto first=frame(true,1),firstSingle=frame(false,1);
    int firstDrift=0;
    for (std::size_t i=0;i<first.rgba.size()&&i<firstSingle.rgba.size();++i)
        firstDrift=std::max(firstDrift,std::abs(int(first.rgba[i])-int(firstSingle.rgba[i])));
    check(firstDrift<=1,"without history the multi-bounce setting renders the single-bounce image");
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
