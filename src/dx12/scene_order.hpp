#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rf::gfx::dx12 {

// Keep transforms in submission order. Only the small references below move
// while building the single shared camera / near sun / far sun instance stream.
class SceneOrder {
    struct Group {
        const void* mesh;
        unsigned pipeline;
        std::array<unsigned,8> cursor;
    };
    struct Entry { unsigned index,group,mask; };
    struct Transparent { float depth; unsigned index; };
    std::vector<Group> groups_;
    std::vector<unsigned> slots_;
    std::vector<Entry> opaque_;
    std::vector<Transparent> transparent_;

    // Bits 4, 2 and 1 select camera, near and far respectively. Place camera
    // instances together. Continue the last camera caster's cascade across the
    // boundary into shadow-only instances. Even with all seven combinations
    // present, a mesh needs at most three shadow draws across both cascades.
    static std::array<unsigned,7> passOrder(const std::array<unsigned,8>& n) {
        if (n[7] && !n[6]) return {4,5,7,6,3,2,1};
        if (n[7] && !n[5]) return {4,6,7,5,3,1,2};
        const bool endNear=bool(n[5])==bool(n[6]) ? n[2]!=0 : n[6]!=0;
        if (endNear) return {4,5,7,6,2,3,1};
        return {4,6,7,5,1,3,2};
    }

public:
    std::vector<unsigned> indices;

    template<class Candidate> void build(std::span<const Candidate> input) {
        indices.resize(input.size());
        groups_.clear();
        opaque_.clear();
        transparent_.clear();
        if (input.empty()) return;

        // Frame-local open addressing. The key is the selected mesh (including
        // LOD) and full pipeline. Never depend on pointer order for rendering.
        slots_.assign(2u*std::bit_ceil(input.size()),0u);
        const auto shift=64-std::countr_zero(slots_.size());
        std::array<unsigned,16> starts{};
        for (unsigned i=0;i<input.size();++i) {
            const auto& c=input[i];
            if (c.blended) {
                transparent_.push_back({c.viewDepth,i});
                continue;
            }
            const auto hash=(std::uint64_t(reinterpret_cast<std::uintptr_t>(c.mesh))+c.pipeline)*0x9e3779b97f4a7c15ull;
            auto slot=static_cast<std::size_t>(hash>>shift);
            while (slots_[slot]) {
                const auto& g=groups_[slots_[slot]-1u];
                if (g.mesh==c.mesh && g.pipeline==c.pipeline) break;
                slot=(slot+1u)&(slots_.size()-1u);
            }
            if (!slots_[slot]) {
                groups_.push_back({c.mesh,c.pipeline,{}});
                slots_[slot]=static_cast<unsigned>(groups_.size());
            }
            const auto group=slots_[slot]-1u;
            const unsigned mask=(c.inCamera?4u:0u)|(c.castsShadow?2u:0u)|(c.castsFarShadow?1u:0u);
            ++groups_[group].cursor[mask];
            ++starts[c.pipeline];
            opaque_.push_back({i,group,mask});
        }

        unsigned total=0;
        for (auto& start:starts) {
            const auto count=start;
            start=total;
            total+=count;
        }
        for (auto& g:groups_) {
            auto& first=starts[g.pipeline];
            for (auto mask:passOrder(g.cursor)) {
                const auto count=g.cursor[mask];
                g.cursor[mask]=first;
                first+=count;
            }
        }
        for (const auto& entry:opaque_)
            indices[groups_[entry.group].cursor[entry.mask]++]=entry.index;

        // Blend and additive draws must share a global back-to-front order.
        std::ranges::sort(transparent_,[](const Transparent& a,const Transparent& b) {
            if (a.depth!=b.depth) return a.depth>b.depth;
            return a.index<b.index;
        });
        for (const auto& entry:transparent_) indices[total++]=entry.index;
    }
};

// Positive view depth, sixteen bins per octave. Preserve front-to-back
// traversal across bins and reduce PSO switches within a narrow depth band.
inline bool opaqueBatchBefore(const auto& a,const auto& b) {
    const auto band=[](float depth) { return std::bit_cast<unsigned>(depth)>>19u; };
    if (band(a.nearDepth)!=band(b.nearDepth)) return band(a.nearDepth)<band(b.nearDepth);
    if (a.pipeline!=b.pipeline) return a.pipeline<b.pipeline;
    if (a.nearDepth!=b.nearDepth) return a.nearDepth<b.nearDepth;
    return a.first<b.first;
}

} // namespace rf::gfx::dx12
