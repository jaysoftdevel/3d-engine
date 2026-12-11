#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void pagedShadowGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-paged-shadows-"+std::to_string(jsdTestProcessId())+".ppm");
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Medium;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.autoExposure=false;
    settings.bloom=Quality::Off;
    settings.viewDistance=100.f;
    Environment env;
    env.sunIntensity=3.f;
    env.sunDirection=normalized(V3{.5f,.8f,-.3f});
    env.ambientIntensity=.1f;
    env.fogDensity=0.f;
    const auto box=renderer.createMesh(makeBox());
    const auto scene=[&](V3 camera,float movingX) {
        renderer.begin({camera,{0,-.15f,1},60,.1f},env);
        Material material;
        material.albedo={.7f,.7f,.7f,1};
        renderer.submit({box,{{0,-.1f,10},{80,.2f,80},0},material,1});
        for (int i=0;i<12;++i)
            renderer.submit({box,{{-12.f+float(i)*2.5f,1.5f,8.f+float(i%3)*5.f},{1.5f,3.f,1.5f},0},material,10u+unsigned(i)});
        renderer.submit({box,{{movingX,1.f,5.f},{1.f,2.f,1.f},0},material,99});
        renderer.end();
        renderer.check();
    };
    const auto capture=[&] {
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const V3 start{0,2,-6};

    settings.pagedShadows=false;
    renderer.setSettings(settings);
    scene(start,-3.f);
    check(!renderer.statistics().pagedShadows && renderer.statistics().shadowPagesRendered==0,
          "classic cascades report no pages");
    const auto classic=capture();

    settings.pagedShadows=true;
    renderer.setSettings(settings);
    scene(start,-3.f);
    const auto first=renderer.statistics();
    const unsigned total=first.shadowCascades*64;
    check(first.pagedShadows && first.shadowPagesRendered==total && first.shadowPagesReused==0,
          "the first frame draws every page");
    scene(start,-3.f);
    scene(start,-3.f);
    check(renderer.statistics().shadowPagesRendered==0 && renderer.statistics().shadowPagesReused==total,
          "an unchanged scene keeps every page");
    scene(start,-2.f);
    const auto moved=renderer.statistics();
    check(moved.shadowPagesRendered>0 && moved.shadowPagesRendered<total/4 && moved.shadowPagesRendered+moved.shadowPagesReused==total,
          "one moving caster redraws only the pages it touches");

    // Walk forward with the moving box; most pages survive the scrolling.
    unsigned rendered=0;
    V3 camera=start;
    float marker=-3.f;
    for (int step=0;step<60;++step) {
        camera=V3{float(step)*.2f,2.f,-6.f+float(step)*.35f};
        marker=-3.f+std::sin(float(step)*.2f)*2.f;
        scene(camera,marker);
        rendered+=renderer.statistics().shadowPagesRendered;
    }
    check(rendered<total*60u/8u,"a walking camera redraws a small share of the pages");
    const auto incremental=capture();

    // A full redraw of the same moment must match what incremental updating produced.
    settings.pagedShadows=false;
    renderer.setSettings(settings);
    settings.pagedShadows=true;
    renderer.setSettings(settings);
    scene(camera,marker);
    check(renderer.statistics().shadowPagesRendered==total,"toggling the setting discards every page");
    const auto reference=capture();
    int widest=0;
    for (std::size_t i=0;i<reference.rgba.size()&&i<incremental.rgba.size();++i)
        widest=std::max(widest,std::abs(int(reference.rgba[i])-int(incremental.rgba[i])));
    check(widest<=1,"scrolled and patched pages give the same image as redrawing them all");

    // Changing the sun invalidates the clipmap space.
    env.sunDirection=normalized(V3{-.4f,.8f,-.2f});
    scene(camera,marker);
    check(renderer.statistics().shadowPagesRendered==total,"a different sun direction redraws every page");
    env.sunDirection=normalized(V3{.5f,.8f,-.3f});

    // Shadows from pages must agree with the classic cascades about where light is blocked.
    scene(start,-3.f);
    const auto again=capture();
    std::size_t dark=0,darkClassic=0,disagree=0;
    for (std::size_t i=0;i+3<again.rgba.size()&&i+3<classic.rgba.size();i+=4) {
        const auto level=[](const jsd::Image& image,std::size_t at) {
            return .2126*image.rgba[at]+.7152*image.rgba[at+1]+.0722*image.rgba[at+2];
        };
        const bool shaded=level(again,i)<90,shadedClassic=level(classic,i)<90;
        dark+=shaded;
        darkClassic+=shadedClassic;
        disagree+=shaded!=shadedClassic;
    }
    check(dark>500 && darkClassic>500 && disagree<(dark+darkClassic)/10,
          "paged shadows block light in the same places as classic cascades");

    renderer.destroyMesh(box);
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
