#pragma once

#include <frontier/frontier.hpp>
#include "../src/surface_damage.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace rf::gfx {

template<class Check> void surfaceDamageUnitTests(const Check& check) {
    const SurfaceMark contact{{},{0,0,.37f},{1,0,0},1.f,0.f};
    const SurfaceMark crush{{},{0,0,.37f},{1,0,0},1.f,0.f,1.f};
    const V3 outsideContact{1.3f,0,0};
    const auto contactPoint=deformSurfacePoint(outsideContact,std::span(&contact,1));
    const auto crushPoint=deformSurfacePoint(outsideContact,std::span(&crush,1));
    check(contactPoint.z==0.f && crushPoint.z>.06f,
        "A structural crease deforms the panel beyond the contact dent");
    const auto center=deformSurfacePoint({},std::span(&crush,1));
    check(std::abs(center.z-.37f*1.28f)<1e-6f,"The fold has a bounded peak displacement");
    const std::array marks{crush,SurfaceMark{{.37f,.2f,0},{.21f,-.09f,.12f},{.4f,1,0},.8f,.3f,.8f}};
    const auto bounds=detail::surfaceMarkBounds(marks);
    bool insideBounds=true;
    for (int x=-9;x<=9;++x) for (int y=-7;y<=7;++y) for (int z=-3;z<=3;++z) {
        const V3 point{x*.2f,y*.2f,z*.2f};
        insideBounds &= length(deformSurfacePoint(point,marks)-point)<=bounds.padding+.0001f;
    }
    check(insideBounds,"Overlapping folds stay within the registered culling bounds");
    const auto transform=compose({.4f,.3f,-.7f},{0,.3826834f,0,.9238795f});
    auto inPart=marks;
    for (auto& mark:inPart) {
        mark.center=transformPoint(transform,mark.center);
        mark.offset=transformVector(transform,mark.offset);
        mark.travel=transformVector(transform,mark.travel);
    }
    const V3 point{.46f,.18f,.31f};
    check(length(deformSurfacePoint(transformPoint(transform,point),inPart)-
            transformPoint(transform,deformSurfacePoint(point,marks)))<1e-5f,
        "A seam shared by transformed parts follows the same deformation");
    check(detail::surfaceMarkBounds(std::span(&contact,1)).stamp!=
            detail::surfaceMarkBounds(std::span(&crush,1)).stamp,
        "A change in fold strength invalidates a cached shadow");
    auto invalid=crush;
    invalid.crumple=1.1f;
    bool rejected=false;
    try { detail::surfaceMarkBounds(std::span(&invalid,1)); }
    catch (const std::invalid_argument&) { rejected=true; }
    check(rejected,"Invalid fold strength is rejected before upload");
}

template<class Check> void surfaceDamageGraphicsTests(Platform& platform,const Check& check) {
    auto settings=GraphicsSettings::minimal();
    settings.shadows=Quality::Low;
    settings.textureQuality=TextureQuality::Medium;
    RendererStartup startup;
    startup.warmup=ShaderWarmup::Configured;
    Renderer renderer(platform,settings,startup);
    const std::array marks{
        SurfaceMark{{-.14f,-.02f,0},{.31f,-.14f,.22f},{1,0,.2f},1.f,0.f,1.f},
        SurfaceMark{{.46f,.27f,0},{.12f,.09f,-.25f},{0,1,.15f},.84f,0.f,.85f}};
    const auto mesh=[&](bool baked) {
        constexpr unsigned steps=28;
        std::vector<Vertex> vertices;
        vertices.reserve(steps*steps*6);
        for (unsigned y=0;y<steps;++y) for (unsigned x=0;x<steps;++x) {
            for (const auto offset:std::array<std::array<unsigned,2>,6>{{{0,0},{0,1},{1,1},{0,0},{1,1},{1,0}}}) {
                const V3 point{-1.45f+2.9f*float(x+offset[0])/steps,-.79f+1.58f*float(y+offset[1])/steps,0};
                V3 position=point,normal{0,0,-1};
                if (baked) {
                    constexpr V3 dx{.001f,0,0},dy{0,.001f,0};
                    position=deformSurfacePoint(point,marks);
                    const auto right=(deformSurfacePoint(point+dx,marks)-deformSurfacePoint(point-dx,marks))/.002f;
                    const auto up=(deformSurfacePoint(point+dy,marks)-deformSurfacePoint(point-dy,marks))/.002f;
                    const auto bent=cross(up,right);
                    if (dot(bent,bent)>1e-10f) normal=normalized(bent);
                }
                vertices.push_back({position,normal,{1,1,1,1}});
            }
        }
        return renderer.createMesh(vertices);
    };
    const auto original=mesh(false),reference=mesh(true);
    Environment room;
    room.sunDirection=normalized(V3{-.55f,.81f,-.43f});
    room.sunIntensity=2.f;
    room.ambientIntensity=.23f;
    room.shadowDistance=24.f;
    const V3 eye{2.35f,1.58f,-4.75f};
    const Camera camera{eye,normalized(V3{.04f,-.35f,.2f}-eye),49.f,.06f,std::nullopt};
    const auto render=[&](MeshId id,bool bend,bool shadowOnly) {
        renderer.resetHistory();
        renderer.begin(camera,room);
        Material floor;
        floor.castShadow=false;
        renderer.primitive(Primitive::Box,{{0,-.96f,0},{6,.3f,7}},floor);
        Draw panel{id,{},{}};
        panel.material.albedo={.46f,.12f,.06f,1};
        panel.material.doubleSided=true;
        panel.drawInCamera=!shadowOnly;
        if (bend) panel.surfaceDamage.marks=renderer.surfaceDamage(marks);
        renderer.submit(panel);
        renderer.end();
        renderer.check();
        auto pixels=renderer.captureRgba();
        platform.present();
        return pixels;
    };
    const auto different=[](const FramePixels& left,const FramePixels& right) {
        if (left.rgba.size()!=right.rgba.size()) throw std::runtime_error("Damage test frame size changed");
        std::size_t changed=0;
        for (std::size_t i=0;i<left.rgba.size();i+=4) {
            const int delta=std::max({std::abs(int(left.rgba[i])-right.rgba[i]),
                std::abs(int(left.rgba[i+1])-right.rgba[i+1]),std::abs(int(left.rgba[i+2])-right.rgba[i+2])});
            if (delta>12) ++changed;
        }
        return changed;
    };
    for (const bool shadowOnly:{false,true}) {
        const auto plain=render(original,false,shadowOnly);
        const auto damaged=render(original,true,shadowOnly);
        const auto baked=render(reference,false,shadowOnly);
        const auto shapeChange=different(plain,baked);
        check(shapeChange>30 && different(damaged,baked)<shapeChange/4,
            shadowOnly?"Damaged shadow-only geometry matches the baked fold":
                "Damaged vertices and normals match a baked structural fold");
    }
}

} // namespace rf::gfx
