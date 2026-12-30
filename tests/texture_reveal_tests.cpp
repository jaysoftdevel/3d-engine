#include "../src/mip_reveal.hpp"
#include "../src/texture_stream_order.hpp"

#include <chrono>
#include <cmath>
#include <stdexcept>

namespace {
void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
} // namespace

int main() {
    using namespace rf::gfx;
    using namespace rf::gfx::detail;
    using Clock=std::chrono::steady_clock;

    // 64 -> 256 -> 1024, consecutive deliveries. The second promotion
    // must continue the existing fade rather than popping to the new mip.
    MipReveal fade;
    fade.promote(2);
    fade.advanceFrame(1.f/60.f,false);
    const auto coarse=fade.minLod();
    fade.promote(2);
    require(std::abs(fade.minLod()-coarse-2.f)<.00001f,"promotion lost sampled detail");
    for (unsigned frame=0;frame<32;++frame) {
        const auto previous=fade.minLod();
        fade.advanceFrame(1.f/60.f,false);
        const auto step=previous-fade.minLod();
        require(step>=0.f && step<.26f,"large reveal stepped too far or reversed");
    }
    require(fade.minLod()==0.f,"full mip detail never reached");
    fade.promote(4);
    fade.advanceFrame(1.f,false);
    require(fade.minLod()>3.8f,"one stalled frame skipped the reveal");
    fade.advanceFrame(0.f,true);
    require(fade.minLod()==0.f,"preload failed to expose full detail");
    fade.promote(1);
    for (unsigned frame=0;frame<11;++frame) fade.advanceFrame(1.f/60.f,false);
    require(fade.minLod()==0.f,"a single mip took too long to settle");

    constexpr auto base=512u*1024u;
    TextureDemand demand;
    TextureQueues queues;
    queues[0].emplace_back(10.f,7u);
    int resident=3;
    Statistics stats{};
    stats.mipUploadBytes=base;
    const auto extra=[&](Clock::time_point deadline=Clock::time_point::max()) {
        return visibleTextureCatchup(queues,base,stats,deadline,demand.frame,
            [&](unsigned) { return &demand; },[&](unsigned) { return resident; });
    };
    demand.request(1,0,resident,10.f,TexturePriority::Visible);
    require(extra()==0u,"a first request spent the burst allowance");
    demand.request(2,0,resident,10.f,TexturePriority::Visible);
    require(extra()==base,"one large visible upload starved");
    require(extra(Clock::now())==0u,"late frame took a second upload pass");
    stats.mipUploadBytes=base/2;
    require(extra()==0u,"unsaturated upload used extra budget");
    stats.mipUploadBytes=base*3u/2u;
    require(extra()==base/2,"low frame rate exceeded the shared burst ceiling");
    resident=0;
    require(extra()==0u,"finished texture requested catch-up work");
    resident=3;
    queues[0].swap(queues[1]);
    require(extra()==0u,"predicted texture took a visible burst");
}
