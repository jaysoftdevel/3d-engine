#include "resource_state.hpp"
#include "../stream_request_order.hpp"
#include "residency_budget.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <unordered_set>

namespace rf::gfx {

using namespace dx12;

void Renderer::preloadSceneResources(bool paced) {
    auto& i=*impl;
    if (i.observer && i.observer->recordOnly) return;
    i.streamResources(false,true,paced);
    i.gpu.submit(false);
}

void Renderer::Impl::streamResources(bool preloadMeshes,bool preloadView,bool paced) {
    auto& a=assets(*this);
    if (observer && observer->recordOnly) {
        a.meshRequests.clear();
        if (!preloadMeshes) {
            a.textureRequests.clear();
            ++a.frame;
        }
        return;
    }

    using Clock=std::chrono::steady_clock;
    const auto sample=gpu.updateMemoryStatistics(stats);
    if (sample!=a.memorySampleId) {
        // Avoid spending the same free space again in every frame between
        // DXGI samples. Each sample grants one cache size until refreshed.
        a.memorySampleId=sample;
        a.meshBytesAtMemorySample=a.residentMeshBytes;
        a.mipBytesAtMemorySample=a.refinedMipBytes;
    }
    const auto policy=residencyBudget(caps.dedicatedVideoMemoryBytes,stats.gpuMemoryBudgetBytes,
        stats.gpuMemoryUsageBytes,a.meshBytesAtMemorySample,a.mipBytesAtMemorySample,
        caps.nvidiaAdapter,caps.unifiedMemory);
    const auto& limits=policy.limits;
    const auto meshLimit=limits.meshes;
    const bool copyPressure=gpu.recentQueueWait();
    const auto textureBudget=copyPressure?detail::StreamingBudget{}.directMipUpload:limits.directMipUpload;
    stats.streamMeshLimitBytes=meshLimit;
    stats.streamMipLimitBytes=limits.textureDetail;
    // Create the queue during preload when available, before the first
    // high-speed read-ahead request has to use it.
    if (limits.copyMipUpload) a.copyQueue.initialize(*gpu.device());
    stats.textureCopyQueueReady=a.copyQueue.ready();
    const bool profiling=report.effective.gpuProfiling;
    const double queueBefore=profiling?gpu.queueWaitMilliseconds():0.;
    // Let workers pack the visible uploads while geometry is being decoded.
    // The usual nonblocking collect below picks up any that finish in time.
    if (preloadView && paced && environment.inspectionStage>=InspectionStage::Surface &&
        !a.meshRequests.empty() && a.preparedTextures.pending())
        a.preparedTextures.collect(a.frame);
    const auto meshStarted=(!preloadMeshes || profiling)?Clock::now():Clock::time_point{};
    const auto meshDeadline=meshStarted+std::chrono::microseconds(2500);
    constexpr unsigned meshAllocationsPerFrame=96;
    unsigned uploadedMeshes=0;
    const bool driving=!preloadMeshes && !preloadView;
    bool immediate=false;
    for (const auto& draw:draws)
        if (const auto found=a.meshes.find(draw.mesh.value);found!=a.meshes.end()) {
            auto& source=found->second;
            source.drawFrame=a.frame;
            if (!source.residency.id) immediate=true;
            else if (source.requestedFrame!=a.frame) {
                source.requestedFrame=a.frame;
                a.residentMeshes.use(source.residency,draw.mesh.value,a.frame,source.bytes());
            }
        }
    const float uploadInterval=copyPressure || policy.pressure?1.f/60.f:environment.deltaSeconds;
    const bool minimal=report.effective.textureQuality==TextureQuality::Lowest;
    const auto meshBudget=copyPressure || minimal?detail::StreamingBudget{}.meshUpload:limits.meshUpload;
    // Keep a loading slice within the 48 MiB upload arena alongside the visible texture lane.
    const auto uploadBudget=preloadMeshes?meshLimit:preloadView?std::min(meshBudget*3u,24u*detail::streamMiB):
        detail::uploadBudgetForFrame(meshBudget,uploadInterval);
    auto& meshBytes=a.residentMeshBytes;
    const auto releaseMesh=[&](unsigned id) {
        auto it=meshes.find(id);
        retireMesh(gpu,geometryPages,it->second);
        meshes.erase(it);
    };
    const auto evictions=evictionAllowance(driving,policy.pressure,immediate);
    unsigned meshEvictions=evictions.meshes;
    const auto makeMeshRoom=[&](std::size_t bytes) {
        // No victim collection or comparison sort. The current frame's
        // draw and read-ahead requests occupy the protected end of the list.
        if (bytes && bytes>remainingBytes(meshLimit,a.residentMeshes.pinned(a.frame))) return false;
        while (meshBytes+bytes>meshLimit && meshEvictions) {
            const unsigned id=a.residentMeshes.victim(a.frame);
            if (!id) break;
            auto& victim=a.meshes.at(id);
            const auto used=victim.bytes();
            releaseMesh(id);
            a.residentMeshes.remove(victim.residency,used);
            meshBytes-=used;
            --meshEvictions;
        }
        return meshBytes+bytes<=meshLimit;
    };
    if (policy.pressure && !preloadMeshes && !preloadView) makeMeshRoom(0u);
    std::erase_if(a.meshRequests,[&](unsigned id){return !a.meshes.contains(id) || meshes.contains(id);});
    sortMeshRequests(a.meshRequests,a.meshRequestPriorities,[&](unsigned id) {
        return a.meshes.at(id).distance;
    });
    if (!preloadMeshes) a.meshArchive.prime(a.meshRequests,[&](unsigned id)->const auto& {
        return a.meshes.at(id).backing;
    });
    stats.pendingStreamedMeshes=static_cast<unsigned>(a.meshRequests.size());
    for (const auto id:a.meshRequests) {
        if (stats.meshUploadBytes>=uploadBudget) break;
        // The byte budget alone admits many small committed-resource allocations in a driving
        // frame. Keep making progress on eligible requests even if the driver or scan was slow.
        // Yield to the loading camera between passes. Explicit mesh lists
        // still finish synchronously, including offline captures.
        if (!preloadMeshes && (!preloadView || paced) && uploadedMeshes>=2u &&
            ((!preloadView && uploadedMeshes>=meshAllocationsPerFrame) || Clock::now()>=meshDeadline)) break;
        auto& source=a.meshes.at(id);
        const auto bytes=source.bytes();
        if (bytes>uploadBudget-stats.meshUploadBytes) continue;
        // Proxies and predicted meshes can remain queued until decoded.
        // A submitted draw without a fallback keeps its same-frame path.
        if (driving && source.drawFrame!=a.frame && !a.meshArchive.ready(source.backing)) continue;
        if (!makeMeshRoom(bytes)) continue;
        meshes.emplace(id,uploadMesh(gpu,geometryPages,source,a.meshArchive));
        a.residentMeshes.use(source.residency,id,a.frame,bytes);
        meshBytes+=bytes;
        stats.meshUploadBytes+=bytes;
        ++uploadedMeshes;
        --stats.pendingStreamedMeshes;
    }
    stats.streamedMeshBytes=meshBytes;
    stats.streamedMeshes=static_cast<unsigned>(a.residentMeshes.size());
    if (preloadMeshes) {
        std::erase_if(a.meshRequests,[&](unsigned id) { return meshes.contains(id); });
    } else a.meshRequests.clear();
    if (profiling) stats.meshStreamingCpuMilliseconds+=
        std::chrono::duration<double,std::milli>(Clock::now()-meshStarted).count();

    // Preserve the texture queue and frame stamp across an immediate mesh
    // warm-up, including car parts requested during city submission.
    if (preloadMeshes) return;
    if (environment.inspectionStage<InspectionStage::Surface) {
        // Finish already issued copies when texture processing resumes.
        // Geometry still advances through the normal, budgeted upload path.
        a.textureRequests.clear();
        ++a.frame;
        return;
    }
    a.preparedTextures.collect(a.frame);
    stats.texturePreparedRamBytes=a.preparedTextures.bytes();
    stats.texturePreparedPending=a.preparedTextures.pending();
    const int cap=std::min(caps.maxTextureSize,textureEdgeLimit(report.effective.textureQuality));
    const auto resident=[&](unsigned id) { return a.textures.at(id).residentTop; };
    const auto lookup=[&](unsigned id) {
        const auto found=a.textures.find(id);
        return found==a.textures.end()?nullptr:&found->second.demand;
    };
    if (!preloadView && !policy.pressure && !copyPressure)
        detail::retainTextureForecasts(a.textureRequestQueues,a.textureRequests,a.frame,lookup,resident);
    const auto desiredTop=[&](const TextureMipSource& source) {
        return std::max(mipForEdge(source,cap),source.demand.level);
    };
    const auto cancelPending=[&](auto& pending) {
        gpu.retire(std::move(pending->resource));
        pending.reset();
    };
    // Offline captures need the copy boundary immediately. A live loader
    // polls completed fences and keeps drawing while the rest are in flight.
    if (preloadView && !paced) a.copyQueue.wait();
    a.copyQueue.collect(a.completedCopies);
    for (auto& finished:a.completedCopies) {
        a.copyingTextures.erase(finished.id);
        const auto found=a.textures.find(finished.id);
        if (found==a.textures.end()) continue;
        auto& source=found->second;
        if (source.residentTop!=finished.oldTop || finished.top<mipForEdge(source,cap) ||
            a.frame-source.demand.frame>30u) continue;
        // COPY work has finished and the replacement is back in COMMON.
        // Join the existing low mips in the direct list before any draw sees it.
        gpu.transition(finished.texture.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
        auto& current=textures.at(finished.id);
        copyMipTail(gpu,current,*finished.texture.Get(),finished.oldTop,finished.top,static_cast<int>(source.levels.size()));
        if (preloadView) source.mipReveal={};
        else source.mipReveal.promote(finished.oldTop-finished.top);
        publishTexture(gpu,current,std::move(finished.texture),source,finished.top,source.mipReveal.minLod());
        source.residentTop=finished.top;
        ++stats.copyMipPublished;
    }
    a.completedCopies.clear();
    for (auto& pending:a.pendingTextures) if (pending) {
        const auto found=a.textures.find(pending->id);
        if (found==a.textures.end() || mipForEdge(found->second,cap)>pending->top) {
            cancelPending(pending);
            continue;
        }
        if (found->second.demand.frame==a.frame && desiredTop(found->second)<=pending->top)
            pending->requestedFrame=a.frame;
        // Turning the camera or renewing a sparse forecast need not discard rows
        // already submitted. Noncurrent partial textures never consume bandwidth.
        if (a.frame-pending->requestedFrame>(policy.pressure?2u:30u) ||
            (policy.pressure && found->second.demand.priority==TexturePriority::LookAhead)) cancelPending(pending);
    }
    const auto reduceTexture=[&](unsigned id,TextureMipSource& source,int top) {
        auto& current=textures.at(id);
        auto smaller=newTexture(gpu,source,top);
        copyMipTail(gpu,current,*smaller.Get(),source.residentTop,top,static_cast<int>(source.levels.size()));
        publishTexture(gpu,current,std::move(smaller),source,top);
        source.residentTop=top;
        source.mipReveal={};
    };
    std::size_t textureDetail=0;
    auto& disposableTextures=a.disposableTextures;
    disposableTextures.clear();
    bool textureVictimsSorted=false;
    std::size_t disposableTextureBytes=0;
    for (auto& [id,source]:a.textures) if (source.staged) {
        const int base=coarseTop(source,cap);
        const int allowed=mipForEdge(source,cap);
        if (source.residentTop<allowed) {
            for (auto& pending:a.pendingTextures)
                if (pending && pending->id==id) cancelPending(pending);
            reduceTexture(id,source,allowed);
        } else if (source.mipReveal.advanceFrame(environment.deltaSeconds,preloadView &&
            source.demand.frame==a.frame && source.demand.priority==TexturePriority::Visible)) {
            updateTextureViews(gpu,textures.at(id),source,source.mipReveal.minLod());
        }
        if (source.residentTop<base) {
            const auto refined=tailBytes(source,source.residentTop)-tailBytes(source,base);
            textureDetail+=refined;
            // Look-ahead mips must survive the travel time to the texture.
            // Keep inactive refinements until another request needs their space.
            if (source.demand.frame!=a.frame && !a.copyingTextures.contains(id) &&
                std::ranges::none_of(a.pendingTextures,[&](const auto& pending) { return pending && pending->id==id; })) {
                disposableTextures.push_back(id);
                disposableTextureBytes+=refined;
            }
        }
    }
    detail::orderTextureRequests(a.textureRequestQueues,a.textureRequests,a.frame,lookup,resident);
    unsigned mipEvictions=evictions.mips;
    const auto makeTextureRoom=[&](std::size_t added,std::size_t limit) {
        if (added && textureDetail+added>limit+disposableTextureBytes) return false;
        if (textureDetail+added>limit && !textureVictimsSorted) {
            orderForEviction(disposableTextures,mipEvictions,[&](unsigned x,unsigned y){
                const auto& left=a.textures.at(x);const auto& right=a.textures.at(y);
                return left.demand.frame==right.demand.frame?x<y:left.demand.frame>right.demand.frame;
            });
            textureVictimsSorted=true;
        }
        while (textureDetail+added>limit && !disposableTextures.empty() && mipEvictions) {
            --mipEvictions;
            const auto victim=disposableTextures.back();
            disposableTextures.pop_back();
            auto& other=a.textures.at(victim);
            const int to=coarseTop(other,cap);
            const auto reclaimed=tailBytes(other,other.residentTop)-tailBytes(other,to);
            textureDetail-=reclaimed;
            disposableTextureBytes-=reclaimed;
            reduceTexture(victim,other,to);
        }
        return textureDetail+added<=limit;
    };
    if (policy.pressure && !preloadView) makeTextureRoom(0u,limits.textureDetail);
    auto inFlight=a.copyQueue.pendingTextureBytes();
    auto allowance=copyAllowance(limits.copyMipUpload,a.copyQueue.pendingBatches(),inFlight,copyPressure);
    const auto work=copyWork(preloadView,paced,stats.textureCopyQueueReady,policy.pressure,copyPressure,
        allowance,a.textureRequestQueues[0].size(),a.textureRequestQueues[1].size());
    const auto availableDetail=[&] {
        auto bytes=remainingBytes(limits.textureDetail,inFlight);
        for (const auto& partial:a.pendingTextures) if (partial)
            bytes=remainingBytes(bytes,partial->textureBytes);
        return bytes;
    };
    const auto submitPrepared=[&] {
        const auto started=Clock::now();
        const bool forecast=work==CopyWork::Forecast;
        if (!copyPressure && gpu.recentQueueWait()) {
            if (!forecast) return;
            allowance=copyAllowance(limits.copyMipUpload,a.copyQueue.pendingBatches(),inFlight,true);
        }
        // Keep space for the priority DIRECT upload and its tail this slice.
        const auto room=remainingBytes(availableDetail(),textureDetail);
        const auto reserve=work==CopyWork::Loading?textureBudget*8u:0u;
        allowance.destinations=std::min(allowance.destinations,remainingBytes(room,reserve));
        unsigned promotions=0;
        std::size_t submitted=0;
        const auto& requests=a.textureRequestQueues[forecast?1u:0u];
        for (const auto& entry:requests) {
            if (promotions>=6u || allowance.upload<16u*1024u || !allowance.destinations ||
                ((promotions || !forecast) && Clock::now()-started>=std::chrono::microseconds(650))) break;
            const auto id=entry.second;
            auto& source=a.textures.at(id);
            if (a.copyingTextures.contains(id) || std::ranges::any_of(a.pendingTextures,[&](const auto& build) {
                return build && build->id==id;
            })) continue;
            const int oldTop=source.residentTop;
            int top=oldTop;
            std::size_t bytes=0;
            std::array<const PreparedTextureUpload*,D3D12_REQ_MIP_LEVELS> ready{};
            for (int level=oldTop-1;level>=desiredTop(source);--level) {
                const auto amount=source.levels[static_cast<std::size_t>(level)].view().size();
                const auto* upload=a.preparedTextures.get(id,level,a.frame);
                if (!upload || !allowance.fits(bytes+amount,tailBytes(source,level))) break;
                ready[static_cast<std::size_t>(oldTop-level-1)]=upload;
                bytes+=amount;
                top=level;
            }
            if (!copyCandidate(work,id==requests.front().second,oldTop,top,desiredTop(source),bytes)) continue;
            const auto size=tailBytes(source,top);
            if (!a.copyQueue.begin()) break;
            const auto count=static_cast<std::size_t>(oldTop-top);
            std::reverse(ready.begin(),ready.begin()+static_cast<std::ptrdiff_t>(count));
            auto texture=newTexture(gpu,source,top,D3D12_RESOURCE_STATE_COMMON);
            a.copyingTextures.insert(id);
            a.copyQueue.record({id,top,oldTop,bytes,size,std::move(texture)},std::span(ready).first(count));
            allowance.destinations-=size;
            allowance.upload-=bytes;
            submitted+=bytes;
            ++promotions;
        }
        a.copyQueue.submit();
        stats.copyMipUploadBytes+=submitted;
        stats.mipUploadBytes+=submitted;
        if (forecast) stats.lookAheadMipUploadBytes+=submitted;
        stats.texturePreparedUploadBytes+=submitted;
    };
    // A recorded destination stays private to COPY until collect() observes
    // its fence on a later pass. Reserve the entire destination, including
    // the mip tail. streamTexture skips this id and never advances residentTop
    // until the original publication path has joined that tail on DIRECT.
    const auto loadingBudget=textureBudget*6u;
    if (work==CopyWork::Loading && exceedsDirectSlice(a.textureRequestQueues[0],loadingBudget,[&](unsigned id) {
        const auto& source=a.textures.at(id);
        const auto goal=desiredTop(source);
        if (a.copyingTextures.contains(id) || goal>=source.residentTop) return std::size_t{};
        return tailBytes(source,goal)-tailBytes(source,source.residentTop);
    })) {
        submitPrepared();
        inFlight=a.copyQueue.pendingTextureBytes();
    }
    // Pace normal uploads as well as catch-up work. Each lane can make
    // progress even when the other hits a slow driver allocation.
    const auto deadline=preloadView && !paced?Clock::time_point::max():Clock::now()+detail::textureBurstCpuTime;
    std::array<unsigned,2> allocations{};
    bool burst=false;
    const auto missedDeadline=[&](unsigned lane) {
        if (!burst && !allocations[lane]) return false;
        return Clock::now()>=deadline || (burst && gpu.recentQueueWait());
    };
    const auto streamTexture=[&](unsigned id,unsigned lane,std::size_t& budget) {
        auto& source=a.textures.at(id);
        if (a.copyingTextures.contains(id)) return;
        const auto goal=detail::texturePromotionGoal(desiredTop(source),source.residentTop,
            mipForEdge(source,256),a.textureRequestQueues[lane].size(),source.demand.age(a.frame),
            preloadView || burst);
        const auto base=coarseTop(source,cap);
        const auto locatePending=[&]() -> std::optional<TextureBuild>& {
            for (auto& pending:a.pendingTextures)
                if (pending && pending->id==id) return pending;
            return a.pendingTextures[lane];
        };
        auto& pending=locatePending();
        const auto detailFor=[&](int level,std::size_t bytes) { return level<base?bytes:0u; };
        const auto publish=[&](ComPtr<ID3D12Resource> resource,int top,std::size_t added) {
            auto reveal=detail::MipReveal{};
            if (!preloadView) {
                reveal=source.mipReveal;
                reveal.promote(source.residentTop-top);
            }
            publishTexture(gpu,textures.at(id),std::move(resource),source,top,reveal.minLod());
            source.mipReveal=reveal;
            source.residentTop=top;
            textureDetail+=added;
        };
        while (budget && source.residentTop>goal && !missedDeadline(lane)) {
            const bool continuing=pending && pending->id==id;
            int newTop=source.residentTop-1;
            const auto& nextMip=source.levels[static_cast<std::size_t>(newTop)];
            auto uploadBytes=nextMip.view().size();
            // Give the CPU worker and copy queue a chance to deliver larger
            // predicted mips. Aged requests and visible textures can still
            // progress directly when the preparation queue is occupied.
            const auto detailLimit=availableDetail();
            const auto preferAsync=[&](int level,std::size_t bytes) {
                return work==CopyWork::Forecast && lane==1u && bytes>=256u*1024u && source.demand.age(a.frame)<12u &&
                    allowance.fits(bytes,tailBytes(source,level)) &&
                    tailBytes(source,level)<=remainingBytes(detailLimit,textureDetail);
            };
            if (!continuing && preferAsync(newTop,uploadBytes)) break;
            auto added=detailFor(newTop,uploadBytes);
            const unsigned allocationLimit=preloadView?loadingTextureAllocations:lane==0u?24u:8u;
            if (!continuing && allocations[lane]>=allocationLimit) break;
            if (!continuing && uploadBytes<=budget) {
                // Promote a complete group with one allocation, one tail copy and one publication.
                while (newTop>goal) {
                    const auto bytes=source.levels[static_cast<std::size_t>(newTop-1)].view().size();
                    const auto detail=detailFor(newTop-1,bytes);
                    // A tiny leading level must not drag a large forecast
                    // into the graphics list when COPY can upload it in parallel.
                    if (bytes>budget-uploadBytes || textureDetail+added+detail>detailLimit ||
                        preferAsync(newTop-1,bytes)) break;
                    --newTop;
                    uploadBytes+=bytes;
                    added+=detail;
                }
            }
            if (!continuing && uploadBytes>budget) {
                const auto rows=blockCompressed(source)?(nextMip.height+3u)/4u:nextMip.height;
                if (uploadBytes/rows>budget || (pending && pending->requestedFrame==a.frame)) break;
                // Idle partial work cannot block a new view that needs this lane.
                if (pending) cancelPending(pending);
            }
            // A partial destination reserves its whole chain, including the
            // copied tail, until publication. Never charge the same build twice.
            if (!continuing && !makeTextureRoom(uploadBytes>budget?tailBytes(source,newTop):added,
                availableDetail())) break;
            if (!continuing) {
                auto resource=newTexture(gpu,source,newTop);
                ++allocations[lane];
                copyMipTail(gpu,textures.at(id),*resource.Get(),source.residentTop,newTop,
                    static_cast<int>(source.levels.size()));
                if (uploadBytes<=budget) {
                    try {
                        std::array<const PreparedTextureUpload*,D3D12_REQ_MIP_LEVELS> prepared{};
                        std::size_t preparedBytes=0;
                        for (int level=newTop;level<source.residentTop;++level) {
                            const auto* upload=a.preparedTextures.get(id,level,a.frame);
                            prepared[static_cast<std::size_t>(level-newTop)]=upload;
                            if (upload) preparedBytes+=source.levels[static_cast<std::size_t>(level)].view().size();
                        }
                        const auto count=static_cast<std::size_t>(source.residentTop-newTop);
                        uploadMipGroup(gpu,source,newTop,source.residentTop,*resource.Get(),std::span(prepared).first(count));
                        stats.texturePreparedUploadBytes+=preparedBytes;
                    } catch (...) {
                        gpu.retire(std::move(resource));
                        throw;
                    }
                    budget-=uploadBytes;
                    stats.mipUploadBytes+=uploadBytes;
                    publish(std::move(resource),newTop,added);
                    continue;
                }
                const auto copy=rowsFor(gpu,*resource.Get(),0);
                pending.emplace(TextureBuild{id,newTop,0,std::move(resource),copy,a.frame,tailBytes(source,newTop)});
            }
            auto& build=*pending;
            const auto copy=build.copy;
            const auto* prepared=a.preparedTextures.get(id,newTop,a.frame);
            const auto remainingRows=copy.rows-build.copiedRows;
            auto rows=static_cast<UINT>(std::min<std::size_t>(remainingRows,budget/copy.rowBytes));
            if (prepared && rows>1u && rows<remainingRows &&
                copy.layout.Footprint.RowPitch%D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT!=0u)
                rows-=rows%2u; // Keep the next slice aligned to the prepared upload buffer.
            if (!rows) break;
            const bool prepacked=copyRows(gpu,nextMip,*build.resource.Get(),0,copy,build.copiedRows,rows,
                blockCompressed(source),prepared);
            const auto bytes=std::size_t(rows)*copy.rowBytes;
            if (prepacked) stats.texturePreparedUploadBytes+=bytes;
            budget-=bytes;
            stats.mipUploadBytes+=bytes;
            build.copiedRows+=rows;
            if (build.copiedRows<copy.rows) break;
            auto resource=std::move(build.resource);
            pending.reset();
            publish(std::move(resource),newTop,added);
            // A promotion may finish from the other lane after the material
            // enters the viewport. Further levels will use its current lane.
            if (&pending!=&a.pendingTextures[lane]) break;
        }
    };
    const auto streamLane=[&](unsigned lane,std::size_t budget) {
        // Finish a used partial resource first. Small complete requests can
        // still run in either lane even while a large texture is being built.
        unsigned resumed=0;
        for (auto& pending:a.pendingTextures) {
            if (!budget || missedDeadline(lane)) break;
            if (!pending) continue;
            const auto id=pending->id;
            const auto& source=a.textures.at(id);
            if (source.demand.frame!=a.frame || detail::textureQueue(source.demand.priority)!=lane ||
                desiredTop(source)>pending->top) continue;
            streamTexture(id,lane,budget);
            ++resumed;
        }
        for (const auto& entry:a.textureRequestQueues[lane]) {
            if (!budget || missedDeadline(lane)) break;
            const auto id=entry.second;
            if (resumed && std::ranges::any_of(a.pendingTextures,[&](const auto& pending) {
                return pending && pending->id==id; })) continue;
            streamTexture(id,lane,budget);
        }
    };
    if (preloadView) streamLane(0u,loadingBudget);
    else if (policy.pressure) streamLane(0u,textureBudget);
    else detail::shareTextureBudget(a.textureRequestQueues,detail::uploadBudgetForFrame(textureBudget,uploadInterval),
        stats,streamLane);
    if (!preloadView && !policy.pressure && !copyPressure) {
        const auto extra=detail::visibleTextureCatchup(a.textureRequestQueues,textureBudget,stats,
            deadline,a.frame,lookup,resident);
        if (extra) {
            burst=true;
            streamLane(0u,extra);
        }
    }
    if (work==CopyWork::Forecast || work==CopyWork::Remainder) submitPrepared();
    stats.copyMipInFlightBytes=a.copyQueue.pendingBytes();
    stats.copyMipInFlightTextures=a.copyQueue.pendingTextures();
    a.refinedMipBytes=stats.refinedMipBytes=textureDetail;
    detail::countPendingTextures(a.textureRequestQueues,a.frame,stats,
        [&](unsigned id)->auto& { return a.textures.at(id).demand; },resident);
    a.textureRequests.clear();
    ++a.frame;

    std::size_t textureBytes=0;
    for (const auto& [id,texture]:textures) {
        textureBytes+=texture.bytes;
        if (const auto it=a.textures.find(id);it!=a.textures.end() && blockCompressed(it->second))
            stats.compressedTextureBytes+=texture.bytes;
    }
    stats.textureBytes=static_cast<unsigned>(std::min(textureBytes,std::size_t(std::numeric_limits<unsigned>::max())));
    if (profiling) {
        stats.resourceStreamingCpuMilliseconds+=
            std::chrono::duration<double,std::milli>(Clock::now()-meshStarted).count();
        stats.uploadFenceWaitMilliseconds+=std::max(0.,gpu.queueWaitMilliseconds()-queueBefore);
    }
}

} // namespace rf::gfx
