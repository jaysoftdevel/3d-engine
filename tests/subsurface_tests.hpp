#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void subsurfaceGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-sss-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const auto channel=[](const jsd::Image& image,int x,int y,int c) {
        return int(image.rgba[(std::size_t(y)*image.width+x)*4+c]);
    };
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.sharpening=0.f;
    settings.viewDistance=64.f;
    Camera camera{{0,1,-4},{0,0,1},50,.08f};
    Environment env;
    env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
    env.skyColor=env.groundColor={0,0,0,1};

    // Screen-space blur: emitted stripes on a scattering surface lose contrast, but not average energy.
    // Low-amplitude stripes keep the tone curve nearly linear so energy conservation is visible in the output.
    std::vector<unsigned char> stripes(64*64*4,255);
    for (int y=0;y<64;++y)
        for (int x=0;x<64;++x) {
            const unsigned char v=(x/4)%2?176:80;
            auto* p=&stripes[(std::size_t(y)*64+x)*4];
            p[0]=p[1]=p[2]=v;
        }
    const auto emissiveStripes=renderer.createTexture(64,64,stripes,false);
    Material wax;
    wax.albedo={.2f,.2f,.2f,1};
    wax.emissive={1.f,1.f,1.f,1};
    wax.emissiveTexture=emissiveStripes;
    wax.subsurface=1.f;
    wax.subsurfaceRadius=.08f;
    wax.castShadow=false;
    const auto draw=[&](const Material& material) {
        renderer.begin(camera,env);
        renderer.primitive(Primitive::Box,{{0,1,-.4f},{1.6f,1.6f,.1f},0},material);
        renderer.end();
        return capture();
    };
    const auto contrast=[&](const jsd::Image& image) {
        double sum=0,mean=0;
        const int x0=image.width/2-60,x1=image.width/2+60,y=image.height/2;
        for (int x=x0;x<x1;++x) {
            sum+=std::abs(channel(image,x+1,y,0)-channel(image,x,y,0));
            mean+=channel(image,x,y,0);
        }
        return std::pair{sum,mean/(x1-x0)};
    };
    settings.subsurfaceScattering=Quality::Off;
    renderer.setSettings(settings);
    const auto sharp=draw(wax);
    check(!renderer.statistics().subsurfaceScattering,"scattering is off unless the setting selects it");
    settings.subsurfaceScattering=Quality::High;
    renderer.setSettings(settings);
    const auto soft=draw(wax);
    check(renderer.statistics().subsurfaceScattering,"the scattering pass runs when a quality is selected");
    const auto [sharpEdges,sharpMean]=contrast(sharp);
    const auto [softEdges,softMean]=contrast(soft);
    check(sharpEdges>120 && softEdges<sharpEdges*.8,"the blur softens fine detail on scattering surfaces");
    check(std::abs(softMean-sharpMean)<=std::max(8.,sharpMean*.12),"the blur preserves average radiance");
    Material plain=wax;
    plain.subsurface=0.f;
    const auto untouched=draw(plain);
    check(untouched.rgba==sharp.rgba,"surfaces without scattering are copied unchanged");

    const unsigned scatteringPasses=renderer.statistics().postPasses;
    settings.reflections=Quality::Low;
    settings.globalIllumination=GlobalIllumination::ScreenSpace;
    settings.stochasticLighting=true;
    renderer.setSettings(settings);
    draw(wax);
    check(renderer.statistics().subsurfaceScattering && renderer.statistics().postPasses>scatteringPasses,
          "subsurface scattering and indirect lighting resolve share the frame");
    settings.reflections=Quality::Off;
    settings.globalIllumination=GlobalIllumination::Off;
    settings.stochasticLighting=false;

    // Transmittance: a thin sheet lit from behind glows in the tint colour instead of staying black.
    settings.subsurfaceScattering=Quality::Medium;
    settings.shadows=Quality::Medium;
    renderer.setSettings(settings);
    env.sunIntensity=4.f;
    env.sunDirection=normalized(V3{0,.15f,1});
    env.sunColor={1,1,1,1};
    const auto sheet=[&](float strength) {
        Material leaf;
        leaf.albedo={.45f,.6f,.25f,1};
        leaf.roughness=.9f;
        leaf.subsurface=strength;
        leaf.subsurfaceRadius=.05f;
        leaf.subsurfaceColor={1.f,.55f,.2f,1};
        renderer.begin(camera,env);
        renderer.primitive(Primitive::Box,{{0,1,2},{3,3,.02f},0},leaf);
        renderer.end();
        return capture();
    };
    const auto dark=sheet(0.f),glow=sheet(1.f);
    const int cx=dark.width/2,cy=dark.height/2;
    check(channel(glow,cx,cy,0)>channel(dark,cx,cy,0)+12 && channel(glow,cx,cy,0)>channel(glow,cx,cy,2),
          "light crossing a thin sheet is transmitted and tinted warm");

    bool rejected=false;
    try {
        Material bad;
        bad.subsurface=1.5f;
        renderer.begin(camera,env);
        renderer.primitive(Primitive::Box,{{0,1,2},{1,1,1},0},bad);
    } catch (const std::invalid_argument&) { rejected=true; }
    check(rejected,"out-of-range scattering parameters are rejected");
    renderer.begin(camera,env);
    renderer.end();
    renderer.destroyTexture(emissiveStripes);
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
