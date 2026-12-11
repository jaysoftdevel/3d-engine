#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void meshletGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto& caps=renderer.capabilities();
    if (!(caps.computeShaders && caps.shaderStorage && caps.indirectDraw && caps.instanceStreaming)) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-meshlet-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Medium;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.sharpening=0.f;
    settings.viewDistance=60.f;
    settings.gpuDrivenRendering=true;
    Environment sun;
    sun.sunIntensity=3.f;
    sun.ambientIntensity=.2f;
    sun.sunDirection=normalized(V3{.4f,.8f,-.3f});
    sun.fogDensity=0.f;
    const auto sphere=renderer.createMesh(makeSphere(96,64));
    const auto scene=[&](float marker=0.f) {
        renderer.begin({{0,3,-7},normalized(V3{0,-.18f,1}),60,.1f},sun);
        renderer.primitive(Primitive::Box,{{0,-1.2f,6},{40,.4f,40},0},{{.5f,.5f,.45f,1}});
        if (marker!=0.f) renderer.primitive(Primitive::Box,{{marker,.2f,-2},{.3f,.3f,.3f},0},{{.9f,.2f,.2f,1}});
        for (int i=0;i<9;++i) {
            Material material;
            material.albedo={.3f+.07f*float(i%4),.5f,.7f-.05f*float(i%5),1};
            material.roughness=.5f;
            // Spheres near and beyond the frustum edge so some clusters are off screen.
            material.castShadow=i%2==0;
            Draw draw{sphere,{{-9.f+float(i)*2.4f,.6f,2.f+float(i%3)*3.f},{2,2,2},0},material,100u+unsigned(i)};
            draw.closedMesh=true;
            renderer.submit(draw);
        }
        renderer.end();
        return capture();
    };
    const auto difference=[&](const jsd::Image& a,const jsd::Image& b) {
        int widest=0;
        for (std::size_t i=0;i<a.rgba.size()&&i<b.rgba.size();++i)
            widest=std::max(widest,std::abs(int(a.rgba[i])-int(b.rgba[i])));
        return widest;
    };
    settings.meshletCulling=false;
    renderer.setSettings(settings);
    scene(1.f);
    const auto whole=scene();
    check(renderer.statistics().meshletBatches==0,"whole-mesh culling builds no meshlets unless requested");
    settings.meshletCulling=true;
    settings.gpuProfiling=true;
    renderer.setSettings(settings);
    scene(2.f);
    const auto clustered=scene();
    const auto stats=renderer.statistics();
    check(stats.meshletBatches>=1 && stats.meshletsTested>=9*150,
          "large meshes are cut into clusters that the GPU tests per instance");
    check(stats.meshletsCulled>stats.meshletsTested/5 && stats.meshletsCulled<stats.meshletsTested,
          "back-facing and off-screen clusters are rejected while visible ones survive");
    check(difference(whole,clustered)<=2,"cluster culling leaves the rendered image unchanged, shadows included");

    // Non-uniformly scaled instances skip the cone test but stay correct.
    const auto stretched=[&](MeshId mesh,bool clusters) {
        settings.meshletCulling=clusters;
        renderer.setSettings(settings);
        renderer.begin({{0,3,-7},normalized(V3{0,-.18f,1}),60,.1f},sun);
        renderer.submit({mesh,{{0,.8f,3},{4.f,1.5f,2.f},.3f},{{.7f,.4f,.3f,1}},900});
        renderer.end();
        return capture();
    };
    check(difference(stretched(sphere,false),stretched(sphere,true))<=2,
          "stretched instances render identically with clusters");

    const auto box=makeBox();
    renderer.updateMesh(sphere,box);
    const auto deformed=stretched(sphere,true);
    const auto staleMeshlets=renderer.statistics().meshletBatches;
    const auto fresh=renderer.createMesh(box);
    check(staleMeshlets==0 && difference(deformed,stretched(fresh,true))<=2,
          "editing a clustered mesh replaces its static views and draws the updated vertices");

    renderer.destroyMesh(fresh);
    renderer.destroyMesh(sphere);
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
