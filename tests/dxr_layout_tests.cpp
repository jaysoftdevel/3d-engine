#include "../src/dx12/dxr_layout.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace rf::gfx;
using rf::V3;
namespace ray = dx12::ray_layout;

void require(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}

V3 corner(unsigned index) {
    require(index<8,"cube index outside the vertex buffer");
    const auto offset=3u*index;
    return {ray::cube[offset],ray::cube[offset+1],ray::cube[offset+2]};
}

void cubeMesh() {
    static_assert(ray::cube.size()==24 && ray::triangles.size()==36);
    unsigned corners=0;
    for (unsigned i=0;i<8;++i) {
        const auto p=corner(i);
        require(std::abs(p.x)==1 && std::abs(p.y)==1 && std::abs(p.z)==1,
            "hit normals assume an origin-centred unit cube");
        corners|=1u<<((p.x>0?1u:0u)|(p.y>0?2u:0u)|(p.z>0?4u:0u));
    }
    require(corners==255u,"cube is missing a corner");
    unsigned edges[8][8]{};
    for (unsigned i=0;i<ray::triangles.size();i+=3) {
        const auto a=ray::triangles[i],b=ray::triangles[i+1],c=ray::triangles[i+2];
        const auto normal=cross(corner(b)-corner(a),corner(c)-corner(a));
        require(dot(normal,normal)==16.f && dot(normal,corner(a))==4.f,
            "cube triangle must cover half a face and wind outwards");
        ++edges[a][b];
        ++edges[b][c];
        ++edges[c][a];
    }
    for (unsigned a=0;a<8;++a) for (unsigned b=0;b<8;++b)
        require(edges[a][b]<=1 && edges[a][b]==edges[b][a],"open or overlapping cube triangles");
}

void cityInstances() {
    static_assert(sizeof(ray::Material)==32 && offsetof(ray::Material,emission)==16);
    ReflectionBox box;
    box.center={132.f,8.5f,-71.25f};
    box.halfExtent={2.25f,23.f,6.5f};
    for (float yaw:{0.f,rf::pi*.5f,-rf::pi*.5f,.618f,-2.61f}) {
        box.yaw=yaw;
        float m[3][4]{};
        ray::transform(m,box);
        for (unsigned i=0;i<8;++i) {
            const auto v=corner(i),h=box.halfExtent;
            const auto row=[&](unsigned j) {
                return m[j][0]*v.x+m[j][1]*v.y+m[j][2]*v.z+m[j][3];
            };
            const V3 world{row(0),row(1),row(2)};
            const auto expected=box.center+rf::rotate({v.x*h.x,v.y*h.y,v.z*h.z},yaw);
            require(distance(world,expected)<.00004f,"DXR instance differs from the city transform");
        }
    }
    box.halfExtent={.5f,.5f,.5f};
    require(ray::mask(box)==3u,"building excluded from reflection or shadow rays");
    for (auto axis:{&V3::x,&V3::y,&V3::z}) {
        auto fixture=box;
        fixture.halfExtent.*axis=.49f;
        require(ray::mask(fixture)==1u,"thin fixture must reflect without casting a solid shadow");
    }
    box.color={.13f,.24f,.37f,.91f};
    box.nightEmission={1.4f,.42f,.17f,.93f};
    for (const auto& [windows,roughness]:std::array{std::pair{0.f,.78f},std::pair{.5f,.42f},std::pair{1.f,.22f}}) {
        box.litWindows=windows;
        const auto material=ray::surface(box);
        const auto& base=material.base;
        require(base[0]==.13f && base[1]==.24f && base[2]==.37f && std::abs(base[3]-roughness)<.00001f,
            "linear city albedo or glazing roughness lost");
        require(material.emission==std::array{1.4f,.42f,.17f,windows},"night emission or lit-window coverage lost");
    }
}

Capabilities capableDevice() {
    Capabilities c;
    c.nativeDirect3D12=c.hardwareRayTracing=c.bindlessTextures=true;
    c.rayTracingTier=11;
    c.shaderModel=0x66;
    c.maxTextureSize=16384;
    c.maxFragmentTextureUnits=16; // OpenGL texture unit limits do not apply to DXR.
    return c;
}

void raySettings() {
    const auto device=capableDevice();
    require(ray::supportsQueries(device),"DXR 1.1 and SM 6.6 device rejected");
    auto options=GraphicsSettings::max();
    const auto check=[&](const Capabilities& caps,bool reflections,bool shadows) {
        const auto result=resolveSettings(options,caps);
        require(result.requested==options,"resolution overwrote requested settings");
        require(result.effective.worldRayReflections==reflections && result.effective.worldRayShadows==shadows,
            "effective ray settings disagree with the device or request");
    };
    for (bool reflections:{false,true}) for (bool shadows:{false,true}) {
        options.worldRayReflections=reflections;
        options.worldRayShadows=shadows;
        check(device,reflections,shadows);
    }
    const auto fallback=[&](const Capabilities& caps) {
        require(!ray::supportsQueries(caps),"incomplete DXR support accepted");
        check(caps,false,false);
        const auto raster=resolveSettings(options,caps).effective;
        require(raster.reflections==Quality::Ultra && raster.shadows==Quality::Ultra,
            "DXR fallback lost raster reflections or sun maps");
    };
    auto limited=device;
    limited.rayTracingTier=10;
    fallback(limited);
    limited=device;
    limited.shaderModel=0x65;
    fallback(limited);
    limited=device;
    limited.hardwareRayTracing=false;
    fallback(limited);
    limited=device;
    limited.bindlessTextures=false;
    fallback(limited);
    limited=device;
    limited.nativeDirect3D11=true;
    require(!ray::supportsQueries(limited),"compatibility renderer selected DXR");
    limited=device;
    limited.shaderModel=0x6a;
    require(ray::supportsQueries(limited),"newer shader model lost support for inline queries");
    limited.nativeDirect3D12=false;
    require(!ray::supportsQueries(limited),"OpenGL device selected DXR");
    check(limited,true,false);
    limited.maxFragmentTextureUnits=19;
    check(limited,true,true);
    limited.nativeDirect3D11=true;
    check(limited,false,false);
    options.wireframe=true;
    check(device,false,false);
    options.wireframe=false;
    options.reflections=Quality::Off;
    check(device,false,true);
    options.reflections=Quality::Ultra;
    options.shadows=Quality::Off;
    check(device,true,false);
}

void temporalQuality() {
    auto options=GraphicsSettings::max();
    options.renderScale=2.f/3.f;
    options.upscaler=Upscaler::Temporal;
    options.worldRayReflections=options.worldRayShadows=true;
    std::stringstream saved;
    writeSettings(saved,options);
    GraphicsSettings restored;
    std::string error;
    require(readSettings(saved,restored,error),"failed to reload Max settings");
    auto device=capableDevice();
    const auto active=resolveSettings(restored,device).effective;
    const auto eligible=[](const GraphicsSettings& s) { return ray::requestQuality(s,true,true); };
    require(active.worldRayReflections && active.worldRayShadows && eligible(active),
        "Max ray settings or DLSS Quality scale did not survive reload");
    require(!ray::requestQuality(active,false,true) && !ray::requestQuality(active,true,false),
        "DLSS selected without the runtime or temporal reconstruction");
    for (float scale:{1.f,.75f,.5f,std::numeric_limits<float>::quiet_NaN()}) {
        auto changed=active;
        changed.renderScale=scale;
        require(!eligible(changed),"DLSS Quality overrode a different input scale");
    }
    auto changed=active;
    changed.wireframe=true;
    require(!eligible(changed),"wireframe selected DLSS");
    changed=active;
    changed.antiAliasing=AntiAliasing::FXAA;
    require(!eligible(changed),"non-temporal AA selected DLSS");
    changed=active;
    changed.upscaler=Upscaler::Spatial;
    require(!eligible(changed),"spatial upscale selected DLSS");
    device.maxTextureSize=2048;
    require(!eligible(resolveSettings(restored,device).effective),"reduced texture tier selected DLSS");
}
}

int main() try {
    cubeMesh();
    cityInstances();
    raySettings();
    temporalQuality();
    std::cout<<"DXR city geometry, materials, capability resolution and DLSS eligibility passed\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
