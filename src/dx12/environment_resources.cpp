#include "scene_state.hpp"
#include "resource_state.hpp"
#include "reflection_atlas.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace rf::gfx {

using namespace dx12;

namespace {
std::uint16_t packHalf(float value) {
    const auto bits=std::bit_cast<std::uint32_t>(std::min(65504.f,value));
    const int exponent=int((bits>>23)&255u)-127;
    const auto mantissa=bits&0x7fffffu;
    if (exponent<-25) return 0;
    if (exponent<-14) {
        const unsigned shift=unsigned(-exponent-1);
        const auto significand=mantissa|0x800000u;
        const auto half=significand>>shift;
        return static_cast<std::uint16_t>((significand+((1u<<(shift-1))-1u)+(half&1u))>>shift);
    }
    const auto rounded=(mantissa+0xfffu+((mantissa>>13)&1u))>>13;
    return static_cast<std::uint16_t>((unsigned(exponent+15)<<10)+rounded);
}
Mip packHdr(std::span<const float> rgb,unsigned width,unsigned height) {
    Mip mip{width,height,std::vector<unsigned char>(std::size_t(width)*height*8u)};
    for (std::size_t i=0;i<rgb.size()/3u;++i) {
        const std::uint16_t pixels[]{packHalf(rgb[i*3u]),packHalf(rgb[i*3u+1u]),packHalf(rgb[i*3u+2u]),0x3c00u};
        std::memcpy(mip.data.data()+i*8u,pixels,sizeof(pixels));
    }
    return mip;
}
std::vector<float> reduceHdr(std::span<const float> rgb,unsigned oldW,unsigned oldH,
                             unsigned newW,unsigned newH,float limit) {
    std::vector<float> result(std::size_t(newW)*newH*3u);
    for (unsigned y=0;y<newH;++y) {
        const unsigned y0=y*oldH/newH,y1=(y+1)*oldH/newH;
        for (unsigned x=0;x<newW;++x) {
            const unsigned x0=x*oldW/newW,x1=(x+1)*oldW/newW;
            std::array<double,3> sum{};
            for (unsigned v=y0;v<y1;++v) for (unsigned u=x0;u<x1;++u) {
                const auto offset=(std::size_t(v)*oldW+u)*3u;
                for (std::size_t channel=0;channel<sum.size();++channel)
                    sum[channel]+=std::min(rgb[offset+channel],limit);
            }
            const double pixelCount=double((x1-x0)*(y1-y0));
            const auto offset=(std::size_t(y)*newW+x)*3u;
            for (std::size_t channel=0;channel<sum.size();++channel)
                result[offset+channel]=static_cast<float>(sum[channel]/pixelCount);
        }
    }
    return result;
}
std::vector<Mip> hdrMips(unsigned width,unsigned height,std::span<const float> rgb,float highlightLimit,unsigned edge) {
    unsigned w=width,h=height;
    while (std::max(w,h)>edge) { w=std::max(1u,w/2); h=std::max(1u,h/2); }
    constexpr float unbounded=std::numeric_limits<float>::max();
    std::vector<Mip> levels;
    if (w==width && h==height) levels.push_back(packHdr(rgb,w,h));
    else levels.push_back(packHdr(reduceHdr(rgb,width,height,w,h,unbounded),w,h));
    if (w==1 && h==1) return levels;

    // Keep the visible sky's full range. Limit sun radiance once in the lighting mips.
    w=std::max(1u,w/2); h=std::max(1u,h/2);
    auto lighting=reduceHdr(rgb,width,height,w,h,highlightLimit>0.f?highlightLimit:unbounded);
    levels.push_back(packHdr(lighting,w,h));
    while (w>1 || h>1) {
        const unsigned nw=std::max(1u,w/2),nh=std::max(1u,h/2);
        lighting=reduceHdr(lighting,w,h,nw,nh,unbounded);
        levels.push_back(packHdr(lighting,nw,nh));
        w=nw;
        h=nh;
    }
    return levels;
}
}

EnvironmentId Renderer::createEnvironment(int width,int height,std::span<const float> rgb) {
    return createEnvironment(width,height,rgb,0.f);
}
EnvironmentId Renderer::createEnvironment(int width,int height,std::span<const float> rgb,float highlightLimit) {
    if (width<=0 || height<=0 || width>8192 || height>4096 || rgb.size()!=std::size_t(width)*std::size_t(height)*3 ||
        !std::isfinite(highlightLimit) || highlightLimit<0.f ||
        std::ranges::any_of(rgb,[](float value){return !std::isfinite(value) || value<0.f;}))
        throw std::invalid_argument("Invalid HDR environment");
    constexpr auto format=DXGI_FORMAT_R16G16B16A16_FLOAT;
    const int cap=std::clamp(impl->caps.maxTextureSize,1,4096);
    TextureMipSource source{hdrMips(unsigned(width),unsigned(height),rgb,highlightLimit,unsigned(cap)),
                            format,format,format,cap,0,false};
    Texture texture;
    finishImmediate(impl->gpu,texture,source,0);
    const TextureId image{impl->nextTexture++};
    impl->textures.emplace(image.value,std::move(texture));
    const EnvironmentId id{impl->nextEnvironment++};
    impl->environments.emplace(id.value,image);
    return id;
}
void Renderer::destroyEnvironment(EnvironmentId id) {
    if (const auto it=impl->environments.find(id.value);it!=impl->environments.end()) {
        destroyTexture(it->second);
        impl->environments.erase(it);
    }
}

void Renderer::setReflectionGeometry(std::span<const ReflectionBox> geometry) {
    auto atlas=dx12::bakeReflectionAtlas(geometry);
    dx12::BakedReflections next;
    if (!atlas.pixels.empty()) {
        constexpr auto rgba=DXGI_FORMAT_R8G8B8A8_UNORM;
        // Per-probe angular filtering is already baked. Whole-atlas mips would mix neighboring probes.
        std::vector<Mip> levels;
        levels.push_back({atlas.width,atlas.height,std::move(atlas.pixels)});
        TextureMipSource source{std::move(levels),rgba,rgba,rgba,int(std::max(atlas.width,atlas.height)),
            0,false};
        Texture texture;
        finishImmediate(impl->gpu,texture,source,0);
        const TextureId image{impl->nextTexture++};
        impl->textures.emplace(image.value,std::move(texture));
        next={image,atlas.originX,atlas.originZ,atlas.spacing,atlas.heightBase,atlas.heightRange,
            atlas.columns,atlas.rows};
    }
    if (impl->localReflections.image.value) destroyTexture(impl->localReflections.image);
    const bool changed=impl->localReflections.image.value || next.image.value;
    impl->localReflections=next;
    if (impl->caps.hardwareRayTracing) {
        auto& state=*impl->sceneState;
        state.dxrCity.replace(impl->gpu,geometry);
        const auto& settings=impl->report.effective;
        if (!geometry.empty() && (settings.worldRayReflections || settings.worldRayShadows)) {
            state.prepareConfiguredPipelines(settings);
            if (impl->caps.vendorUpscaling || impl->caps.fsr2Available) state.prepareDlssPipelines();
        }
    }
    if (changed) resetHistory(false);
}

} // namespace rf::gfx
