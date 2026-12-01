#include "internal.hpp"
#include "meshlet_shader.hpp"
#include <algorithm>
#include <numeric>

namespace rf::gfx {
using namespace vl;

namespace {
constexpr unsigned shaderStorage = 0x90D2, drawIndirect = 0x8F3F, copyRead = 0x8F36, elementArray = 0x8893;
constexpr unsigned trianglesPerMeshlet = 64, minimumTriangles = 512;
struct MeshletGpu {
    float sphere[4], cone[4];
    unsigned range[4];
};
unsigned spread(unsigned v) {
    v = (v | v << 16) & 0x030000FFu;
    v = (v | v << 8) & 0x0300F00Fu;
    v = (v | v << 4) & 0x030C30C3u;
    return (v | v << 2) & 0x09249249u;
}
} // namespace

void Renderer::Impl::initializeMeshlets() {
    if (!(caps.computeShaders && caps.shaderStorage && caps.indirectDraw && caps.instanceStreaming))
        return;
    scheduleCompute(meshletCullProgram, shader::meshletCull);
    gl.GenBuffers(2, meshletBuffers.data());
}
void Renderer::Impl::releaseMeshlets() {
    gl.DeleteBuffers(2, meshletBuffers.data());
    meshletBuffers = {};
}
// Orders a mesh's triangles along a Morton curve, groups them into clusters and keeps each cluster's bounds.
bool Renderer::Impl::buildMeshlets(GpuMesh &m) {
    if (m.meshletVao)
        return true;
    if (!m.ibo || !m.lods.empty() || m.count % 3 || m.count / 3 < int(minimumTriangles) || !m.uniqueVertices)
        return false;
    std::vector<unsigned> indices(std::size_t(m.count));
    std::vector<Vertex> vertices(m.uniqueVertices);
    gl.BindBuffer(copyRead, m.ibo);
    gl.GetBufferSubData(copyRead, 0, GLsizeiptr(indices.size() * sizeof(unsigned)), indices.data());
    gl.BindBuffer(copyRead, m.vbo);
    gl.GetBufferSubData(copyRead, 0, GLsizeiptr(vertices.size() * sizeof(Vertex)), vertices.data());
    gl.BindBuffer(copyRead, 0);
    const std::size_t triangles = indices.size() / 3;
    const V3 low = m.center - m.halfExtent;
    const V3 size{std::max(m.halfExtent.x * 2.f, 1e-6f), std::max(m.halfExtent.y * 2.f, 1e-6f),
                  std::max(m.halfExtent.z * 2.f, 1e-6f)};
    std::vector<unsigned> code(triangles);
    for (std::size_t t = 0; t < triangles; ++t) {
        const V3 centroid = (vertices[indices[3 * t]].p + vertices[indices[3 * t + 1]].p + vertices[indices[3 * t + 2]].p) * (1.f / 3.f);
        const auto quantise = [](float v) { return unsigned(std::clamp(v, 0.f, 1.f) * 1023.f); };
        code[t] = spread(quantise((centroid.x - low.x) / size.x)) | spread(quantise((centroid.y - low.y) / size.y)) << 1 |
                  spread(quantise((centroid.z - low.z) / size.z)) << 2;
    }
    std::vector<unsigned> order(triangles);
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](unsigned a, unsigned b) { return code[a] < code[b]; });
    std::vector<unsigned> sorted;
    sorted.reserve(indices.size());
    std::vector<MeshletGpu> meshlets;
    for (std::size_t first = 0; first < triangles; first += trianglesPerMeshlet) {
        const std::size_t last = std::min(triangles, first + trianglesPerMeshlet);
        V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f}, axis{};
        std::vector<V3> normals;
        for (std::size_t k = first; k < last; ++k) {
            const unsigned t = order[k];
            const V3 a = vertices[indices[3 * t]].p, b = vertices[indices[3 * t + 1]].p, c = vertices[indices[3 * t + 2]].p;
            for (const V3 &p : {a, b, c}) {
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            }
            const V3 face = cross(b - a, c - a);
            if (dot(face, face) > 1e-20f) {
                normals.push_back(normalized(face));
                axis = axis + normals.back();
            }
            for (unsigned corner = 0; corner < 3; ++corner)
                sorted.push_back(indices[3 * t + corner]);
        }
        const V3 centre = (lo + hi) * .5f;
        float radius = 0.f;
        for (std::size_t k = first; k < last; ++k)
            for (unsigned corner = 0; corner < 3; ++corner)
                radius = std::max(radius, distance(vertices[indices[3 * order[k] + corner]].p, centre));
        axis = dot(axis, axis) > 1e-12f ? normalized(axis) : V3{0, 1, 0};
        float lowest = 1.f;
        for (const V3 &n : normals)
            lowest = std::min(lowest, dot(n, axis));
        // A cone wider than a hemisphere cannot prove the cluster faces away, so its cutoff disables the test.
        const float cutoff = lowest > .05f ? std::sqrt(1.f - lowest * lowest) : 1.f;
        meshlets.push_back({{centre.x, centre.y, centre.z, radius + 1e-5f}, {axis.x, axis.y, axis.z, cutoff},
                            {unsigned(3 * first), unsigned(3 * (last - first)), 0, 0}});
    }
    gl.GenVertexArrays(1, &m.meshletVao);
    gl.BindVertexArray(m.meshletVao);
    gl.GenBuffers(1, &m.meshletIbo);
    gl.BindBuffer(elementArray, m.meshletIbo);
    gl.BufferData(elementArray, GLsizeiptr(sorted.size() * sizeof(unsigned)), sorted.data(), 0x88E4);
    describeVertexArray(m.vbo);
    gl.GenBuffers(1, &m.meshletBuffer);
    gl.BindBuffer(shaderStorage, m.meshletBuffer);
    gl.BufferData(shaderStorage, GLsizeiptr(meshlets.size() * sizeof(MeshletGpu)), meshlets.data(), 0x88E4);
    m.meshletCount = unsigned(meshlets.size());
    return true;
}
void Renderer::Impl::drawMeshlets(const MeshletBatch &batch, const std::array<std::array<float, 4>, 6> &planes,
                                  bool shadow, unsigned restoreProgram) {
    const auto &m = *batch.mesh;
    const unsigned pairs = m.meshletCount * batch.count;
    gl.BindBuffer(drawIndirect, meshletBuffers[0]);
    gl.BufferData(drawIndirect, GLsizeiptr(pairs * 5 * sizeof(unsigned)), nullptr, GL_STREAM_DRAW);
    const bool counting = settings().gpuProfiling;
    if (counting) {
        const unsigned zero = 0;
        gl.BindBuffer(shaderStorage, meshletBuffers[1]);
        gl.BufferData(shaderStorage, sizeof(unsigned), &zero, GL_STREAM_DRAW);
    }
    gl.BindBufferBase(shaderStorage, 0, m.meshletBuffer);
    gl.BindBufferBase(shaderStorage, 1, gpuSourceBuffer);
    // Meshlet commands store absolute indices into the same buffer used as vertex attributes.
    gl.BindBufferBase(shaderStorage, 2, instanceBuffer);
    gl.BindBufferBase(shaderStorage, 3, meshletBuffers[0]);
    if (counting)
        gl.BindBufferBase(shaderStorage, 4, meshletBuffers[1]);
    gl.UseProgram(meshletCullProgram);
    gl.Uniform4fv(uniform(meshletCullProgram, "planes"), 6, planes[0].data());
    vector(meshletCullProgram, "eye", camera.position);
    scalar(meshletCullProgram, "range", settings().viewDistance);
    gl.Uniform1ui(uniform(meshletCullProgram, "meshletCount"), m.meshletCount);
    gl.Uniform1ui(uniform(meshletCullProgram, "instances"), batch.count);
    gl.Uniform1ui(uniform(meshletCullProgram, "firstInstance"), batch.first);
    gl.Uniform1ui(uniform(meshletCullProgram, "slotBase"), unsigned(gpuRegion) + batch.first);
    // Backface cones describe the camera's view; a shadow pass sees the scene from the light instead.
    gl.Uniform1ui(uniform(meshletCullProgram, "useCone"), (!shadow && (batch.flags&16u)) ? 1u : 0u);
    gl.Uniform1ui(uniform(meshletCullProgram, "countSurvivors"), counting ? 1u : 0u);
    gl.DispatchCompute((pairs + 63) / 64, 1, 1);
    gl.ImageMemoryBarrier(0x1 | 0x40 | 0x2000);
    gl.UseProgram(restoreProgram);
    if (counting) {
        unsigned survivors = 0;
        gl.BindBuffer(shaderStorage, meshletBuffers[1]);
        gl.GetBufferSubData(shaderStorage, 0, sizeof(unsigned), &survivors);
        stats.meshletsCulled += pairs - survivors;
    }
    gl.BindVertexArray(m.meshletVao);
    gl.BindBuffer(drawIndirect, meshletBuffers[0]);
    gl.MultiDrawElementsIndirect(GL_TRIANGLES, 0x1405, nullptr, int(pairs), 0);
    stats.meshletsTested += pairs;
    if (countDraws)
        ++stats.drawCalls;
}
} // namespace rf::gfx
