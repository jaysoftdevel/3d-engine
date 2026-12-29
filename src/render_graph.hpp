#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>

namespace rf::gfx::graph {

// Single-writer image versions. Each output names a pass, reads form its
// incoming edges. The backend owns the resources and the recorded commands.
// A graph covers one ordered queue segment. Persistent history, external SDK
// resources and images still in flight on another queue must remain pinned.
enum class Image : unsigned {
    Scene, Depth, Velocity, History, Shadow, Occluders, Opaque, Sky, Transparent,
    Ao, Horizontal, Vertical, Temporal, Luminance, Exposure, Prefilter, Bloom,
    Motion, Lens, Speed, Display, Present, Probe, Lit, Atmosphere, Normal, Count
};
enum class Use : unsigned char { Sample, Target };
enum class Format : unsigned char { Pinned, R16, Rgba16 };
struct Extent {
    unsigned width{},height{};
    Format format{Format::Pinned};
    constexpr bool operator==(const Extent&) const = default;
};
class Plan {
    using Mask=std::uint32_t;
    static constexpr unsigned count=unsigned(Image::Count);
    static_assert(count<32);
    static constexpr Mask bit(Image i) { return Mask{1}<<unsigned(i); }
    struct Resource {
        Mask reads{};
        Extent extent{};
        Image storage{};
        unsigned last{};
        Use initial{};
    };
    std::array<Resource,count> images_{};
    std::array<Image,count> order_{};
    Mask inputs_{},outputs_{},live_{},active_{};
    unsigned size_{};
    template<class F> static constexpr void each(Mask mask,F fn) {
        while (mask) {
            fn(Image(std::countr_zero(mask)));
            mask&=mask-1;
        }
    }
    constexpr Resource& declare(Image id,Extent extent) {
        if (id>=Image::Count || live_ || ((outputs_|inputs_)&bit(id)))
            throw std::logic_error("Invalid render graph image declaration");
        if (extent.format!=Format::Pinned && (!extent.width || !extent.height))
            throw std::logic_error("Transient image has empty extent");
        auto& image=images_[unsigned(id)];
        image.storage=id;
        image.extent=extent;
        return image;
    }
    constexpr void visit(Image id) {
        const auto key=bit(id);
        if (active_&key) throw std::logic_error("Cyclic render graph");
        if (live_&key) return;
        if (!(key&(inputs_|outputs_))) throw std::logic_error("Render graph input has no producer");
        if (key&outputs_) {
            active_|=key;
            each(images_[unsigned(id)].reads,[&](Image prior){visit(prior);});
            active_&=~key;
            order_[size_++]=id;
        }
        live_|=key;
    }
public:
    constexpr void import(Image id,Use initial=Use::Sample,Extent disposable={}) {
        declare(id,disposable).initial=initial;
        inputs_|=bit(id);
    }
    constexpr void pass(Image output,std::initializer_list<Image> reads,Extent extent={}) {
        auto& image=declare(output,extent);
        for (auto read:reads) {
            if (read>=Image::Count) throw std::logic_error("Invalid render graph input");
            image.reads|=bit(read);
        }
        outputs_|=bit(output);
    }
    constexpr unsigned size() const { return size_; }
    constexpr Image storage(Image id) const { return used(id)?images_[unsigned(id)].storage:id; }
    constexpr bool used(Image id) const { return (live_&bit(id))!=0; }
    constexpr void compile(Image sink) {
        if (live_ || sink>=Image::Count || !(outputs_&bit(sink)))
            throw std::logic_error("Invalid render graph output");
        visit(sink);
        for (unsigned i=0;i<size_;++i)
            each(images_[unsigned(order_[i])].reads,[&](Image read){images_[unsigned(read)].last=i;});
        Mask available=inputs_&live_;
        for (unsigned i=0;i<size_;++i) {
            auto out=order_[i];
            auto& target=images_[unsigned(out)];
            if (target.extent.format==Format::Pinned) continue;
            // Last read and first write in the same pass still overlap.
            each(available,[&](Image prior) {
                auto& slot=images_[unsigned(prior)];
                if (target.storage==out && slot.last<i && slot.extent==target.extent) {
                    target.storage=prior;
                    slot.last=target.last;
                }
            });
            if (target.storage==out) available|=bit(out);
        }
    }
    // Attachment to sampler transitions are emitted on the first dependent
    // read. Return all physical images to the pool's sampled resting state.
    template<class Barrier,class Draw> void execute(Barrier barrier,Draw draw) const {
        if (!size_) throw std::logic_error("Uncompiled render graph");
        Mask writing=0;
        each(inputs_&live_,[&](Image id){if (images_[unsigned(id)].initial==Use::Target) writing|=bit(id);});
        auto sample=[&](Image id) {
            const auto slot=storage(id);
            if (writing&bit(slot)) {
                barrier(slot,Use::Sample);
                writing&=~bit(slot);
            }
        };
        for (unsigned i=0;i<size_;++i) {
            auto id=order_[i];
            each(images_[unsigned(id)].reads,sample);
            auto slot=storage(id);
            if (!(writing&bit(slot))) barrier(slot,Use::Target);
            writing|=bit(slot);
            draw(id);
        }
        each(writing,sample);
    }
    // Ordered FBO draws have implicit attachment visibility in OpenGL.
    template<class Draw> void execute(Draw draw) const {
        if (!size_) throw std::logic_error("Uncompiled render graph");
        for (unsigned i=0;i<size_;++i) draw(order_[i]);
    }
};

// A probe observes the shadow pass and is available to the opaque shaders.
// The compact path shades directly into scene color. On a frame with no
// transparent meshes or particles, omit that attachment version altogether.
constexpr Plan scenePlan(bool deferred,bool transparent,bool lighting=true,bool effects=true) {
    using I=Image;
    Plan p;
    if (lighting) {
        p.pass(I::Shadow,{});
        p.pass(I::Probe,{I::Shadow});
        p.pass(I::Opaque,{I::Probe,I::Shadow});
    } else p.pass(I::Opaque,{});
    auto color=I::Opaque;
    if (lighting && deferred) {
        p.pass(I::Lit,{I::Opaque,I::Shadow});
        color=I::Lit;
    }
    if (lighting && effects) {
        p.pass(I::Atmosphere,{color,I::Shadow});
        color=I::Atmosphere;
        if (transparent) {
            p.pass(I::Transparent,{color,I::Probe,I::Shadow});
            color=I::Transparent;
        }
    }
    p.pass(I::Scene,{color});
    p.compile(I::Scene);
    return p;
}
inline constexpr std::array scenePlans{
    scenePlan(false,false),scenePlan(false,true),scenePlan(true,false),scenePlan(true,true)};
inline constexpr auto unlitPlan=scenePlan(false,false,false,false);
inline constexpr std::array lightingPlans{scenePlan(false,false,true,false),scenePlan(true,false,true,false)};

constexpr Plan aoPlan() {
    Plan p;
    using I=Image;
    // Equal half-resolution fields, sizes relative to the AO viewport.
    constexpr Extent half{1,1,Format::R16};
    p.import(I::Depth);
    p.import(I::Normal);
    p.pass(I::Vertical,{I::Horizontal,I::Depth,I::Normal},half);
    p.pass(I::Horizontal,{I::Ao,I::Depth,I::Normal},half);
    p.pass(I::Ao,{I::Depth,I::Normal},half);
    p.compile(I::Vertical);
    return p;
}
inline constexpr Plan occlusion=aoPlan();
static_assert(occlusion.storage(Image::Vertical)==Image::Ao);

struct PostOptions {
    bool temporal{},exposure{},bloom{},motion{},lens{},speed{},present{};
    bool splitReductions{},reuseScene{};
    unsigned width{},height{},postWidth{},postHeight{};
};

// Separate image versions for the sharp source and the shutter/lens result.
// In particular, bloom and subject recovery read the sharp image even when
// the displayed scene has already been filtered.
constexpr Plan postPlan(PostOptions o) {
    using I=Image;
    Plan p;
    const Extent full{o.postWidth,o.postHeight,Format::Rgba16};
    p.import(I::Scene,Use::Target,o.reuseScene?Extent{o.width,o.height,Format::Rgba16}:Extent{});
    p.import(I::Depth);
    p.import(I::History);
    p.import(I::Velocity);
    if (o.temporal) p.pass(I::Temporal,{I::Scene,I::Depth,I::History,I::Velocity});
    const auto sharp=o.temporal?I::Temporal:I::Scene;
    if (o.exposure) {
        if (o.splitReductions) p.pass(I::Luminance,{sharp,I::Depth});
        p.pass(I::Exposure,{o.splitReductions?I::Luminance:sharp,I::History});
    } else p.import(I::Exposure);
    if (o.bloom) {
        if (o.splitReductions) p.pass(I::Prefilter,{sharp,I::Exposure,I::Depth});
        p.pass(I::Bloom,{o.splitReductions?I::Prefilter:sharp,I::Exposure,I::Depth});
    } else p.import(I::Bloom);
    auto current=sharp;
    if (o.motion) {
        p.pass(I::Motion,{sharp,I::Velocity},full);
        current=I::Motion;
    }
    if (o.lens) {
        p.pass(I::Lens,{current,I::Depth},full);
        current=I::Lens;
    }
    if (o.speed) {
        p.pass(I::Speed,{current,sharp,I::Depth},full);
        current=I::Speed;
    }
    p.pass(I::Display,{current,sharp,I::Depth,I::Exposure,I::Bloom});
    if (o.present) p.pass(I::Present,{I::Display});
    p.compile(o.present?I::Present:I::Display);
    return p;
}

} // namespace rf::gfx::graph
