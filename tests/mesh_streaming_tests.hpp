#pragma once

#include <frontier/renderer.hpp>
#include <array>
#include <utility>

namespace rf::gfx {

template<class Check>
void meshStreamingBudgetTests(Renderer& renderer,Check check) {
    const auto previous=renderer.settings().requested;
    renderer.setSettings(GraphicsSettings::minimal());
    const auto placeholder=[](std::size_t bytes) {
        const auto count=bytes/(3u*sizeof(Vertex))*3u;
        // Distinct UVs keep the requested size even when the staging
        // backend indexes repeated vertices before allocating GPU space.
        std::vector<Vertex> vertices(count,Vertex{{0,0,0},{0,1,0}});
        for (std::size_t i=0;i<count;++i) vertices[i].u=float(i);
        return vertices;
    };
    constexpr std::size_t budget=3u*1024u*1024u;
    const auto first=renderer.stageMesh(placeholder(512u*1024u));
    const auto large=renderer.stageMesh(placeholder(budget-128u*1024u));
    auto box=indexTriangleSoup(makeBox());
    const auto triangles=box.indices.size()/3u;
    const auto small=renderer.stageIndexedMesh(std::move(box.vertices),std::move(box.indices));
    const Camera camera{{0,0,-4},{0,0,1},60.f,.08f};
    renderer.begin(camera);
    renderer.requestMesh(first,1.f);
    renderer.requestMesh(large,2.f);
    renderer.requestMesh(small,3.f);
    renderer.submit({small,{},Material{{.8f,.17f,.09f,1.f}}});
    renderer.end();
    check(renderer.statistics().pendingStreamedMeshes==1 && renderer.statistics().meshUploadBytes<=budget,
          "mesh streaming fills spare budget behind a non-fitting request");
    check(renderer.statistics().triangles==triangles,
          "the staged mesh renders in the frame that uploads it");

    renderer.begin(camera);
    const bool ready=renderer.requestMesh(small,3.f);
    const bool largeReady=renderer.requestMesh(large,2.f);
    check(ready && !largeReady,"the small mesh is resident, and the large request keeps its priority next frame");
    Material material;
    material.albedo={0,0,0,1};
    material.emissive={1,0,0,1};
    renderer.submit({small,{},material});
    renderer.end();
    const auto pixels=renderer.captureRgba();
    const auto center=(std::size_t(pixels.height/2)*pixels.width+pixels.width/2)*4u;
    check(renderer.statistics().triangles==triangles && pixels.rgba[center]>pixels.rgba[center+1]+24,
          "the staged indexed mesh retains its geometry in the draw");
    renderer.destroyMesh(first);
    renderer.destroyMesh(large);
    renderer.destroyMesh(small);

    if (!renderer.capabilities().nativeDirect3D11) {
        // All requests fit the byte budget. The driver-facing allocation budget should
        // still leave a backlog, prioritise the closest requests and let preload finish it.
        std::array<MeshId,112> queued{};
        for (auto& mesh:queued) mesh=renderer.stageMesh(placeholder(3u*sizeof(Vertex)));
        renderer.begin(camera);
        for (std::size_t n=queued.size();n>0;--n) renderer.requestMesh(queued[n-1],float(n));
        renderer.end();
        const auto pending=renderer.statistics().pendingStreamedMeshes;
        const auto uploaded=queued.size()-pending;
        check(pending>=16 && uploaded>=2 && uploaded<=96,
              "runtime mesh streaming limits native buffer allocations independently of upload bytes");
        renderer.begin(camera);
        for (std::size_t n=0;n<queued.size();++n)
            check(renderer.requestMesh(queued[n],float(n+1))==(n<uploaded),
                  "the nearest geometry remains first when native streaming is paced");
        renderer.preloadMeshes(queued);
        for (const auto mesh:queued)
            check(renderer.requestMesh(mesh,0.f),"explicit preload completes the remaining mesh uploads");
        renderer.end();
        for (const auto mesh:queued) renderer.destroyMesh(mesh);
    }

    renderer.setSettings(previous);
    renderer.check();
}

} // namespace rf::gfx
