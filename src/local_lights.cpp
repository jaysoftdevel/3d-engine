#include "internal.hpp"
#include "frontier/detail/light_bounds.hpp"
namespace rf::gfx {
void Renderer::Impl::uploadLights() {
    lightRects.clear();
    lightUpload.clear();
    auto &data = lightUpload;
    constexpr unsigned lightTexels=6;
    data.reserve(lights.size()*lightTexels);
    for (size_t i = 0; i < lights.size(); i++) {
        auto &l = lights[i];
        auto d = normalized(l.direction);
        data.push_back({l.position.x, l.position.y, l.position.z, l.radius});
        data.push_back({l.color.r, l.color.g, l.color.b, l.intensity});
        data.push_back({d.x, d.y, d.z, std::cos(l.outerCone)});
        const unsigned flags=unsigned(l.type==LightType::Spot)+2u*unsigned(dot(l.sourceSpan,l.sourceSpan)>1e-8f);
        data.push_back({std::cos(l.innerCone),float(flags),float(l.falloff==LightFalloff::InverseSquare),l.sourceRadiusMetres});
        data.push_back({l.sourceSpan.x,l.sourceSpan.y,l.sourceSpan.z,l.contactShadowReach});
        data.push_back({l.sourceCrossSpan.x,l.sourceCrossSpan.y,l.sourceCrossSpan.z,l.fogScattering});
        const auto [center,radius]=l.type==LightType::Spot?
            detail::spotInfluence(l.position,d,l.radius,l.outerCone):std::pair{l.position,l.radius};
        auto p = transformPoint(view, center);
        float z = -p.z;
        const float reach=camera.farPlane>0?camera.farPlane:settings().viewDistance;
        if (z + radius < camera.nearPlane || z - radius > reach)
            continue;
        std::array<float,4> bounds;
        if(!detail::lightBounds(p,radius,camera.nearPlane,projection.m[0],projection.m[5],bounds,-projection.m[8],-projection.m[9]))continue;
        lightRects.push_back({unsigned(i),bounds,z-radius,z+radius});
    }

    // Godot Forward+ indexes light candidates by a screen tile and view-depth
    // slice. JSD uses logarithmic slices and a compact contiguous list per cluster.
    const bool clustered=!compactScene && !probeCapture && lightRects.size()>3;
    lightGridShift=clustered?5:4;
    lightGridSlices=clustered?16:1;
    lightGridNear=std::max(camera.nearPlane,1.f);
    const float far=camera.farPlane>0?camera.farPlane:settings().viewDistance;
    const auto listLimit=std::size_t(std::max(65536,maxLightListTexels));
    const unsigned perClusterLimit=restirActive()?512u:128u;
    const auto cellCount=[&] {
        const int edge=1<<lightGridShift;
        lightGridWidth=(width+edge-1)/edge;
        lightGridHeight=(height+edge-1)/edge;
        lightGridDepthScale=float(lightGridSlices)/std::log2(std::max(far/lightGridNear,1.01f));
        return std::size_t(lightGridWidth)*lightGridHeight*lightGridSlices;
    };
    const auto visitClusters=[&](auto&& visit) {
        const float inverseTile=1.f/float(1<<lightGridShift);
        const auto tile=[&](float coordinate,int extent,int count) {
            return std::clamp(int((coordinate+1.f)*.5f*float(extent)*inverseTile),0,count-1);
        };
        const auto slice=[&](float depth) {
            return std::clamp(int(std::log2(std::max(depth,lightGridNear)/lightGridNear)*lightGridDepthScale),
                0,lightGridSlices-1);
        };
        for (const auto& bounds:lightRects) {
            const auto& s=bounds.screen;
            const int x0=tile(s[0],width,lightGridWidth),x1=tile(s[2],width,lightGridWidth);
            const int y0=tile(s[1],height,lightGridHeight),y1=tile(s[3],height,lightGridHeight);
            const int z0=slice(bounds.nearDepth),z1=slice(bounds.farDepth);
            for (int z=z0;z<=z1;++z) for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
                const auto cell=(std::size_t(z)*lightGridHeight+y)*lightGridWidth+x;
                visit(lightRanges[cell],bounds.light);
            }
        }
    };
    std::size_t count=0;
    unsigned capacity=perClusterLimit;
    for (;;) {
        const auto cells=cellCount();
        if (cells>listLimit) {
            if (lightGridSlices>1) lightGridSlices/=2;
            else ++lightGridShift;
            continue;
        }
        lightRanges.assign(cells,{0,0});
        stats.lightTileOverflows=0;
        count=0;
        visitClusters([&](auto& range,unsigned) {
            if (range[1]<capacity) { ++range[1];++count; }
            else ++stats.lightTileOverflows;
        });
        if (count<=listLimit) break;
        // Stay within texture-buffer limits, before submitting the light lists.
        if (lightGridSlices>1) lightGridSlices/=2;
        else if (lightGridShift<7) ++lightGridShift;
        else capacity=std::min(perClusterLimit,static_cast<unsigned>(listLimit/cells));
    }
    unsigned offset=0;
    stats.maxLightsPerCluster=0;
    for (auto& range:lightRanges) {
        stats.maxLightsPerCluster=std::max(stats.maxLightsPerCluster,range[1]);
        range[0]=offset;
        offset+=range[1];
        range[1]=0;
    }
    lightIndices.resize(std::max(std::size_t{1},count));
    visitClusters([&](auto& range,unsigned light) {
        if (range[1]<capacity) lightIndices[range[0]+range[1]++]=light;
    });
    stats.lightClusterDepthSlices=static_cast<unsigned>(lightGridSlices);
    stats.lightClusters=static_cast<unsigned>(lightRanges.size());
    stats.lightTileReferences=static_cast<unsigned>(count);
    if (!probeCapture) {
        previousReservoirLightCount=0;
        if (restirActive() && samplesDirectLights()) {
            std::map<ReservoirLight,int> index;
            std::vector<ReservoirLight> current;
            current.reserve(lights.size());
            for (const auto& light:lights) {
                const ReservoirLight key{light.shadowId,light.shadowId?std::array<float,3>{}:
                    std::array{light.position.x,light.position.y,light.position.z},light.type};
                auto [it,inserted]=index.try_emplace(key,int(current.size()));
                if (!inserted) it->second=-1; // An ambiguous identity should be sampled afresh.
                current.push_back(key);
            }
            if (historyValid) {
                previousReservoirLightCount=unsigned(reservoirLights.size());
                for (const auto& light:reservoirLights) {
                    const auto found=index.find(light);
                    const int mapped=found==index.end()?-1:found->second;
                    data.push_back({float(mapped),0.f,0.f,0.f});
                    if (mapped>=0) ++stats.reservoirLightsRemapped;
                }
            }
            reservoirLights=std::move(current);
        } else reservoirLights.clear();
    }
    auto &ranges = lightRanges;
    auto &indices = lightIndices;
    if (data.empty())
        data.resize(lightTexels);
    auto upload = [&](unsigned buffer, unsigned texture, unsigned format, const void *p, size_t size) {
        gl.BindBuffer(0x8C2A, buffer);
        gl.BufferData(0x8C2A, size, p, vl::GL_STREAM_DRAW);
        gl.BindTexture(0x8C2A, texture);
        gl.TexBuffer(0x8C2A, format, buffer);
    };
    upload(lightDataBuffer, lightDataTexture, 0x8814, data.data(), data.size() * sizeof(data[0]));
    upload(lightGridBuffer, lightGridTexture, 0x823C, ranges.data(), ranges.size() * sizeof(ranges[0]));
    upload(lightIndexBuffer, lightIndexTexture, 0x8236, indices.data(), indices.size() * sizeof(indices[0]));
    stats.localLights = static_cast<unsigned>(lights.size());
}
} // namespace rf::gfx
