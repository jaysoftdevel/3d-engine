#pragma once

#include <frontier/renderer.hpp>
#include "../src/texture_stream_order.hpp"
#include "../src/mip_reveal.hpp"
#include <chrono>
#include <cmath>
#include <thread>
#include <utility>

namespace rf::gfx {

template<class Check>
void textureMipRevealTest(Renderer& renderer,Check check) {
    const auto previous=renderer.settings().requested;
    auto settings=GraphicsSettings::minimal();
    settings.textureQuality=TextureQuality::Medium;
    renderer.setSettings(settings);

    // Deliberately different levels make a sampling pop visible in one pixel.
    PreparedMipChain levels;
    for (int edge=128;edge;edge/=2) {
        const auto red=static_cast<unsigned char>(edge==128?235:edge==64?130:26);
        auto& pixels=levels.emplace_back(std::size_t(edge)*edge*4u,255);
        for (std::size_t i=0;i<pixels.size();i+=4u) {
            pixels[i]=red;
            pixels[i+1]=24;
            pixels[i+2]=static_cast<unsigned char>(230u-red/2u);
        }
    }
    const auto texture=renderer.stageTextureMips(128,128,std::move(levels),false,TextureBlocks::BC7,32);
    Material panel;
    panel.albedo={0,0,0,1};
    panel.emissive={1,1,1,1};
    panel.emissiveTexture=texture;
    Environment env;
    env.bloomScale=0.f;
    const auto frame=[&](int request,float delta=1.f/60.f) {
        env.deltaSeconds=delta;
        renderer.begin({{0,0,-2},{0,0,1},50.f,.08f},env);
        if (request) renderer.requestTexture(texture,request);
        renderer.primitive(Primitive::Box,{{0,0,0},{3.8f,3.8f,.15f},0.f},panel);
        renderer.end();
        const auto result=renderer.captureRgba();
        const auto center=(std::size_t(result.height/2)*result.width+result.width/2)*4u;
        return int(result.rgba[center]);
    };

    const int coarse=frame(0);
    const int start=frame(64);
    check(renderer.textureDimensions(texture)==std::pair{64,64} && std::abs(start-coarse)<=2,
          "A fully resident finer mip first samples the original coarse color");
    int warming=coarse;
    unsigned detailSteps=0;
    for (int n=0;n<5;++n) {
        const int next=frame(0);
        detailSteps+=next>warming+2;
        warming=next;
    }
    check(warming>coarse+10 && detailSteps>=2,"A newly resident texture gradually gains detail");
    const int retarget=frame(128,0.f);
    check(renderer.textureDimensions(texture)==std::pair{128,128} && std::abs(retarget-warming)<=2,
          "A finer upload during a mip transition preserves its current samples");
    int finest=retarget;
    for (int n=0;n<12;++n) finest=frame(0);
    check(finest>warming+25,"A staged texture settles onto the fully detailed mip");

    renderer.destroyTexture(texture);
    renderer.setSettings(previous);
    renderer.check();
}

template<class Check>
void packedBc7UploadTest(Renderer& renderer,Check check) {
    const auto previous=renderer.settings().requested;
    auto settings=GraphicsSettings::minimal();
    renderer.setSettings(settings);

    PreparedMipChain packed;
    for (int edge=512;edge;edge/=2) {
        std::vector<unsigned char> rgba(std::size_t(edge)*edge*4u,255);
        for (std::size_t pixel=0;pixel<rgba.size();pixel+=4u) {
            rgba[pixel]=edge==512?212:52;
            rgba[pixel+1]=30;
            rgba[pixel+2]=24;
        }
        packed.push_back(compressTextureBlocks(TextureBlocks::BC7,edge,edge,rgba));
    }
    const auto texture=renderer.stageTextureMips(512,512,{},true,TextureBlocks::BC7,128,std::move(packed));
    // A cold 512px source must survive raising quality after registration.
    const auto minimalBytes=renderer.textureFootprint(texture).targetBytes;
    settings.textureQuality=TextureQuality::Medium;
    renderer.setSettings(settings);
    check(minimalBytes>0 && renderer.textureFootprint(texture).targetBytes>3u*minimalBytes,
          "Raising texture quality restores the source level budget");
    Material panel;
    panel.emissive={1,1,1,1};
    panel.emissiveTexture=texture;
    Environment env;
    env.sunIntensity=env.ambientIntensity=0.f;
    const auto render=[&](bool refine) {
        renderer.begin({{0,0,-2},{0,0,1},50.f,.08f},env);
        if (refine) renderer.requestTexture(texture,512);
        renderer.primitive(Primitive::Box,{{0,0,0},{3.8f,3.8f,.15f}},panel);
        renderer.end();
        renderer.check();
        const auto frame=renderer.captureRgba();
        const auto center=(std::size_t(frame.height/2)*frame.width+frame.width/2)*4u;
        return int(frame.rgba[center]);
    };
    const int coarse=render(false);
    const auto residentBytes=renderer.statistics().textureBytes;
    const auto& driver=renderer.capabilities().renderer;
    const bool software=driver.find("llvmpipe")!=std::string::npos || driver.find("softpipe")!=std::string::npos;
    if (software || renderer.capabilities().nativeDirect3D12) {
        renderer.prepareTexture(texture,512,100.f,TexturePriority::LookAhead);
        for (int n=0;n<40;++n) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            renderer.begin({{0,0,-2},{0,0,1},50.f,.08f},env);
            renderer.end();
            if (!renderer.statistics().texturePreparedPending) break;
        }
        check(renderer.textureDimensions(texture)==std::pair{128,128} &&
            renderer.statistics().texturePreparedRamBytes>0 && renderer.statistics().mipUploadBytes==0,
            "CPU texture preparation stages upload RAM without increasing GPU residency");
    }
    render(true);
    if (software || renderer.capabilities().nativeDirect3D12)
        check(renderer.statistics().texturePreparedUploadBytes>0,
            "An upload uses already-prepared CPU texture bytes");
    if (software) {
        check(renderer.textureDimensions(texture)==std::pair{256,256} &&
            renderer.statistics().mipUploadBytes<=512u*1024u,
            "Software BC7 accounts for decoded rows and hides unfinished mips");
    }
    for (int frame=0;frame<4 && renderer.textureDimensions(texture).first<512;++frame) render(true);
    check(renderer.textureDimensions(texture)==std::pair{512,512} && renderer.statistics().textureBytes>residentBytes,
        "Packed-only BC7 levels publish and update resident texture bytes");
    int finest=coarse;
    for (int frame=0;frame<12;++frame) finest=render(false);
    check(finest>coarse+35,"Packed-only BC7 color survives streaming and sRGB sampling");
    renderer.destroyTexture(texture);
    renderer.setSettings(previous);
}

template<class Check>
void progressiveTextureTests(Check check) {
    using namespace detail;
    constexpr auto visible=TexturePriority::Visible,predicted=TexturePriority::LookAhead;
    for (const bool forecastFirst:{false,true}) {
        TextureDemand d;
        const auto mixed=[&](std::uint64_t frame,int current) {
            unsigned queued=0;
            if (forecastFirst) queued+=d.request(frame,0,3,200.f,predicted);
            queued+=d.request(frame,current,3,20.f,visible);
            if (!forecastFirst) queued+=d.request(frame,0,3,200.f,predicted);
            return queued;
        };
        check(mixed(1,3)==1u && d.priority==predicted && d.level==0 && d.distance==200.f,
              "A resident visible instance leaves a closer future instance eligible");
        check(mixed(2,2)==1u && d.priority==visible && d.level==2 && d.distance==20.f,
              "A missing visible mip preempts its forecast without sharpening beyond demand");
    }

    std::array<TextureDemand,32> entries{};
    std::vector<unsigned> ids;
    const auto lookup=[&](unsigned id) { return id<entries.size()?&entries[id]:nullptr; };
    const auto resident=[](unsigned){return 3;};
    TextureQueues queues;
    for (unsigned id=0;id<entries.size();++id)
        if (entries[id].request(1u,0,3,float(id),predicted)) ids.push_back(id);
    orderTextureRequests(queues,ids,1u,lookup,resident);
    queues[1].emplace_back(0.f,999u); // A destroyed texture is no longer in the map.
    ids.clear();
    if (entries[0].request(2u,1,3,2.f,visible)) ids.push_back(0u);
    retainTextureForecasts(queues,ids,2u,lookup,resident);
    orderTextureRequests(queues,ids,2u,lookup,resident);
    check(queues[0].size()==1u && queues[1].size()==24u && queues[1].front().second==1u,
          "The route scan carries a bounded nearest set without duplicating a new visible request");
    for (unsigned frame=3;frame<=forecastGraceFrames+2u;++frame) {
        ids.clear();
        retainTextureForecasts(queues,ids,frame,lookup,resident);
        orderTextureRequests(queues,ids,frame,lookup,resident);
        check(queues[0].empty() && queues[1].size()==(frame<=forecastGraceFrames+1u?24u:0u),
              "Sparse forecasts expire without extending their own lifetime");
    }
    check(texturePromotionGoal(0,4,2,8,0,false)==2 && texturePromotionGoal(0,2,2,8,0,false)==0 &&
          texturePromotionGoal(0,4,2,8,2,false)==0 && texturePromotionGoal(0,4,2,8,0,true)==0 &&
          texturePromotionGoal(3,4,2,8,0,false)==3,
          "Busy uploads share previews without delaying existing detail or exceeding their target");

    MipReveal reveal;
    reveal.promote(2);
    reveal.advance(.0799f);
    const auto before=reveal.minLod();
    reveal.advance(.0001f);
    const auto middle=reveal.minLod();
    reveal.promote(1);
    const auto after=reveal.minLod();
    reveal.advance(.0001f);
    check(std::abs(after-middle-1.f)<.00001f &&
          std::abs((after-reveal.minLod())-(before-middle))<.00002f,
          "A second promotion preserves the sampled level and its sharpening rate");
    bool monotone=true;
    for (int i=0;i<80;++i) {
        const auto from=reveal.minLod();
        reveal.advance(.003f);
        monotone&=reveal.minLod()>=0.f && reveal.minLod()<=from;
    }
    check(monotone && reveal.minLod()==0.f,"Mip transitions settle without overshoot");
}

template<class Check>
void textureReadAheadTest(Renderer& renderer,Check check) {
    progressiveTextureTests(check);
    const auto previous=renderer.settings().requested;
    auto settings=GraphicsSettings::minimal();
    settings.textureQuality=TextureQuality::High;
    renderer.setSettings(settings);
    const std::vector<unsigned char> finePixels(1024u*1024u*4u,235);
    const std::vector<unsigned char> previewPixels(128u*128u*4u,110);
    const auto fine=renderer.stageTexture(1024,1024,finePixels,true,TextureBlocks::None);
    const auto preview=renderer.stageTexture(128,128,previewPixels,true,TextureBlocks::None);
    const Camera camera{{0,0,-2},{0,0,1},50.f,.08f};
    renderer.begin(camera);
    renderer.requestTexture(preview,1024,1000.f,TexturePriority::LookAhead);
    renderer.requestTexture(fine,1024,0.f);
    renderer.end();
    check(renderer.textureMipReady(preview,1024) && !renderer.textureMipReady(fine,1024) &&
          renderer.statistics().lookAheadMipUploadBytes>0 &&
          renderer.statistics().pendingVisibleTextures==1u,
          "A large visible request leaves upload room for the finer preview of a smaller source");
    for (const bool forecastFirst:{true,false}) {
        const auto shared=renderer.stageTexture(128,128,previewPixels,true,TextureBlocks::None);
        renderer.begin(camera);
        if (forecastFirst) renderer.requestTexture(shared,128,240.f,TexturePriority::LookAhead);
        renderer.requestTexture(shared,32,12.f);
        if (!forecastFirst) renderer.requestTexture(shared,128,240.f,TexturePriority::LookAhead);
        renderer.end();
        check(renderer.textureMipReady(shared,128) && renderer.statistics().lookAheadMipUploadBytes>0,
              "A distant visible surface can prefetch the same texture for a closer facade");
        renderer.destroyTexture(shared);
    }
    const auto limited=renderer.stageTexture(128,128,previewPixels,true,TextureBlocks::None);
    renderer.begin(camera);
    renderer.requestTexture(limited,128,8.f,TexturePriority::LookAhead);
    renderer.requestTexture(limited,64,6.f);
    renderer.end();
    check(renderer.textureMipReady(limited,64) && !renderer.textureMipReady(limited,128),
          "A forecast cannot increase the edge of a visible request for the same texture");
    const auto mesh=renderer.stageMesh(makeBox());
    check(!renderer.meshResident(mesh),"A staged mesh can be inspected without scheduling an upload");
    renderer.begin(camera);
    renderer.requestTexture(limited,128,6.f);
    renderer.requestTexture(fine,1024,1000.f,TexturePriority::LookAhead);
    renderer.preloadMeshes(std::span(&mesh,1u));
    check(renderer.meshResident(mesh) && !renderer.textureMipReady(limited,128),
          "immediate mesh warming leaves scene textures queued");
    renderer.preloadSceneResources();
    check(renderer.textureMipReady(limited,128) && !renderer.textureMipReady(fine,1024) &&
          renderer.statistics().pendingVisibleTextures==0u && renderer.statistics().lookAheadMipUploadBytes==0u,
          "a loading slice completes visible texture work before optional read-ahead");
    for (unsigned frame=0;frame<192u;++frame) {
        renderer.begin(camera);
        renderer.end();
    }
    check(renderer.textureMipReady(preview,1024) && renderer.meshResident(mesh),
          "A quiet interval leaves forecast detail resident when the caches have room");
    renderer.destroyMesh(mesh);
    renderer.destroyTexture(limited);
    renderer.destroyTexture(preview);
    renderer.destroyTexture(fine);
    renderer.setSettings(previous);
    renderer.check();
}

} // namespace rf::gfx
