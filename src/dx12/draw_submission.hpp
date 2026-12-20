#pragma once

#include "device.hpp"
#include "draw_plan.hpp"
#include <frontier/jobs.hpp>

namespace rf::gfx::dx12 {

using IndexedPacket=IndexedDraw<D3D12_VERTEX_BUFFER_VIEW,D3D12_INDEX_BUFFER_VIEW>;
using VertexPacket=VertexDraw<D3D12_VERTEX_BUFFER_VIEW>;
static_assert(sizeof(IndexedPacket)==56 && offsetof(IndexedPacket,indices)==16 &&
    offsetof(IndexedPacket,baseInstance)==32 && offsetof(IndexedPacket,indexCount)==36 &&
    sizeof(IndexedPacket)-offsetof(IndexedPacket,indexCount)==sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));
static_assert(sizeof(VertexPacket)==40 && offsetof(VertexPacket,baseInstance)==16 &&
    offsetof(VertexPacket,vertexCount)==20 &&
    offsetof(VertexPacket,padding)-offsetof(VertexPacket,vertexCount)==sizeof(D3D12_DRAW_ARGUMENTS));

struct DrawSubmission {
    Jobs* workers{};
    bool bundlesEnabled=true;
    ComPtr<ID3D12CommandSignature> vertices,indices;
    DrawPlan plan;
    Upload arguments{};
    const void* opaque{};

    bool initialize(Device& gpu,ID3D12RootSignature* root,Jobs& jobs) {
        workers=&jobs;
        // Read once per device. A/B captures can isolate recording cost
        // without changing material quality, draw order or render scale.
        const auto disabled=[](const char* name) {
            char value[2]{};
            return GetEnvironmentVariableA(name,value,2)==1 && value[0]=='0';
        };
        bundlesEnabled=!disabled("JSD_D3D12_BUNDLES");
        if (disabled("JSD_D3D12_INDIRECT")) return false;
        const auto create=[&](bool indexed,ComPtr<ID3D12CommandSignature>& signature) {
            D3D12_INDIRECT_ARGUMENT_DESC args[4]{};
            unsigned n=0;
            args[n++].Type=D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW;
            if (indexed) args[n++].Type=D3D12_INDIRECT_ARGUMENT_TYPE_INDEX_BUFFER_VIEW;
            args[n].Type=D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
            args[n++].Constant={1,0,1};
            args[n++].Type=indexed?D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED:D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
            const auto stride=static_cast<UINT>(indexed?sizeof(IndexedPacket):sizeof(VertexPacket));
            const D3D12_COMMAND_SIGNATURE_DESC desc{stride,n,args,0};
            return SUCCEEDED(gpu.device()->CreateCommandSignature(&desc,root,IID_PPV_ARGS(signature.GetAddressOf())));
        };
        return create(false,vertices) && create(true,indices);
    }

    template<class Batch> void prepare(Device& gpu,std::span<const Batch> batches) {
        // The upload pages belong to this command batch. Never reuse their
        // addresses in another frame, even when the queue memory is unchanged.
        opaque=nullptr;
        arguments={};
        if (!indices || batches.empty()) return;
        plan.build(batches);
        if (!plan.bytes) return;
        arguments=gpu.allocateUpload(plan.bytes,16);
        opaque=batches.data();
        // Direct3D upload heaps stay in GENERIC_READ, which includes
        // INDIRECT_ARGUMENT. One packet stream serves both depth and color.
        for (const auto& run:plan.runs) DrawPlan::pack(arguments.cpu,batches,run);
    }
};

} // namespace rf::gfx::dx12
