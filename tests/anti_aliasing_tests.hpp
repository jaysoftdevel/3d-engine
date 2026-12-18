#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void antiAliasingGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-anti-aliasing-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const auto middle=[](const jsd::Image& image) {
        return image.rgba[(std::size_t(image.height/2)*image.width+image.width/2)*4];
    };
    auto settings=GraphicsSettings::legacy();
    settings.antiAliasing=AntiAliasing::Off;
    settings.sharpening=0.f;
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.viewDistance=64.f;
    renderer.setSettings(settings);
    Camera camera{{0,1,-4},{0,0,1},55,.08f};
    Environment env;
    env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
    env.skyColor=env.groundColor={0,0,0,1};
    Material white;
    white.emissive={5,5,5,1};
    auto thin=renderer.createMesh(makeBox());
    const auto drawBar=[&](float horizontal) {
        renderer.begin(camera,env);
        Transform bar{{horizontal,1,0},{.018f,2.2f,.02f},0.f};
        bar.roll=.44f;
        renderer.submit({thin,bar,white,21});
        renderer.end();
    };
    const auto partial=[](const jsd::Image& image) {
        unsigned count=0;
        for (std::size_t i=0;i<image.rgba.size();i+=4)
            count+=unsigned(image.rgba[i]>28 && image.rgba[i]<215);
        return count;
    };
    drawBar(0.f);
    const unsigned hardEdges=partial(capture());
    settings.antiAliasing=AntiAliasing::TAA;
    settings.temporalWeight=.88f;
    renderer.setSettings(settings);
    for (int i=0;i<19;++i) drawBar(0.f);
    const auto resolved=capture();
    const auto center=(std::size_t(resolved.height/2)*resolved.width+resolved.width/2)*4;
    const auto peak=std::max({resolved.rgba[center-4],resolved.rgba[center],resolved.rgba[center+4]});
    check(partial(resolved)>hardEdges+130 && peak>180,
        "temporal reconstruction resolves partial coverage on a thin diagonal without erasing the centre");
    for (int i=0;i<60;++i) drawBar(0.f);
    const auto parked=capture();
    const auto parkedPeak=std::max({parked.rgba[center-4],parked.rgba[center],parked.rgba[center+4]});
    check(partial(parked)>hardEdges+unsigned(parked.height/5) && parkedPeak>180,
        "stationary temporal AA retains partial edge coverage after the jitter settles");
    drawBar(0.f);
    const auto still=capture();
    unsigned difference=0;
    for (std::size_t i=0;i<parked.rgba.size();i+=4)
        difference=std::max(difference,unsigned(std::abs(int(parked.rgba[i])-int(still.rgba[i]))));
    check(difference<=1,"a settled edge remains stable from frame to frame");
    drawBar(1.1f);
    check(middle(capture())<8,"temporal history releases a newly exposed surface on the first frame");

    // At Max, a lower indirect-specular coefficient occupies the same packed
    // byte as the reactive flag. In a dark room that coefficient cannot
    // change the reconstruction of a self-lit strip. Match jitter phases.
    settings.textureQuality=TextureQuality::Ultra;
    renderer.setSettings(settings);
    const auto strip=[&](float specular) {
        renderer.resetHistory();
        white.indirectSpecular=specular;
        for (int i=0;i<16;++i) drawBar(0.f);
        return capture();
    };
    const auto polished=strip(1.f),matte=strip(.2f);
    unsigned changed=0;
    for (std::size_t i=0;i<matte.rgba.size();i+=4)
        changed+=unsigned(std::abs(int(matte.rgba[i])-int(polished.rgba[i]))>2);
    check(partial(matte)>hardEdges+130,"Max temporal reconstruction retains partial coverage on a matte diagonal");
    check(changed<=2,"reducing indirect specular preserves Max temporal history on opaque surfaces");
    drawBar(1.1f);
    check(middle(capture())<8,"Max temporal reconstruction releases moving emissive silhouettes immediately");
    settings.textureQuality=GraphicsSettings::legacy().textureQuality;
    renderer.destroyMesh(thin);

    settings.antiAliasing=AntiAliasing::Off;
    renderer.setSettings(settings);
    camera.farPlane=650.f;
    ParticleSprite lamp;
    lamp.position={0,1,521};
    lamp.color={4.f,3.1f,2.2f,1};
    lamp.size=.22f;
    lamp.style=ParticleStyle::Light;
    const auto drawLamp=[&](bool blocked,bool enabled=true) {
        renderer.begin(camera,env);
        if (blocked) renderer.primitive(Primitive::Box,{{0,1,1},{3,3,.14f},0});
        if (enabled) renderer.particles(std::span(&lamp,1));
        renderer.end();
        return middle(capture());
    };
    check(drawLamp(false)>125 && renderer.statistics().lightSprites==1 &&
        renderer.statistics().farthestLightSpriteMetres>524.f && renderer.statistics().localLights==0,
        "a light source is visible at 525 metres beyond the geometry range without an analytic light");
    const int wall=drawLamp(true,false),behindWall=drawLamp(true);
    check(std::abs(behindWall-wall)<=1,"the distant light sprite respects occlusion by scene geometry");

    // Measure reconstructed linear energy as the projection crosses different pixel phases.
    settings.toneMapper=ToneMapper::Reinhard;
    lamp.color={.48f,.37f,.26f,1.f};
    for (const auto aa:{AntiAliasing::Off,AntiAliasing::TAA}) {
        settings.antiAliasing=aa;
        renderer.setSettings(settings);
        float minimum=1.e6f,maximum=0.f;
        for (int frame=0;frame<9;++frame) {
            camera.position={1.70f*float(frame),1.f+.31f*float(frame),-4.f+.75f*float(frame)};
            renderer.begin(camera,env);
            renderer.particles(std::span(&lamp,1));
            renderer.end();
            const auto pixels=renderer.captureRgba();
            float energy=0.f;
            for (std::size_t p=0;p<pixels.rgba.size();p+=4) {
                if (!pixels.rgba[p]) continue;
                const float mapped=std::pow(float(pixels.rgba[p])/255.f,2.2f);
                energy+=mapped/(1.f-mapped);
            }
            minimum=std::min(minimum,energy);
            maximum=std::max(maximum,energy);
        }
        check(minimum>0.f && maximum<=1.08f*minimum,
            aa==AntiAliasing::TAA?"distant lamp energy is stable during fast camera motion with TAA":
                "distant lamp energy is stable during fast camera motion without TAA");
    }
    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
