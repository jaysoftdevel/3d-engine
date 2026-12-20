#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace rf::gfx::dx12 {

// A command signature can only describe one indexedness. Both layouts start
// with VBV slot 0. Indexed commands include an IBV. The final words are the
// root instance offset and the native DRAW[_INDEXED] arguments.
template<class VertexView,class IndexView> struct IndexedDraw {
    VertexView vertices;
    IndexView indices;
    std::uint32_t baseInstance,indexCount,instances,startIndex;
    std::int32_t baseVertex;
    std::uint32_t startInstance;
};
template<class VertexView> struct VertexDraw {
    VertexView vertices;
    std::uint32_t baseInstance,vertexCount,instances,startVertex,startInstance;
    std::uint32_t padding{};
};

struct DrawRun {
    unsigned first,count;
    std::size_t offset;
    bool indexed;
};

// Only collapse consecutive compatible batches. In particular, do not
// reorder front-to-back depth bins, change LOD or move a masked draw.
struct DrawPlan {
    static constexpr unsigned minimumPass=128;
    static constexpr unsigned minimumRun=6;
    std::vector<DrawRun> runs;
    std::size_t bytes{};
    unsigned commands{};

    template<class Batch> void build(std::span<const Batch> batches) {
        runs.clear();
        bytes=commands=0;
        if (batches.size()<minimumPass || batches.size()>std::numeric_limits<unsigned>::max()) return;
        using VertexView=decltype(batches[0].mesh->vb);
        using IndexView=decltype(batches[0].mesh->ib);
        for (unsigned first=0;first<batches.size();) {
            const unsigned pso=batches[first].pipeline;
            const bool indexed=batches[first].mesh->ib.BufferLocation!=0;
            unsigned end=first+1;
            while (end<batches.size() && batches[end].pipeline==pso &&
                (batches[end].mesh->ib.BufferLocation!=0)==indexed) ++end;
            const unsigned count=end-first;
            if (count>=minimumRun) {
                runs.push_back({first,count,bytes,indexed});
                commands+=count;
                bytes+=count*(indexed?sizeof(IndexedDraw<VertexView,IndexView>):sizeof(VertexDraw<VertexView>));
            }
            first=end;
        }
        // Fragmented scenes benefit more from parallel direct recording.
        if (commands<batches.size()/4u) {
            runs.clear();
            bytes=commands=0;
        }
    }

    template<class Batch> static void pack(std::byte* destination,std::span<const Batch> batches,const DrawRun& run) {
        auto* output=destination+run.offset;
        for (const auto& batch:batches.subspan(run.first,run.count)) {
            const auto& mesh=*batch.mesh;
            // Do not read from the write-combined upload heap.
            if (run.indexed) {
                const IndexedDraw packet{mesh.vb,mesh.ib,batch.first,mesh.count,batch.count,0u,0,0u};
                std::memcpy(output,&packet,sizeof(packet));
                output+=sizeof(packet);
            } else {
                const VertexDraw packet{mesh.vb,batch.first,mesh.count,batch.count,0u,0u};
                std::memcpy(output,&packet,sizeof(packet));
                output+=sizeof(packet);
            }
        }
    }
};

// The caller participates in recording. At most three background jobs are
// needed per pass, even on high-core-count machines.
inline std::size_t recordingLanes(std::size_t count,unsigned workers) {
    return std::min<std::size_t>({count/384u,workers+1u,4u});
}

} // namespace rf::gfx::dx12
