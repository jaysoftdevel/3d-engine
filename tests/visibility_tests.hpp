#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include <set>
#include "process_id.hpp"

// More than one full rotation of the regular GL vertex binding cache. Draw
// unique coordinates from both storage layouts, then edit some packed meshes
// and force the remaining lookups to revisit conflicting bindings.
template<class Check>
void meshBindingTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    renderer.setSettings(GraphicsSettings::minimal());
    Environment env;
    env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
    env.skyColor=env.groundColor={0,0,0,1};
    const Camera camera{{0,0,0},{0,0,1},90.f,.1f};
    renderer.begin(camera,env);
    renderer.end();
    const auto size=renderer.captureRgba();
    constexpr unsigned columns=128,rows=64,count=columns*rows;
    const float step=2.f/float(size.height);
    const auto center=[](unsigned index,int extent,unsigned cells) {
        return int((float(index)+.5f)*float(extent)/float(cells));
    };
    const auto x=[&](unsigned i){ return center(i%columns,size.width,columns); };
    const auto y=[&](unsigned i){ return center(i/columns,size.height,rows); };
    const auto triangle=[&](unsigned i) {
        const float u=(.5f*float(size.width)-float(x(i))-.5f)*step;
        const float v=(.5f*float(size.height)-float(y(i))-.5f)*step;
        const float radius=step*1.9f;
        return std::array<Vertex,3>{{{{u-radius,v-radius,1},{0,0,-1}},{{u+radius,v-radius,1},{0,0,-1}},
                                      {{u,v+radius,1},{0,0,-1}}}};
    };
    std::vector<MeshId> meshes;
    meshes.reserve(count);
    for (unsigned i=0;i<count;++i) {
        const auto vertices=triangle(i);
        meshes.push_back(i<count/2?renderer.createIndexedMesh(vertices,std::array{0u,1u,2u}):
                                   renderer.createMesh(vertices));
    }
    const auto covered=[&] {
        renderer.begin(camera,env);
        Material surface;
        surface.doubleSided=true;
        surface.emissive={.7f,.06f,.025f,1.f};
        for (auto id:meshes) renderer.submit({id,{},surface});
        renderer.end();
        const auto pixels=renderer.captureRgba();
        for (unsigned i=0;i<count;++i) {
            const auto offset=4u*(std::size_t(y(i))*size.width+x(i));
            if (pixels.rgba[offset]<125 || pixels.rgba[offset]<pixels.rgba[offset+2]+55) return false;
        }
        return true;
    };
    check(covered(),"8192 packed indexed and unindexed triangles retain their vertex bindings");
    for (unsigned i=0;i<count/2;i+=31u) renderer.updateMesh(meshes[i],triangle(i));
    check(covered(),"collisions and edits preserve all screen positions across binding reuse");
    for (auto id:meshes) renderer.destroyMesh(id);
    renderer.check();
    renderer.setSettings(initial);
}

template<class Check>
void visibilityGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-visibility-"+std::to_string(jsdTestProcessId())+".ppm");
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.viewDistance=80.f;
    Environment env;
    env.sunIntensity=2.f;
    env.sunDirection=normalized(V3{.3f,.8f,-.4f});
    env.fogDensity=0.f;
    const V3 eye{0,2,-8};
    const auto box=renderer.createMesh(makeBox());
    const auto sphere=renderer.createMesh(makeSphere(32,16));
    const auto detailed=makeSphere(96,48);
    const auto lodSphere=renderer.createLodMesh(detailed,.25f);
    const auto scene=[&] {
        renderer.begin({eye,{0,0,1},60,.1f},env);
        const auto place=[&](MeshId mesh,V3 at,V3 scale,unsigned id,Color color={.6f,.6f,.6f,1}) {
            Material material;
            material.albedo=color;
            renderer.submit({mesh,{at,scale,0},material,id});
        };
        place(box,{0,-.1f,0},{40,.2f,60},10);
        place(box,{-2,1,0},{2,2,2},11);
        place(box,{-2,1,5},{3.5f,3.5f,2},12);
        place(sphere,{2,1,0},{2,2,2},13);
        place(sphere,{4.8f,.5f,0},{1,1,1},21);
        place(sphere,{6.f,.5f,0},{1,1,1},22);
        place(sphere,{-4.8f,.5f,0},{1,1,1},23);
        place(sphere,{-6.f,.5f,0},{1,1,1},24);
        place(lodSphere,{0,2.5f,-5.f},{1,1,1},31);
        place(lodSphere,{0,.5f,60.f},{1,1,1},32);
        renderer.end();
        renderer.check();
    };
    renderer.screenshot(screenshot);
    const auto size=jsd::loadImage(screenshot);
    const float aspect=float(size.width)/float(size.height),tanHalf=std::tan(60.f*3.14159265f/360.f);
    // Camera looks along +z, so world +x lands on the left of the picture.
    const auto project=[&](V3 point) {
        const V3 offset=point-eye;
        const float x=-offset.x/offset.z/(tanHalf*aspect),y=offset.y/offset.z/tanHalf;
        return std::pair{int((x*.5f+.5f)*float(size.width)),int((1.f-(y*.5f+.5f))*float(size.height))};
    };
    const auto pickAt=[&](V3 point) {
        const auto [x,y]=project(point);
        return renderer.pick(x,y);
    };

    renderer.setSettings(settings);
    scene();
    check(!renderer.pick(size.width/2,size.height/2) && renderer.statistics().visibilityDraws==0,
          "no identifiers are written unless the visibility buffer is requested");
    settings.visibilityBuffer=true;
    renderer.setSettings(settings);
    scene();
    const auto stats=renderer.statistics();
    check(stats.visibilityDraws>=10 && stats.visibilityBatches<stats.visibilityDraws,
          "opaque draws are written to the buffer and matching ones share a batch");

    const auto front=pickAt({-2,1,0});
    const bool frontHit=front && front->objectId==11 && front->meshLevel==0 && front->triangle<12;
    check(frontHit,"picking a pixel returns the nearest opaque draw, not the box hidden behind it");
    if (frontHit) {
        // The ray from the eye through the box centre meets the front face where z = -1.
        check(std::abs(front->position.z+1.f)<.003f && std::abs(front->position.x+1.75f)<.03f &&
              std::abs(front->position.y-1.125f)<.03f,"the hit position is rebuilt analytically on the triangle plane");
        check(front->normal.z<-.99f,"the interpolated normal follows the instance transform");
        check(std::abs(front->barycentric.x+front->barycentric.y+front->barycentric.z-1.f)<1e-4f &&
              front->barycentric.x>=0 && front->barycentric.y>=0 && front->barycentric.z>=0,
              "barycentric weights lie inside the triangle and sum to one");
        check(std::abs(front->distance-length(front->position-eye))<1e-3f,"the hit distance is measured from the camera");
    }
    // Texture coordinates run linearly across the face: u falls from 1 at x = -3 to 0 at x = -1, v rises with y.
    bool uvExact=true;
    std::set<unsigned> triangles;
    for (int i=0;i<10;++i)
        for (int j=0;j<10;++j) {
            const V3 target{-2.8f+1.6f*float(i)/9.f,.2f+1.6f*float(j)/9.f,-1.f};
            const auto hit=pickAt(target);
            if (!hit || hit->objectId!=11 || hit->normal.z>-.99f) { uvExact=false; continue; }
            triangles.insert(hit->triangle);
            uvExact&=std::abs(hit->u-(-1.f-hit->position.x)/2.f)<.01f && std::abs(hit->v-hit->position.y/2.f)<.01f;
        }
    check(uvExact,"texture coordinates are interpolated perspective-correctly from the visible triangle");
    check(triangles.size()==2,"the two triangles of a box face carry different identifiers");

    const auto ball=pickAt({2,1,0});
    check(ball && ball->objectId==13 && ball->distance<10.f &&
          dot(ball->normal,normalized(ball->position-V3{2,1,0}))>.98f &&
          length(ball->position-V3{2,1,0})>.93f && length(ball->position-V3{2,1,0})<1.01f,
          "a curved surface reports a point on its faceted skin with a matching normal");
    bool instances=true;
    for (const auto& [id,at]:{std::pair{21u,V3{4.8f,.5f,0}},{22u,V3{6.f,.5f,0}},{23u,V3{-4.8f,.5f,0}},{24u,V3{-6.f,.5f,0}}}) {
        const auto hit=pickAt(at);
        instances&=hit && hit->objectId==id;
    }
    check(instances,"instances of one mesh in one batch keep their own object identifiers");
    const auto ground=pickAt({0,0,-3});
    check(ground && ground->objectId==10 && std::abs(ground->position.y)<.003f,"the floor beneath the objects is identified");
    check(!renderer.pick(2,2),"sky pixels hold no identifier");
    check(!renderer.pick(-1,5) && !renderer.pick(size.width,5),"coordinates outside the picture are rejected");

    const auto near=pickAt({0,2.5f,-5.f}),far=pickAt({0,.5f,60.f});
    check(near && far && near->objectId==31 && far->objectId==32 && near->meshLevel==0 && far->meshLevel>=1,
          "identifiers refer to the level of detail that was actually drawn");
    check(far && length(far->position-V3{0,.5f,60.f})>.3f && length(far->position-V3{0,.5f,60.f})<.52f &&
          far->triangle<detailed.size()/3,"triangle indices from a reduced level stay within that level");

    const auto& caps=renderer.capabilities();
    if (caps.computeShaders && caps.shaderStorage && caps.indirectDraw && caps.instanceStreaming) {
        settings.gpuDrivenRendering=true;
        renderer.setSettings(settings);
        scene();
        const auto driven=pickAt({-2,1,0});
        check(renderer.statistics().gpuDrivenBatches>0 && driven && driven->objectId==11 &&
              std::abs(driven->position.z+1.f)<.003f,"the visibility pass works beside GPU-driven culling");
        settings.gpuDrivenRendering=false;
    }
    settings.visibilityBuffer=false;
    renderer.setSettings(settings);
    scene();
    check(!renderer.pick(size.width/2,size.height/2),"turning the buffer off removes its contents");

    renderer.destroyMesh(box);
    renderer.destroyMesh(sphere);
    renderer.destroyMesh(lodSphere);
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
