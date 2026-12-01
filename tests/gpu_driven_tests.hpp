#pragma once

#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void gpuDrivenGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto& caps=renderer.capabilities();
    if (!(caps.computeShaders && caps.shaderStorage && caps.indirectDraw && caps.instanceStreaming)) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-gpu-driven-"+std::to_string(jsdTestProcessId())+".ppm");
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
    Environment sun;
    sun.sunIntensity=3.f;
    sun.ambientIntensity=.15f;
    sun.sunDirection=normalized(V3{.4f,.8f,-.3f});
    sun.fogDensity=0.f;
    const Camera camera{{0,6,-14},normalized(V3{0,-.28f,1}),60,.1f};
    // A grid that spills outside the view frustum and beyond the view distance, plus a masked-material row.
    // The sun shadow map is cached while its casters are unchanged; a marker box forces a fresh cascade render.
    const auto scene=[&](float marker=0.f) {
        renderer.begin(camera,sun);
        renderer.primitive(Primitive::Box,{{0,-.5f,20},{120,1,120},0},{{.5f,.5f,.45f,1}});
        if (marker!=0.f) renderer.primitive(Primitive::Box,{{marker,.5f,-6},{.4f,.4f,.4f},0},{{.9f,.2f,.2f,1}});
        for (int z=0;z<14;++z)
            for (int x=0;x<22;++x) {
                Material material;
                material.albedo={.3f+.03f*float(x%7),.45f,.3f+.04f*float(z%5),1};
                if ((x+z)%5==0) material.castShadow=false;
                renderer.primitive(z%3==0?Primitive::Cylinder:Primitive::Box,
                    {{-30.f+float(x)*3.f,1.2f+float((x*z)%3)*.4f,-18.f+float(z)*7.f},{1.5f,2.4f,1.5f},.2f*float(x)},material);
            }
        renderer.end();
        return capture();
    };
    settings.gpuDrivenRendering=false;
    renderer.setSettings(settings);
    const auto cpu=scene();
    check(renderer.statistics().gpuDrivenPasses==0 && renderer.statistics().indirectDraws==0,
          "CPU culling issues no indirect draws");
    settings.gpuDrivenRendering=true;
    renderer.setSettings(settings);
    scene(2.f);
    const auto gpu=scene();
    const auto stats=renderer.statistics();
    check(stats.gpuDrivenInstances>=150 && stats.gpuDrivenBatches>=2 && stats.gpuDrivenPasses>=3 &&
          stats.indirectDraws>=stats.gpuDrivenPasses,
          "a compute shader culls every opaque pass and issues indirect draws");
    int widest=0;
    for (std::size_t i=0;i<cpu.rgba.size()&&i<gpu.rgba.size();++i)
        widest=std::max(widest,std::abs(int(cpu.rgba[i])-int(gpu.rgba[i])));
    check(cpu.width==gpu.width && cpu.height==gpu.height && widest<=2,
          "GPU culling and compaction reproduce the CPU-culled image, shadows included");

    // Moving the camera changes the visible set without rebuilding any CPU instance lists.
    const auto turned=[&](float yaw) {
        renderer.begin({{0,6,-14},normalized(V3{std::sin(yaw),-.28f,std::cos(yaw)}),60,.1f},sun);
        for (int i=0;i<40;++i)
            renderer.primitive(Primitive::Box,{{-30.f+float(i)*1.6f,1,6},{1,2,1},0},{{.6f,.3f,.3f,1}});
        renderer.end();
        return capture();
    };
    settings.gpuDrivenRendering=false;
    renderer.setSettings(settings);
    const auto cpuTurn=turned(.9f);
    settings.gpuDrivenRendering=true;
    renderer.setSettings(settings);
    scene(2.f);
    const auto gpuTurn=turned(.9f);
    widest=0;
    for (std::size_t i=0;i<cpuTurn.rgba.size();++i)
        widest=std::max(widest,std::abs(int(cpuTurn.rgba[i])-int(gpuTurn.rgba[i])));
    check(widest<=2,"GPU culling follows the camera when part of the grid leaves the frustum");

    // A non-indexed draw leaves a nonzero offset in the instance buffer. These same passes also
    // mix indexed and clustered geometry, so a detached or misaddressed slice moves visible parts.
    const std::array<Vertex,3> vertices{{{{-1,0,0},{0,0,-1}},{{1,0,0},{0,0,-1}},{{0,2,0},{0,0,-1}}}};
    const auto triangle=renderer.createMesh(vertices);
    const auto sphere=renderer.createMesh(makeSphere(48,24));
    const auto mixed=[&] {
        renderer.resetHistory();
        renderer.begin(camera,sun);
        renderer.submit({triangle,{{0,1,-1},{1,1,1},0},{{.4f,.8f,.3f,1}}});
        renderer.primitive(Primitive::Box,{{0,-.5f,8},{40,1,48},0},{{.8f,.7f,.5f,1}});
        renderer.primitive(Primitive::Box,{{-2,.8f,1},{1.6f,1.6f,1.9f},.2f},{{.8f,.15f,.1f,1}});
        renderer.submit({sphere,{{2,1.1f,1},{1.f,1.4f,1.2f},.4f},{{.2f,.4f,.8f,1}}});
        renderer.end();
        return capture();
    };
    settings.gpuDrivenRendering=false;
    renderer.setSettings(settings);
    const auto reference=mixed();
    settings.gpuDrivenRendering=true;
    for (bool meshlets:{false,true}) {
        settings.meshletCulling=meshlets;
        renderer.setSettings(settings);
        for (int frame=0;frame<3;++frame) {
            const auto actual=mixed();
            widest=0;
            for (std::size_t i=0;i<reference.rgba.size()&&i<actual.rgba.size();++i)
                widest=std::max(widest,std::abs(int(reference.rgba[i])-int(actual.rgba[i])));
            check(actual.rgba.size()==reference.rgba.size() && widest<=2 && renderer.statistics().indirectDraws>0 &&
                  (!meshlets || renderer.statistics().meshletBatches>0),
                  "mixed CPU and indirect passes preserve instance transforms across frames");
        }
    }
    renderer.destroyMesh(sphere);
    renderer.destroyMesh(triangle);

    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
