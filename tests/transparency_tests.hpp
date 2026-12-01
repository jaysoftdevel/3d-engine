#pragma once

#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void transparencyGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    if (!renderer.capabilities().perAttachmentBlend) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-oit-"+std::to_string(jsdTestProcessId())+".ppm");
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.sharpening=0.f;
    Camera camera{{0,1,-4},{0,0,1},55,.08f};
    Environment env;
    env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
    env.skyColor=env.groundColor={0,0,0,1};
    const auto layer=[](Color emission,float alpha) {
        Material m;
        m.albedo={0,0,0,alpha};
        m.emissive=emission;
        m.alphaMode=AlphaMode::Blend;
        m.castShadow=false;
        return m;
    };
    const Material red=layer({2,0,0,1},.5f),blue=layer({0,0,2,1},.5f);
    const auto draw=[&](bool redFirst) {
        renderer.begin(camera,env);
        const Transform red_t{{0,1,2},{2,2,2},0},blue_t{{0,1,2},{1.9f,1.9f,1.9f},0};
        if (redFirst) {
            renderer.primitive(Primitive::Box,red_t,red);
            renderer.primitive(Primitive::Box,blue_t,blue);
        } else {
            renderer.primitive(Primitive::Box,blue_t,blue);
            renderer.primitive(Primitive::Box,red_t,red);
        }
        renderer.end();
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const auto centre=[](const jsd::Image& image,int channel) {
        return int(image.rgba[(std::size_t(image.height/2)*image.width+image.width/2)*4+channel]);
    };
    const auto widest=[](const jsd::Image& a,const jsd::Image& b) {
        int result=0;
        for (std::size_t i=0;i<a.rgba.size()&&i<b.rgba.size();++i)
            result=std::max(result,std::abs(int(a.rgba[i])-int(b.rgba[i])));
        return result;
    };

    settings.orderIndependentTransparency=false;
    renderer.setSettings(settings);
    const auto sortedA=draw(true),sortedB=draw(false);
    check(!renderer.statistics().orderIndependentTransparency && widest(sortedA,sortedB)>12,
          "sorted blending depends on submission order when two surfaces share a sort depth");

    settings.orderIndependentTransparency=true;
    renderer.setSettings(settings);
    const auto weightedA=draw(true);
    const auto stats=renderer.statistics();
    const auto weightedB=draw(false);
    check(stats.orderIndependentTransparency && stats.orderIndependentDraws==2,
          "order-independent transparency accumulates every blended draw");
    // Half-precision accumulation of four faces can differ by a rounding step between orders.
    check(widest(weightedA,weightedB)<=2,
          "order-independent transparency produces one image for either submission order");
    check(centre(weightedA,0)>20 && centre(weightedA,2)>20 && centre(weightedA,1)<8,
          "weighted accumulation keeps the colours of both overlapping surfaces");

    // A lone surface resolves to the conventional alpha blend, so enabling the pass leaves single layers alone.
    const auto single=[&](bool weighted) {
        settings.orderIndependentTransparency=weighted;
        renderer.setSettings(settings);
        renderer.begin(camera,env);
        renderer.primitive(Primitive::Box,{{0,1,2},{2,2,2},0},red);
        renderer.end();
        renderer.check();
        renderer.screenshot(screenshot);
        return centre(jsd::loadImage(screenshot),0);
    };
    check(std::abs(single(true)-single(false))<=3,
          "a single transparent layer matches sorted blending");

    // Additive surfaces commute and bypass the weighted target, so they still add on top of blended ones.
    settings.orderIndependentTransparency=true;
    renderer.setSettings(settings);
    renderer.begin(camera,env);
    Material glow=layer({1,1,1,1},1.f);
    glow.alphaMode=AlphaMode::Additive;
    renderer.primitive(Primitive::Box,{{0,1,2},{1,1,1},0},glow);
    renderer.end();
    renderer.check();
    check(renderer.statistics().orderIndependentDraws==0,"additive draws are excluded from weighted accumulation");

    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
