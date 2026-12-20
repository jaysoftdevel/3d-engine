#pragma once

#include <frontier/renderer.hpp>
#include <algorithm>
#include <cmath>

namespace rf::gfx {

template<class Check>
void pavementGraphicsTests(Renderer& renderer,Check check) {
    const auto previous=renderer.settings().requested;
    Camera camera{{0.f,12.f,-7.f},rf::normalized(V3{0.f,-12.f,7.f}),60.f,.08f,std::nullopt};
    Environment sky;
    sky.skyColor=sky.groundColor={.6f,.6f,.6f,1.f};
    sky.ambientIntensity=.8f;
    sky.sunIntensity=sky.fogDensity=0.f;
    Material road{{.42f,.42f,.42f,1.f}};
    road.roughness=.88f;
    const auto render=[&](bool split,TextureProjection mode) {
        renderer.resetHistory();
        renderer.begin(camera,sky);
        road.projection=mode;
        if (split) {
            // Different local UVs and vertex spacing, identical world surface.
            for (float x:{-8.f,8.f})
                renderer.primitive(Primitive::Box,{{x,-.1f,0.f},{16.f,.2f,32.f},0.f},road);
        } else renderer.primitive(Primitive::Box,{{0.f,-.1f,0.f},{32.f,.2f,32.f},0.f},road);
        renderer.end();
        return renderer.captureRgba();
    };
    for (bool full:{false,true}) {
        auto settings=GraphicsSettings::minimal();
        settings.renderScale=1.f;
        settings.viewDistance=80.f;
        if (full) settings.textureQuality=TextureQuality::Ultra;
        renderer.setSettings(settings);
        const auto one=render(false,TextureProjection::Pavement);
        const auto two=render(true,TextureProjection::Pavement);
        const auto plain=render(false,TextureProjection::UV);
        double splitError=0.,variation=0.;
        int count=0;
        for (int y=one.height/4;y<3*one.height/4;++y) for (int x=one.width/4;x<3*one.width/4;++x) {
            const auto i=4u*(std::size_t(y)*one.width+x)+1u;
            splitError+=std::abs(one.rgba[i]-two.rgba[i]);
            variation+=std::abs(one.rgba[i]-plain.rgba[i]);
            ++count;
        }
        check(variation>count,"Pavement has distinct world-space colour without a source texture");
        check(splitError<.15*count,"Splitting a street keeps the same pavement across both meshes");
    }
    renderer.setSettings(previous);
}

} // namespace rf::gfx
