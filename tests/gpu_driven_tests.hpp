#pragma once

#include <string>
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
    auto otherVertices=vertices;
    for (auto& vertex:otherVertices) vertex.p.x*=.8f;
    const auto otherTriangle=renderer.createMesh(otherVertices);
    const auto unindexed=[&] {
        renderer.resetHistory();
        renderer.begin(camera,sun);
        renderer.submit({triangle,{{-2.f,1,1},{1,1,1},0},{{.4f,.8f,.3f,1}}});
        renderer.submit({otherTriangle,{{2.f,1,1},{1,1,1},0},{{.4f,.8f,.3f,1}}});
        renderer.end();
        return capture();
    };
    settings.gpuDrivenRendering=false;
    renderer.setSettings(settings);
    const auto unindexedCpu=unindexed();
    settings.gpuDrivenRendering=true;
    renderer.setSettings(settings);
    const auto unindexedGpu=unindexed();
    widest=0;
    for (std::size_t i=0;i<unindexedCpu.rgba.size()&&i<unindexedGpu.rgba.size();++i)
        widest=std::max(widest,std::abs(int(unindexedCpu.rgba[i])-int(unindexedGpu.rgba[i])));
    check(unindexedCpu.rgba.size()==unindexedGpu.rgba.size() && widest<=2 &&
          renderer.statistics().gpuDrivenInstances==2 && renderer.statistics().gpuDrivenBatches==2 &&
          renderer.statistics().indirectDraws>=2,
          "non-indexed instances use GPU culling and preserve the CPU-rendered image");
    renderer.destroyMesh(otherTriangle);
    const auto sphere=renderer.createMesh(makeSphere(48,24));
    const auto mixed=[&] {
        renderer.resetHistory();
        renderer.begin(camera,sun);
        renderer.submit({triangle,{{0,1,-1},{1,1,1},0},{{.4f,.8f,.3f,1}}});
        renderer.primitive(Primitive::Box,{{0,-.5f,8},{40,1,48},0},{{.8f,.7f,.5f,1}});
        renderer.primitive(Primitive::Box,{{-2,.8f,1},{1.6f,1.6f,1.9f},.2f},{{.8f,.15f,.1f,1}});
        renderer.submit({sphere,{{2,1.1f,1},{1.f,1.4f,1.2f},.4f},{{.2f,.4f,.8f,1}}});
        Draw caster{sphere,{{.5f,1.7f,1},{1.3f,1.7f,1.3f},.4f},{{.2f,.4f,.8f,1}}};
        caster.drawInCamera=false;
        renderer.submit(caster);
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
                  renderer.statistics().culledDraws>=1 &&
                  (!meshlets || renderer.statistics().meshletBatches>0),
                  "mixed CPU and indirect passes preserve instance transforms across frames");
        }
    }
    renderer.destroyMesh(sphere);
    renderer.destroyMesh(triangle);

    settings.meshletCulling=false;
    settings.shadows=Quality::Off;
    settings.reflections=Quality::Medium;
    renderer.setSettings(settings);
    const auto box=renderer.createMesh(makeBox());
    const auto reflectionScene=[&](bool distant) {
        Environment env;
        env.reflectionPlaneHeight=0.f;
        env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
        env.skyColor=env.groundColor={0,0,0,1};
        renderer.resetHistory();
        renderer.begin({{0,2,-5},{0,-.18f,1},58,.08f},env);
        Material water;
        water.albedo={.09f,.09f,.11f,1};
        water.planarReflection=true;
        water.roughness=.1f;
        water.clearcoat=.25f;
        renderer.submit({box,{{0,-.015f,6},{24,.03f,22}},water});
        Material wall;
        wall.emissive={8,0,0,1};
        Draw tower{box,{{0,7.3f,9},{7,2.f,.26f}},wall};
        tower.drawInCamera=false;
        renderer.submit(tower);
        if (distant) for (unsigned i=0;i<32u;++i) {
            wall.roughness=.1f+float(i)*.02f;
            Draw outside{box,{{40.f,5.f,-26.f+float(i)*.2f},{2,10,2}},wall};
            outside.drawInCamera=false;
            renderer.submit(outside);
        }
        renderer.end();
        return std::pair{capture(),renderer.statistics()};
    };
    const auto [quiet,baseStats]=reflectionScene(false);
    const auto [busy,busyStats]=reflectionScene(true);
    unsigned reflectedRed=0;
    for (std::size_t i=0;i+3u<busy.rgba.size();i+=4u)
        reflectedRed+=busy.rgba[i]>busy.rgba[i+1]+26 && busy.rgba[i]>busy.rgba[i+2]+26;
    check(busyStats.planarReflectionCaptures==1 && quiet.rgba==busy.rgba && reflectedRed>30 &&
        busyStats.indirectDraws==baseStats.indirectDraws,
        "reflection passes retain visible off-camera contributors and skip unrelated indirect batches");
    renderer.destroyMesh(box);

    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
