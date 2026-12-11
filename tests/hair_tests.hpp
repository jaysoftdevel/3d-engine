#pragma once

#include <string>
#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void hairGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-hair-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const auto luma=[](const jsd::Image& image,int x,int y) {
        const auto* p=&image.rgba[(std::size_t(y)*image.width+x)*4];
        return int(p[0])*3/10+int(p[1])*6/10+int(p[2])/10;
    };
    const auto covered=[&](const jsd::Image& image) {
        unsigned count=0;
        for (int y=0;y<image.height;++y)
            for (int x=0;x<image.width;++x)
                count+=unsigned(luma(image,x,y)>40);
        return count;
    };
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.antiAliasing=AntiAliasing::Off;
    settings.sharpening=0.f;
    settings.viewDistance=40.f;
    renderer.setSettings(settings);
    Environment env;
    env.sunIntensity=4.f;
    env.sunDirection=normalized(V3{.5f,.35f,-.8f});
    env.ambientIntensity=.04f;
    env.fogDensity=0.f;
    env.skyColor=env.groundColor={0,0,0,1};
    const Camera camera{{0,1.15f,-1.9f},normalized(V3{0,-.04f,1}),45,.05f};

    // A ponytail of 300 curved strands hanging from a ring around the vertical axis.
    constexpr unsigned strandCount=300,perStrand=12;
    std::vector<V3> points;
    std::vector<unsigned> starts;
    for (unsigned s=0;s<strandCount;++s) {
        const float angle=float(s)*2.399963f,radius=.04f*std::sqrt(float(s%60)/60.f+.05f);
        starts.push_back(unsigned(points.size()));
        for (unsigned k=0;k<perStrand;++k) {
            const float t=float(k)/float(perStrand-1);
            points.push_back({radius*std::cos(angle)*(1.f+t*1.5f)+.05f*std::sin(t*3.f+angle),
                              1.7f-.7f*t,radius*std::sin(angle)*(1.f+t*1.5f)});
        }
    }
    HairStrands hair;
    hair.points=points;
    hair.starts=starts;
    hair.rootColor={.45f,.3f,.14f,1};
    hair.tipColor={.65f,.48f,.25f,1};
    hair.rootWidth=.002f;
    hair.tipWidth=.0008f;
    const auto draw=[&](const HairStrands& strands,bool blocker=false) {
        renderer.begin(camera,env);
        if (blocker) {
            Material shield;
            shield.albedo={0,0,0,1};
            shield.roughness=1.f;
            renderer.primitive(Primitive::Box,{{0,1.25f,-.8f},{.7f,1.1f,.05f},0},shield);
        }
        renderer.hair(strands);
        renderer.end();
        return capture();
    };
    const auto lit=draw(hair);
    const auto stats=renderer.statistics();
    check(stats.hairGrooms==1 && stats.hairSegments==strandCount*(perStrand-1),
          "every strand segment of the groom is drawn");
    check(covered(lit)>700,"the groom is visible and lit by the sun");

    // The strands are depth tested against opaque scenery.
    const auto hidden=draw(hair,true);
    check(covered(hidden)<covered(lit)*7/10,"strands are hidden behind nearer geometry");

    // Marschner lobes respond to the light direction: front, side and back lighting give different images.
    env.sunDirection=normalized(V3{-.5f,.2f,.8f});
    const auto backlit=draw(hair);
    int widest=0;
    for (std::size_t i=0;i<lit.rgba.size();++i)
        widest=std::max(widest,std::abs(int(lit.rgba[i])-int(backlit.rgba[i])));
    check(widest>25,"hair shading changes with the direction of the light");
    double front=0,back=0;
    for (int y=0;y<lit.height;++y)
        for (int x=0;x<lit.width;++x) { front+=luma(lit,x,y); back+=luma(backlit,x,y); }
    check(back>front*.35,"light transmitted through the fibres keeps backlit hair visible");

    // Strands thinner than a pixel are widened and dither their coverage, so energy scales with their width.
    HairStrands fine=hair;
    fine.rootWidth=hair.rootWidth*.25f;
    fine.tipWidth=hair.tipWidth*.25f;
    env.sunDirection=normalized(V3{.5f,.35f,-.8f});
    const auto thin=draw(fine);
    double litEnergy=0,thinEnergy=0;
    for (int y=0;y<lit.height;++y)
        for (int x=0;x<lit.width;++x) { litEnergy+=luma(lit,x,y); thinEnergy+=luma(thin,x,y); }
    check(covered(thin)>20 && thinEnergy>litEnergy*.12 && thinEnergy<litEnergy*.5,
          "hair thinner than a pixel stays visible with energy proportional to its width");

    // Invalid grooms are rejected before they reach the GPU.
    const auto rejects=[&](const HairStrands& bad) {
        renderer.begin(camera,env);
        try { renderer.hair(bad); } catch (const std::invalid_argument&) { return true; }
        return false;
    };
    HairStrands bad=hair;
    std::vector<unsigned> brokenStarts{0,1};
    bad.starts=brokenStarts;
    check(rejects(bad),"a strand with fewer than two points is rejected");
    bad=hair;
    bad.roughness=2.f;
    check(rejects(bad),"out-of-range hair shading is rejected");
    renderer.end();

    // A stable object id carries last frame's positions into the motion vectors of a swinging groom.
    const auto swing=[&](float angle) {
        renderer.begin(camera,env);
        renderer.hair(hair,compose({},Quat{0,std::sin(angle*.5f),0,std::cos(angle*.5f)}),77);
        renderer.end();
        renderer.check();
    };
    swing(0.f);
    swing(.08f);
    check(renderer.statistics().hairGrooms==1,"an identified groom renders on consecutive frames");

    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
