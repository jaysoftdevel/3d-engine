#pragma once
#include "assets.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace jsd::detail {
// The staging limit counts decoded vertices AND 32-bit indices. Never infer
// it from a compressed accessor size, a triangle count or a GLB file size.
inline constexpr std::size_t rigidBatchBytes = 3u * 1024u * 1024u;

template<class Emit>
void stageRigidTriangles(MeshAsset& source, Emit&& emit) {
    using Vertex = gfx::Vertex;
    auto& vertices = source.vertices;
    auto& indices = source.indices;
    const auto count = indices.empty() ? vertices.size() : indices.size();
    if (!count || count % 3u)
        throw std::invalid_argument("Expected complete triangles in a staged rigid mesh");
    if (vertices.size() <= rigidBatchBytes / sizeof(Vertex) &&
        indices.size() <= (rigidBatchBytes - vertices.size() * sizeof(Vertex)) / sizeof(unsigned)) {
        // Renderer validation handles original indices on this zero-copy path.
        emit(std::move(vertices), std::move(indices));
        return;
    }
    if (indices.empty()) {
        constexpr auto step = rigidBatchBytes / (3u * sizeof(Vertex)) * 3u;
        static_assert(step >= 3);
        for (std::size_t start = 0; start < count; start += step) {
            const auto first = vertices.begin() + start;
            emit(std::vector<Vertex>(first, first + std::min(step, count - start)), std::vector<unsigned>{});
        }
        return;
    }

    // Only the source index identifies a vertex. Matching positions may
    // have different UVs, colors and normals. Preserve order and winding.
    constexpr auto missing = std::numeric_limits<unsigned>::max();
    std::vector<unsigned> local(vertices.size(), missing);
    std::size_t first = 0;
    while (first < count) {
        std::vector<Vertex> batch;
        std::vector<unsigned> elements;
        batch.reserve(std::min(vertices.size(), rigidBatchBytes / sizeof(Vertex)));
        elements.reserve(std::min(count - first, rigidBatchBytes / sizeof(unsigned)));
        std::size_t end = first;
        for (; end < count; end += 3) {
            const auto* tri = indices.data() + end;
            unsigned extra = 0;
            for (unsigned j = 0; j < 3; ++j) {
                const auto index = tri[j];
                if (index >= vertices.size())
                    throw std::out_of_range("Staged rigid mesh index outside vertex array");
                if (local[index] == missing && (j == 0 || tri[0] != index) && (j < 2 || tri[1] != index))
                    ++extra;
            }
            if ((batch.size() + extra) * sizeof(Vertex) + (elements.size() + 3u) * sizeof(unsigned)
                > rigidBatchBytes) break;
            for (unsigned j = 0; j < 3; ++j) {
                auto& slot = local[tri[j]];
                if (slot == missing) {
                    slot = static_cast<unsigned>(batch.size());
                    batch.push_back(vertices[tri[j]]);
                }
                elements.push_back(slot);
            }
        }
        if (end == first) throw std::length_error("Triangle exceeds staging budget");
        emit(std::move(batch), std::move(elements));
        if (end != count)
            for (auto i = first; i < end; ++i) local[indices[i]] = missing;
        first = end;
    }
}
} // namespace jsd::detail
