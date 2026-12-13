#pragma once

#include <frontier/renderer.hpp>
#include <cmath>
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

} // namespace rf::gfx
