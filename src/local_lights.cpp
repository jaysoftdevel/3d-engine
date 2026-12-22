#include "internal.hpp"
#include <cstring>
#include "frontier/detail/light_shape.hpp"
namespace rf::gfx {
void Renderer::Impl::uploadLights() {
    lightRects.clear();
    lightUpload.clear();
    auto &data = lightUpload;
    constexpr unsigned lightTexels=6;
    data.reserve(lights.size()*lightTexels);
    const float lightFar=camera.farPlane>0?camera.farPlane:settings().viewDistance;
    for (size_t i = 0; i < lights.size(); i++) {
        auto &l = lights[i];
        auto d = normalized(l.direction);
        data.push_back({l.position.x, l.position.y, l.position.z, l.radius});
        data.push_back({l.color.r, l.color.g, l.color.b, l.intensity});
        data.push_back({d.x, d.y, d.z, std::cos(l.outerCone)});
        data.push_back({std::cos(l.innerCone),float(detail::packedLightShape(l)),
            float(l.falloff==LightFalloff::InverseSquare),l.sourceRadiusMetres});
        data.push_back({l.sourceSpan.x,l.sourceSpan.y,l.sourceSpan.z,l.contactShadowReach});
        data.push_back({l.sourceCrossSpan.x,l.sourceCrossSpan.y,l.sourceCrossSpan.z,l.fogScattering});
        const auto position=transformPoint(view,l.position);
        const auto volume=l.type==LightType::Spot?
            detail::spotlightBounds(position,transformVector(view,d),l.radius,l.outerCone):
            VisibilityBounds{position,{l.radius,l.radius,l.radius}};
        if (const auto bounds=detail::projectLightVolume(unsigned(i),volume,projection,camera.nearPlane,lightFar,position,l.radius))
            lightRects.push_back(*bounds);
    }

    // Perspective W already supplies view depth in the compact forward pass.
    // Keep probes and orthographic views on a single depth layer.
    const bool clustered=!probeCapture && lightRects.size()>3 &&
        (!compactScene || (projection.m[11]==-1.f && projection.m[15]==0.f));
    const auto grid=detail::buildLightGrid(lightRects,unsigned(width),unsigned(height),clustered?5u:4u,
        clustered?12u:1u,false,std::size_t(std::max(65536,maxLightListTexels)),lightRanges,lightIndices,&projection);
    lightGridShift=int(grid.shift);
    lightGridWidth=int(grid.columns);
    lightGridHeight=int(grid.rows);
    lightGridSlices=int(grid.slices);
    stats.maxLightsPerCluster=grid.peakLights;
    stats.lightTileOverflows=0;
    stats.lightClusterDepthSlices=grid.slices;
    stats.lightClusters=static_cast<unsigned>(lightRanges.size());
    stats.lightTileReferences=static_cast<unsigned>(grid.references);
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
    auto& slot=lightStreams[probeCapture?3u:frameIndex%3u];
    bool discard=slot.busy;
    if (slot.fence) {
        const auto status=gl.ClientWaitSync(slot.fence,0,0);
        // Never block the context thread waiting for the previous contents.
        discard=status!=0x911A && status!=0x911C;
        gl.DeleteSync(slot.fence);
        slot.fence=nullptr;
    }
    slot.busy=true;
    const auto upload=[&](unsigned channel,unsigned format,const void *p,std::size_t size) {
        gl.BindBuffer(0x8C2A,slot.buffers[channel]);
        auto& capacity=slot.capacity[channel];
        // Keep the high-water mark in small pages. Avoid keeping an unusually
        // large grid resident after returning to a much smaller view.
        constexpr std::size_t page=16384;
        const auto needed=std::max(page,((size+page-1)/page)*page);
        if (capacity<needed || (capacity>8*needed && capacity>1024*1024) || discard) {
            capacity=needed;
            gl.BufferData(0x8C2A,capacity,nullptr,vl::GL_STREAM_DRAW);
            gl.BindTexture(0x8C2A,slot.textures[channel]);
            gl.TexBuffer(0x8C2A,format,slot.buffers[channel]);
        }
        // This storage is new or its final consumer's fence has signalled.
        // A regular sub-data update can still flush queued draws on some
        // drivers. Stream directly into the unused store when possible.
        if (size) {
            constexpr unsigned write=0x0002,unsynchronized=0x0020;
            void* mapped=caps.instanceStreaming ?
                gl.MapBufferRange(0x8C2A,0,size,write|unsynchronized):nullptr;
            if (mapped) {
                std::memcpy(mapped,p,size);
                if (!gl.UnmapBuffer(0x8C2A)) {
                    // The driver invalidated this store. Recreate it before use.
                    gl.BufferData(0x8C2A,capacity,nullptr,vl::GL_STREAM_DRAW);
                    gl.BufferSubData(0x8C2A,0,size,p);
                }
            } else gl.BufferSubData(0x8C2A,0,size,p);
        }
        return slot.textures[channel];
    };
    lightDataTexture=upload(0,0x8814,data.data(),data.size()*sizeof(data[0]));
    lightGridTexture=upload(1,0x823C,ranges.data(),ranges.size()*sizeof(ranges[0]));
    lightIndexTexture=upload(2,0x8236,indices.data(),indices.size()*sizeof(indices[0]));
    stats.localLights = static_cast<unsigned>(lights.size());
}
} // namespace rf::gfx
