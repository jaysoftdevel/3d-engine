#pragma once

#include <frontier/renderer.hpp>

namespace rf::gfx {

// Identical camera and first visible surface. Only the area of the
// hidden geometry varies. A masked red layer must never cover the green.
template<class Check>
void cameraDepthGraphicsTests(Renderer& renderer,Check check) {
    const auto saved=renderer.settings().requested;
    auto settings=GraphicsSettings::legacy();
    settings.textureQuality=TextureQuality::High;
    settings.autoExposure=false;
    settings.reflections=settings.bloom=settings.depthOfField=settings.motionBlur=Quality::Off;
    settings.renderScale=1.f;
    renderer.setSettings(settings);
    Environment env;
    env.contactShadows=false;
    env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
    Material front;
    front.emissive={0,1,0,1};
    Material behind=front;
    behind.emissive={1,0,0,1};
    Material cutout=behind;
    cutout.alphaMode=AlphaMode::Mask;
    cutout.albedo.a=0.f;
    cutout.alphaCutoff=.5f;
    const auto draw=[&](bool broad) {
        renderer.resetHistory();
        renderer.begin({{0,0,-3},{0,0,1},60.f,.08f},env);
        renderer.primitive(Primitive::Box,{{0,0,-.5f},{8,6,.1f}},cutout);
        renderer.primitive(Primitive::Box,{{0,0,0},{8,6,.1f}},front);
        for (unsigned i=1;i<=100;++i) {
            const auto scale=broad && i<=16?V3{8,6,.1f}:V3{.01f,.01f,.01f};
            renderer.primitive(Primitive::Box,{{0,0,float(i)*.18f},scale},behind);
        }
        renderer.render();
        const auto image=renderer.captureRgba();
        renderer.end();
        renderer.check();
        const auto& stats=renderer.statistics();
        check(stats.opaqueDepthPrepass==broad && !stats.opaqueDepthCopies,
            "Camera depth follows visible layer coverage without a depth copy");
        const auto center=(std::size_t(image.height/2)*image.width+image.width/2)*4u;
        check(image.rgba[center+1]>image.rgba[center]+40,
            "Camera depth retains masked holes and the nearest solid");
        return image.rgba;
    };
    const auto sparse=draw(false);
    check(draw(true)==sparse,"Early depth preserves the full image and skips tiny distant geometry");
    renderer.setSettings(saved);
}

} // namespace rf::gfx
