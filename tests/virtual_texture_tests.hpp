#pragma once
#include <frontier/renderer.hpp>
#include <sstream>

template<class Check>
void virtualTextureGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto previous=renderer.settings().requested;
    auto settings=GraphicsSettings::minimal();
    settings.textureQuality=TextureQuality::High;
    renderer.setSettings(settings);
    PreparedMipChain prepared(8);
    for (unsigned level=0;level<prepared.size();++level)
        prepared[level].assign(std::size_t(128u>>level)*(128u>>level)*4,255);
    const auto small=renderer.stageTextureMips(128,128,prepared,true,true,32);
    check(renderer.textureDimensions(small)==std::pair{32,32},
          "authored mip chains upload the requested level during loading");
    renderer.destroyTexture(small);

    if (renderer.capabilities().gpuVirtualTexturing) {
        std::array<PreparedMipChain,3> maps;
        for (int width=256;width>=1;width/=2) {
            const std::array<unsigned char,4> base=width>32?
                std::array<unsigned char,4>{34,205,58,255}:std::array<unsigned char,4>{204,33,47,255};
            std::array colors{base,std::array<unsigned char,4>{128,128,255,255},
                std::array<unsigned char,4>{255,210,0,255}};
            for (unsigned index=0;index<maps.size();++index) {
                auto& level=maps[index].emplace_back(std::size_t(width)*width*4);
                for (std::size_t at=0;at<level.size();at+=4)
                    std::copy(colors[index].begin(),colors[index].end(),level.begin()+at);
            }
        }
        Material material;
        material.projection=TextureProjection::Triplanar;
        material.textureScale=.25f;
        material.virtualTexture=renderer.stageVirtualTexture(256,std::move(maps));
        Camera camera;
        camera.position={0,0,-4};
        camera.direction={0,0,1};
        Environment lighting;
        lighting.sunDirection={0.f,.42f,-.90f};
        lighting.ambientIntensity=.42f;
        lighting.fogDensity=0.f;
        const auto draw=[&] {
            renderer.begin(camera,lighting);
            renderer.primitive(Primitive::Box,{{0,0,0},{4,4,1},0},material);
            renderer.primitive(Primitive::Cylinder,{{-2.3f,0,-.5f},{1,2,1},0},material);
            renderer.end();
            renderer.check();
        };
        const auto snapshot=[&](float fraction) {
            std::ostringstream ppm;
            renderer.screenshot(ppm);
            const auto image=ppm.str();
            auto header=std::size_t(0);
            for (int eol=0;eol<3;++eol) header=image.find('\n',header)+1;
            const auto& stats=renderer.statistics();
            const auto offset=header+3u*((stats.outputHeight/2u)*stats.outputWidth+unsigned(stats.outputWidth*fraction));
            return std::pair{static_cast<unsigned char>(image[offset]),static_cast<unsigned char>(image[offset+1])};
        };
        draw();
        const auto tailed=snapshot(.50f);
        unsigned requested=0,uploaded=0,peak=0;
        for (int i=0;i<24;++i) {
            draw();
            const auto& stats=renderer.statistics();
            requested+=stats.virtualPageRequests;
            uploaded+=stats.virtualPageUploads;
            peak=std::max(peak,stats.virtualPageUploads);
        }
        const auto detailed=snapshot(.50f);
        check(tailed.first>tailed.second && detailed.second>detailed.first,
              "GPU feedback replaces the resident mip tail with detailed virtual texels");
        check(requested>0 && uploaded>0 && peak<=6 && renderer.statistics().virtualPages>=4,
              "visible virtual pages stream through a bounded physical cache");
        const auto cylinder=snapshot(.82f);
        check(cylinder.second>cylinder.first+15,
              "distinct virtual-material meshes retain their own depth geometry");
        renderer.destroyVirtualTexture(material.virtualTexture);
    }
    renderer.setSettings(previous);
}
