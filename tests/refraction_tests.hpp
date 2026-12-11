#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void refractionGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    if (renderer.capabilities().maxFragmentTextureUnits<20) return;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-refraction-"+std::to_string(jsdTestProcessId())+".ppm");
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.sharpening=0.f;
    settings.autoExposure=false;
    settings.bloom=Quality::Off;
    settings.viewDistance=80.f;
    Environment env;
    env.sunIntensity=0.f;
    env.ambientIntensity=.2f;
    env.skyColor={.02f,.02f,.02f,1};
    env.groundColor={.02f,.02f,.02f,1};
    env.fogDensity=0.f;
    // Two identical bright bars stand on a dark wall. A tilted glass slab covers only the one on the left of the
    // picture (world +x), so the other one is a fixed reference for how far refraction moves its neighbour.
    const auto frame=[&](float thickness,float ior,float roughness,bool addBlendedSurface=false) {
        renderer.begin({{0,1.5f,-4},{0,0,1},60,.1f},env);
        Material wall;
        wall.albedo={.05f,.05f,.05f,1};
        wall.roughness=1.f;
        renderer.primitive(Primitive::Box,{{0,1.5f,9},{40,10,.3f},0},wall);
        Material bar;
        bar.albedo={0,0,0,1};
        bar.emissive={20,20,20,1};
        renderer.primitive(Primitive::Box,{{3.f,1.5f,8.6f},{.4f,6,.2f},0},bar);
        renderer.primitive(Primitive::Box,{{-4.f,1.5f,8.6f},{.4f,6,.2f},0},bar);
        Material glass;
        glass.albedo={.9f,.95f,1.f,.12f};
        glass.alphaMode=AlphaMode::Blend;
        glass.glassIOR=ior;
        glass.glassThickness=thickness;
        glass.roughness=roughness;
        glass.metallic=0.f;
        renderer.primitive(Primitive::Box,{{3.f,1.5f,1.f},{5.f,6.f,.05f},.6f},glass);
        if (addBlendedSurface) {
            Material tint;
            tint.albedo={.1f,.5f,.2f,.45f};
            tint.alphaMode=AlphaMode::Blend;
            renderer.primitive(Primitive::Box,{{-1.6f,3.8f,3.f},{.45f,.45f,.02f},0},tint);
        }
        renderer.end();
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    // Luminance-weighted centroid column of bright pixels in one half of the picture, plus the brightest pixel.
    struct Bar { double x=0,peak=0; int pixels=0; };
    const auto measure=[](const jsd::Image& image,bool left) {
        Bar bar;
        double weight=0;
        const int from=left?0:image.width/2,to=left?image.width/2:image.width;
        for (int y=image.height/2-20;y<image.height/2+20;++y)
            for (int x=from;x<to;++x) {
                const auto* p=&image.rgba[(std::size_t(y)*image.width+x)*4];
                const double value=.2126*p[0]+.7152*p[1]+.0722*p[2];
                bar.peak=std::max(bar.peak,value);
                if (value<100) continue;
                bar.x+=value*x;
                weight+=value;
                ++bar.pixels;
            }
        bar.x=weight>0?bar.x/weight:0;
        return bar;
    };
    // Distance between the glass-covered bar and the reference bar; refraction changes it.
    const auto gap=[&](float thickness,float ior,float roughness,Bar* covered=nullptr) {
        const auto image=frame(thickness,ior,roughness);
        const auto left=measure(image,true),right=measure(image,false);
        if (covered) *covered=left;
        return right.x-left.x;
    };
    settings.screenSpaceRefraction=false;
    renderer.setSettings(settings);
    const double plain=gap(2.f,1.5f,.05f);
    check(plain>40 && renderer.statistics().refractedGlassBatches==0,"plain blending keeps both bars where geometry puts them");
    settings.screenSpaceRefraction=true;
    renderer.setSettings(settings);
    const double bent=gap(2.f,1.5f,.05f);
    check(renderer.statistics().refractedGlassBatches>=1,"refracting glass reports its batches");
    const double shift=bent-plain;
    check(std::abs(shift)>=4.,"a thick glass slab displaces the background behind it");
    check(std::abs(gap(0.f,1.5f,.05f)-plain)<=1.5,"a zero-thickness pane leaves the background in place");
    check(std::abs(gap(2.f,1.f,.05f)-plain)<=1.5,"an index of one bends nothing");
    const double doubled=gap(4.f,1.5f,.05f)-plain;
    check(shift*doubled>0 && doubled/shift>1.5 && doubled/shift<2.5,"the displacement grows in proportion to the thickness");
    const double denser=gap(2.f,2.2f,.05f)-plain;
    check(shift*denser>0 && std::abs(denser)>std::abs(shift),"a denser pane bends the ray further from the normal, shifting it more sideways");
    Bar clear,frosted;
    gap(2.f,1.5f,.05f,&clear);
    gap(2.f,1.5f,.95f,&frosted);
    // The tone-mapped bar saturates, so frosting shows as a wider bright area rather than a lower peak.
    check(frosted.pixels>clear.pixels*2,"roughness frosts the refracted view through the snapshot mip chain");
    if (renderer.capabilities().perAttachmentBlend) {
        settings.orderIndependentTransparency=true;
        renderer.setSettings(settings);
        (void)frame(2.f,1.5f,.05f);
        check(!renderer.statistics().orderIndependentTransparency,
              "weighted transparency reports no work for refracting glass alone");
        const auto mixed=frame(2.f,1.5f,.05f,true);
        const double withOit=measure(mixed,false).x-measure(mixed,true).x-plain;
        check(renderer.statistics().orderIndependentTransparency && renderer.statistics().orderIndependentDraws==1 &&
              std::abs(withOit-shift)<=1.5,
              "glass still refracts when other blended surfaces accumulate order-independently");
        settings.orderIndependentTransparency=false;
    }
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
