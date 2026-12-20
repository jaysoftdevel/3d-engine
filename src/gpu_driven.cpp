#include "gpu_driven_shader.hpp"
#include "internal.hpp"
#include "instance_packing.hpp"
#include <cstring>

namespace rf::gfx {
using namespace vl;

namespace {
constexpr unsigned shaderStorage = 0x90D2, drawIndirect = 0x8F3F;
struct Command { unsigned count, instanceCount, firstIndex, baseVertex, baseInstance; };
static_assert(sizeof(Command) == 5 * sizeof(unsigned));

DrawBounds enclosingBounds(const DrawBounds& a,const DrawBounds& b) {
    const V3 first=a.center-a.halfExtent,second=b.center-b.halfExtent;
    const V3 lastA=a.center+a.halfExtent,lastB=b.center+b.halfExtent;
    const V3 lo{std::min(first.x,second.x),std::min(first.y,second.y),std::min(first.z,second.z)};
    const V3 hi{std::max(lastA.x,lastB.x),std::max(lastA.y,lastB.y),std::max(lastA.z,lastB.z)};
    return {(lo+hi)*.5f,(hi-lo)*.5f};
}
} // namespace

void Renderer::Impl::initializeGpuDriven() {
    if (!(caps.computeShaders && caps.shaderStorage && caps.indirectDraw && caps.instanceStreaming))
        return;
    scheduleCompute(gpuCullProgram, shader::gpuCull);
    gl.GenBuffers(1, &gpuItemBuffer);
    gl.GenBuffers(1, &gpuSourceBuffer);
    gl.GenBuffers(1, &gpuCommandBuffer);
}
void Renderer::Impl::releaseGpuDriven() {
    for (auto *buffer : {&gpuItemBuffer, &gpuSourceBuffer, &gpuCommandBuffer})
        if (*buffer) {
            gl.DeleteBuffers(1, buffer);
            *buffer = 0;
        }
}
void Renderer::Impl::prepareGpuDriven() {
    gpuBatches.clear();
    meshletBatches.clear();
    gpuItems.clear();
    instanceOrder.clear();
    instanceOrder.reserve(opaqueOrder.size());
    cpuOpaqueOrder.clear();
    cameraCpuOpaqueOrder.clear();
    const bool clusters = settings().meshletCulling && meshletBuffers[0] && gpuItemBuffer;
    for (const size_t index : opaqueOrder) {
        const auto &draw = prepared[index];
        // Level-of-detail selection remains on the CPU path.
        if (!draw.mesh->lods.empty() || draw.mesh->count <= 0) {
            cpuOpaqueOrder.push_back(index);
            if (draw.cameraVisible) cameraCpuOpaqueOrder.push_back(index);
            continue;
        }
        const auto &material = draw.source->material;
        const uint64_t light = draw.source->shadowLightId;
        const float cameraRange=draw.source->viewDistanceOverride;
        const float cameraRangeSquared=cameraRange>0.f?cameraRange*cameraRange:0.f;
        const auto item = [&](unsigned batch, unsigned flags) {
            gpuItems.push_back({{draw.bounds.center.x, draw.bounds.center.y, draw.bounds.center.z, cameraRangeSquared},
                                {draw.bounds.halfExtent.x, draw.bounds.halfExtent.y, draw.bounds.halfExtent.z, 0.f},
                                {batch, flags, unsigned(light & 0xffffffffu), unsigned(light >> 32)}});
            instanceOrder.push_back(index);
        };
        const unsigned flags = (material.castShadow ? 1u : 0u) | (material.castLocalShadow ? 2u : 0u) |
                               (draw.source->captureInReflections && !material.planarReflection ? 4u : 0u) |
                               (material.alphaMode == AlphaMode::Opaque ? 8u : 0u) |
                               (draw.source->closedMesh && !material.doubleSided ? 16u : 0u) |
                               (draw.source->drawInCamera ? 64u : 0u) |
                               (draw.source->captureInProbes ? 128u : 0u);
        // Deforming meshes use the whole-instance bounds, which include their displacement.
        if (clusters && material.alphaMode == AlphaMode::Opaque && material.windStrength==0.f &&
            material.waterMotion==WaterMotion::Still && !draw.damageStamp && draw.source->tireContact.compression==0.f &&
            buildMeshlets(const_cast<GpuMesh &>(*draw.mesh))) {
            if (meshletBatches.empty() || meshletBatches.back().mesh != draw.mesh ||
                meshletBatches.back().key != draw.key || meshletBatches.back().flags != flags ||
                meshletBatches.back().shadowLight != light ||
                meshletBatches.back().sample->source->viewDistanceOverride != cameraRange ||
                meshletBatches.back().first + meshletBatches.back().count != instanceOrder.size())
                meshletBatches.push_back({&draw, draw.mesh, draw.key, unsigned(instanceOrder.size()), 0, flags, light, draw.bounds});
            else
                meshletBatches.back().bounds=enclosingBounds(meshletBatches.back().bounds,draw.bounds);
            ++meshletBatches.back().count;
            meshletBatches.back().cameraVisible|=draw.cameraVisible;
            item(0, 32u);
            continue;
        }
        if (gpuBatches.empty() || gpuBatches.back().mesh != draw.mesh || gpuBatches.back().key != draw.key ||
            gpuBatches.back().first + gpuBatches.back().count != instanceOrder.size())
            gpuBatches.push_back({&draw, draw.mesh, draw.key, unsigned(instanceOrder.size()), 0, draw.bounds});
        else
            gpuBatches.back().bounds=enclosingBounds(gpuBatches.back().bounds,draw.bounds);
        ++gpuBatches.back().count;
        gpuBatches.back().flags|=flags;
        gpuBatches.back().cameraVisible|=draw.cameraVisible;
        item(unsigned(gpuBatches.size() - 1), flags);
    }
    detail::packInstances(jobs,prepared,instanceOrder,gpuSource);
    stats.gpuDrivenBatches = unsigned(gpuBatches.size());
    stats.gpuDrivenInstances = unsigned(gpuSource.size());
    stats.meshletBatches = unsigned(meshletBatches.size());
    if (gpuSource.empty())
        return;
    gl.BindBuffer(shaderStorage, gpuItemBuffer);
    gl.BufferData(shaderStorage, gpuItems.size() * sizeof(GpuItem), gpuItems.data(), GL_STREAM_DRAW);
    gl.BindBuffer(shaderStorage, gpuSourceBuffer);
    gl.BufferData(shaderStorage, gpuSource.size() * sizeof(GpuInstance), gpuSource.data(), GL_STREAM_DRAW);
}
void Renderer::Impl::cullOnGpu(const std::array<std::array<float, 4>, 6> &planes, bool shadow, bool depthOnly,
                               unsigned restoreProgram,bool dispatchInstances) {
    const std::size_t total = gpuSource.size();
    // The culled copies live in the shared instance buffer that every mesh vertex array already reads.
    if (gpuRegionSerial != instanceSerial || gpuRegionTotal < total) {
        if (total>instanceCapacity-instanceOffset) {
            instanceCapacity = std::max({std::size_t{8192}, instanceCapacity, total * 2});
            gl.BindBuffer(GL_ARRAY_BUFFER, instanceBuffer);
            gl.BufferData(GL_ARRAY_BUFFER, instanceCapacity * sizeof(GpuInstance), nullptr, GL_STREAM_DRAW);
            instanceOffset = 0;
            ++instanceSerial;
            ++stats.instanceBufferAllocations;
        }
        gpuRegion = instanceOffset;
        gpuRegionTotal = total;
        gpuRegionSerial = instanceSerial;
        instanceOffset += total;
    }
    // Meshlets use the same instance slice even when no ordinary indexed batch survives the pass.
    if (!dispatchInstances)
        return;
    std::vector<Command> commands(gpuBatches.size());
    for (std::size_t b = 0; b < gpuBatches.size(); ++b) {
        const unsigned base=unsigned(gpuRegion + gpuBatches[b].first);
        // Arrays commands use their fourth word for baseInstance; elements commands use the fifth.
        commands[b] = {unsigned(gpuBatches[b].mesh->count), 0u, 0u, gpuBatches[b].mesh->ibo?0u:base, base};
    }
    gl.BindBuffer(drawIndirect, gpuCommandBuffer);
    gl.BufferData(drawIndirect, commands.size() * sizeof(Command), commands.data(), GL_STREAM_DRAW);
    gl.BindBufferBase(shaderStorage, 0, gpuItemBuffer);
    gl.BindBufferBase(shaderStorage, 1, gpuSourceBuffer);
    // Indirect draws address absolute base instances. The compute shader must use the same origin.
    gl.BindBufferBase(shaderStorage, 2, instanceBuffer);
    gl.BindBufferBase(shaderStorage, 3, gpuCommandBuffer);
    gl.UseProgram(gpuCullProgram);
    gl.Uniform4fv(uniform(gpuCullProgram, "planes"), 6, planes[0].data());
    vector(gpuCullProgram, "eye", camera.position);
    const float range = settings().viewDistance;
    scalar(gpuCullProgram, "rangeSquared", range * range);
    const uint64_t light = localShadowDrawLight;
    const unsigned mode = (shadow ? 1u : 0u) | (shadow && localShadowDrawLight ? 2u : 0u) | (probeCapture ? 4u : 0u) |
                          (depthOnly ? 8u : 0u) | (!shadow && !probeCapture ? 16u : 0u) |
                          (probeCapture && !planarCapture ? 32u : 0u);
    gl.Uniform1ui(uniform(gpuCullProgram, "total"), unsigned(total));
    gl.Uniform1ui(uniform(gpuCullProgram, "mode"), mode);
    gl.Uniform1ui(uniform(gpuCullProgram, "shadowLow"), unsigned(light & 0xffffffffu));
    gl.Uniform1ui(uniform(gpuCullProgram, "shadowHigh"), unsigned(light >> 32));
    gl.DispatchCompute(unsigned((total + 63) / 64), 1, 1);
    // Vertex attributes, indirect commands and later storage reads all consume what the shader just wrote.
    gl.ImageMemoryBarrier(0x1 | 0x40 | 0x2000);
    gl.UseProgram(restoreProgram);
    ++stats.gpuDrivenPasses;
}
} // namespace rf::gfx
