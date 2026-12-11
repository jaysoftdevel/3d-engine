#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void bindlessGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    if (!renderer.capabilities().bindlessTextures) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-bindless-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.sharpening=0.f;
    settings.anisotropy=4;
    settings.viewDistance=60.f;
    Environment env;
    env.sunIntensity=3.f;
    env.ambientIntensity=.2f;
    env.sunDirection=normalized(V3{.3f,.7f,-.6f});
    env.fogDensity=0.f;

    // Distinct albedo, normal, ORM and emissive maps, so every handle slot matters.
    const auto pattern=[&](int seed,bool srgb) {
        std::vector<unsigned char> bytes(128*128*4);
        for (int y=0;y<128;++y)
            for (int x=0;x<128;++x) {
                auto* p=&bytes[(std::size_t(y)*128+x)*4];
                const bool cell=((x/16)+(y/16))%2==0;
                p[0]=static_cast<unsigned char>(cell?200-seed*20:40+seed*30);
                p[1]=static_cast<unsigned char>(cell?90+seed*10:160);
                p[2]=static_cast<unsigned char>((x*2+seed*40)&255);
                p[3]=255;
            }
        return renderer.createTexture(128,128,bytes,srgb);
    };
    const auto albedo=pattern(1,true),normal=pattern(2,false),orm=pattern(3,false),glow=pattern(4,true);
    const auto scene=[&] {
        renderer.begin({{0,1.5f,-5},normalized(V3{0,-.12f,1}),50,.08f},env);
        Material textured;
        textured.albedo={1,1,1,1};
        textured.albedoTexture=albedo;
        textured.normalTexture=normal;
        textured.ormTexture=orm;
        textured.emissiveTexture=glow;
        textured.emissive={.12f,.12f,.12f,1};
        renderer.primitive(Primitive::Box,{{-1.6f,1,0},{1.8f,1.8f,1.8f},.5f},textured);
        Material partial;
        partial.albedo={.9f,.9f,.9f,1};
        partial.albedoTexture=albedo;
        renderer.primitive(Primitive::Box,{{1.6f,1,0},{1.6f,1.6f,1.6f},-.4f},partial);
        renderer.primitive(Primitive::Box,{{0,-.5f,2},{14,1,14},0},{{.4f,.45f,.4f,1}});
        renderer.end();
        return capture();
    };
    settings.bindlessTextures=false;
    renderer.setSettings(settings);
    const auto bound=scene();
    check(renderer.statistics().bindlessBatches==0,"texture units are bound unless bindless is requested");
    settings.bindlessTextures=true;
    renderer.setSettings(settings);
    const auto bindless=scene();
    check(renderer.statistics().bindlessBatches>=2,"material batches are drawn through resident texture handles");
    int widest=0;
    for (std::size_t i=0;i<bound.rgba.size()&&i<bindless.rgba.size();++i)
        widest=std::max(widest,std::abs(int(bound.rgba[i])-int(bindless.rgba[i])));
    check(bound.width==bindless.width && widest<=2,
          "handles sample the same texels as bound units, including partially mapped materials");

    // A quality change rebuilds the snapshots at the new size without touching existing handles.
    settings.textureQuality=TextureQuality::Low;
    settings.bindlessTextures=false;
    renderer.setSettings(settings);
    const auto lowBound=scene();
    settings.bindlessTextures=true;
    renderer.setSettings(settings);
    const auto lowBindless=scene();
    widest=0;
    for (std::size_t i=0;i<lowBound.rgba.size();++i)
        widest=std::max(widest,std::abs(int(lowBound.rgba[i])-int(lowBindless.rgba[i])));
    check(widest<=2 && renderer.statistics().bindlessBatches>=2,
          "bindless snapshots follow texture quality changes");

    // Destroying a texture releases its handle; a material that still names it fails cleanly.
    renderer.destroyTexture(glow);
    bool rejected=false;
    try {
        Material gone;
        gone.emissiveTexture=glow;
        renderer.begin({{0,1.5f,-5},{0,0,1},50,.08f},env);
        renderer.primitive(Primitive::Box,{{0,1,0},{1,1,1},0},gone);
    } catch (const std::invalid_argument&) { rejected=true; }
    renderer.begin({{0,1.5f,-5},{0,0,1},50,.08f},env);
    renderer.end();
    check(rejected,"a destroyed texture is rejected rather than sampled through a stale handle");

    for (const auto id:{albedo,normal,orm}) renderer.destroyTexture(id);
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
