#pragma once

#include <array>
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

    // Measure coverage from the display pass alone. After the camera parks,
    // history converges to unjittered samples even with a nonzero weight.
    settings.temporalWeight=0.f;
    settings.sharpening=.16f;
    renderer.setSettings(settings);
    renderer.resetHistory();
    for (int i=0;i<18;++i) {
        renderer.begin(camera,env);
        for (const int side:{-1,1}) {
            Transform stripe{{side*1.35f,1.f,0.f},{.11f,2.2f,.02f},0.f};
            stripe.roll=side*.78539816f;
            renderer.submit({thin,stripe,white,unsigned(25+side)});
        }
        renderer.end();
    }
    const auto stripes=capture();
    std::array<unsigned,2> edgePixels{},corePixels{};
    for (int y=0;y<stripes.height;++y) for (int x=0;x<stripes.width;++x) {
        const auto value=stripes.rgba[(std::size_t(y)*stripes.width+x)*4];
        const auto half=unsigned(x>=stripes.width/2);
        edgePixels[half]+=unsigned(value>28 && value<215);
        corePixels[half]+=unsigned(value>=215);
    }
    check(std::min(edgePixels[0],edgePixels[1])>unsigned(stripes.height/2) &&
          std::min(corePixels[0],corePixels[1])>unsigned(stripes.height),
        "Max retains bright cores and resolves rising and falling 45 degree steps after jitter settles");
    settings.temporalWeight=.88f;
    settings.sharpening=0.f;
    settings.textureQuality=GraphicsSettings::legacy().textureQuality;
    renderer.destroyMesh(thin);

    settings.antiAliasing=AntiAliasing::Off;
    renderer.setSettings(settings);
    camera.farPlane=650.f;
    // Use a wall behind the shaft's conservative raster proxy, and a
    // post narrower than the lens halo to exercise both depth tests.
    const auto lampOptic=[&](ParticleStyle style,bool blocked) {
        ParticleSprite optic;
        optic.position={0,1,1};
        optic.color={1,1,.6f,1};
        optic.size=1.65f;
        optic.softness=.10f;
        optic.style=style;
        if (style==ParticleStyle::LightCone) {
            optic.position.y=2.6f;
            optic.velocity={0,-3.2f,0};
        }
        renderer.begin(camera,env);
        const float width=style==ParticleStyle::LensFlare?.12f:4.f;
        if (blocked) renderer.primitive(Primitive::Box,{{0,1,-1},{width,4,.02f},0});
        renderer.particles(std::span(&optic,1));
        renderer.end();
        return renderer.captureRgba();
    };
    const auto litPixels=[](const auto& frame,int y) {
        int count=0;
        for (int x=0;x<int(frame.width);++x)
            count+=frame.rgba[4*(std::size_t(y)*frame.width+x)]>18;
        return count;
    };
    const auto shaft=lampOptic(ParticleStyle::LightCone,false);
    const auto nearWidth=litPixels(shaft,shaft.height/4);
    check(nearWidth>4 && litPixels(shaft,shaft.height/2)>nearWidth*2 &&
        litPixels(lampOptic(ParticleStyle::LightCone,true),shaft.height/2)==0,
        "an illuminated shaft widens from the source and stops at camera depth");
    const auto diffraction=lampOptic(ParticleStyle::LensFlare,false);
    check(litPixels(diffraction,diffraction.height/2)>30 &&
        litPixels(lampOptic(ParticleStyle::LensFlare,true),diffraction.height/2)==0,
        "a narrow post across the optical centre extinguishes the full flare");
    const auto halo=lampOptic(ParticleStyle::Light,false);
    const auto offset=std::size_t(halo.height)*12/100;
    const auto red=[&](std::size_t dx,std::size_t dy) {
        return int(halo.rgba[4*((halo.height/2+dy)*halo.width+halo.width/2+dx)]);
    };
    check(red(offset,0)>25 && std::abs(red(offset,0)-red(offset*3/5,offset*4/5))<7,
        "equal-radius samples on a resolved halo preserve circular symmetry");

    // Measure both sides of the actual contact point. Translation toward
    // the camera must not generate a long streak from radial speed alone.
    const auto sparkCoverage=[&](V3 velocity) {
        ParticleSprite spark;
        spark.position={0,1,1};
        spark.velocity=velocity;
        spark.size=.018f;
        spark.stretch=.012f/spark.size;
        spark.color={6.5f,2.4f,.74f,.92f};
        spark.style=ParticleStyle::Spark;
        renderer.begin(camera,env);
        renderer.particles(std::span(&spark,1));
        renderer.end();
        const auto frame=renderer.captureRgba();
        std::array<int,2> count{};
        for (int row=0;row<int(frame.height);++row)
            count[row>=int(frame.height/2)]+=litPixels(frame,row);
        return count;
    };
    const auto upward=sparkCoverage({0,31,0}),downward=sparkCoverage({0,-31,0});
    const auto radial=sparkCoverage({0,0,-31});
    check(upward[1]>2*upward[0] && downward[0]>2*downward[1] &&
        radial[0]+radial[1]>0 && 3*(radial[0]+radial[1])<upward[1],
        "sparks trail the projected motion and collapse into points along the view ray");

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
