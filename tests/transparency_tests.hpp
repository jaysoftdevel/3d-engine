#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void transparencyGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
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

    // Move the same rear lamp from behind a nearly opaque pane to in front of it.
    // The projected size stays large enough to sample the lamp core in both placements.
    settings.screenSpaceRefraction=renderer.capabilities().maxFragmentTextureUnits>=20;
    renderer.setSettings(settings);
    const auto lampInGlass=[&](float z) {
        renderer.begin(camera,env);
        Material pane=layer({0,0,0,1},.85f);
        pane.glassIOR=1.5f;
        renderer.primitive(Primitive::Box,{{0,1,2},{2,2,.02f},0},pane);
        ParticleSprite lamp;
        lamp.position={0,1,z};
        lamp.color={2,0,0,1};
        lamp.style=ParticleStyle::Light;
        lamp.size=.5f;
        renderer.particles(std::span(&lamp,1));
        renderer.end();
        renderer.check();
        const auto frame=renderer.captureRgba();
        return int(frame.rgba[(std::size_t(frame.height/2)*frame.width+frame.width/2)*4]);
    };
    const auto behind=lampInGlass(3.f),inFront=lampInGlass(1.f);
    check(behind>8 && inFront>behind+35,
          "a pane attenuates particles behind it and preserves particles in front");
    if (settings.screenSpaceRefraction)
        check(renderer.statistics().refractedGlassBatches==1,"the particle depth order is shared with glass refraction");
    settings.screenSpaceRefraction=false;
    if (!renderer.capabilities().perAttachmentBlend) {
        renderer.setSettings(initial);
        return;
    }

    settings.orderIndependentTransparency=false;
    renderer.setSettings(settings);
    const auto sortedA=draw(true),sortedB=draw(false);
    check(!renderer.statistics().orderIndependentTransparency && widest(sortedA,sortedB)>12,
          "sorted blending depends on submission order when two surfaces share a sort depth");
    const auto sortedBehind=lampInGlass(3.f),sortedInFront=lampInGlass(1.f);

    settings.orderIndependentTransparency=true;
    renderer.setSettings(settings);
    const auto weightedBehind=lampInGlass(3.f),weightedInFront=lampInGlass(1.f);
    check(renderer.statistics().orderIndependentTransparency && weightedInFront>weightedBehind+35 &&
        std::abs(weightedBehind-sortedBehind)<=4 && std::abs(weightedInFront-sortedInFront)<=4,
        "weighted glass composites at its depth between rear and front light sprites");
    const auto weightedA=draw(true);
    const auto stats=renderer.statistics();
    const auto weightedB=draw(false);
    check(stats.orderIndependentTransparency && stats.orderIndependentDraws==2,
          "order-independent transparency accumulates every blended draw");
    // Half-precision accumulation of four faces can differ by a rounding step between orders.
    check(widest(weightedA,weightedB)<=2,
          "order-independent transparency produces one image for either submission order");
    const auto linearBuffers=screenshot.parent_path()/screenshot.stem();
    renderer.captureBuffers(linearBuffers);
    const auto weightedRadiance=jsd::loadImage(linearBuffers/"lighting.ppm");
    std::filesystem::remove_all(linearBuffers);
    check(centre(weightedRadiance,0)>20 && centre(weightedRadiance,2)>20 && centre(weightedRadiance,1)<8,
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
    const unsigned singleTriangles=renderer.statistics().triangles;
    const auto previousAA=settings.antiAliasing;
    settings.antiAliasing=AntiAliasing::TAA;
    for (bool weighted : {false,true}) {
        const auto intensity=single(weighted);
        const auto& temporal=renderer.statistics();
        check(renderer.settings().effective.antiAliasing==AntiAliasing::TAA &&
              temporal.orderIndependentTransparency==weighted &&
              singleTriangles>0 && temporal.triangles==singleTriangles && intensity>20,
              "temporal coverage shares the original transparent geometry draw");
    }
    settings.antiAliasing=previousAA;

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
