#include "../src/dx12/scene_order.hpp"
#include "../src/dx12/draw_plan.hpp"

#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
using rf::gfx::dx12::SceneOrder;
using rf::gfx::dx12::opaqueBatchBefore;

struct Candidate {
    const unsigned* mesh;
    unsigned pipeline;
    bool inCamera,castsShadow,castsFarShadow,blended;
    float viewDepth;
};
struct Batch { float nearDepth; unsigned pipeline,first; };

void require(bool condition,const char* why) {
    if (!condition) throw std::runtime_error(why);
}

unsigned shadowRuns(std::span<const unsigned> masks) {
    unsigned previous=0,runs=0;
    for (auto mask:masks) {
        runs+=static_cast<unsigned>(std::popcount(mask & ~previous & 3u));
        previous=mask;
    }
    return runs;
}

// Exercise all nonempty subsets of camera, near and far pass combinations.
// Compare the layout with an exhaustive search over camera-first permutations.
void cascades() {
    SceneOrder order;
    unsigned mesh{};
    for (unsigned subset=1;subset<128;++subset) {
        std::vector<unsigned> masks;
        std::vector<Candidate> draws;
        for (unsigned mask=1;mask<=7;++mask) if (subset & (1u<<(mask-1u))) masks.push_back(mask);
        for (unsigned repeat=0;repeat<24;++repeat) for (auto mask:masks)
            draws.push_back({&mesh,11u,bool(mask&4u),bool(mask&2u),bool(mask&1u),false,1.f});
        order.build(std::span<const Candidate>(draws));
        require(order.indices.size()==draws.size(),"Wrong instance count");
        std::vector<unsigned> packed;
        std::array<unsigned,8> last{};
        bool offscreen=false;
        for (auto index:order.indices) {
            const auto mask=masks.at(index%masks.size());
            require(index<draws.size() && index+1u>last[mask],"Unstable or duplicate instance");
            last[mask]=index+1u;
            if (!(mask&4u)) offscreen=true;
            else require(!offscreen,"Camera batch was split");
            packed.push_back(mask);
        }
        unsigned best=99;
        do {
            if (std::ranges::is_sorted(masks,std::greater<>{},[](unsigned m){return m&4u;}))
                best=std::min(best,shadowRuns(masks));
        } while (std::next_permutation(masks.begin(),masks.end()));
        require(shadowRuns(packed)==best && best<=3u,"Unnecessary shadow draw");
    }
}

void cityAndGlass() {
    SceneOrder order;
    std::array<unsigned,257> meshes{};
    std::vector<Candidate> draws;
    for (unsigned i=0;i<20000;++i) {
        const bool glass=i%9u==0;
        draws.push_back({&meshes[i%meshes.size()],(glass?4u:0u)+(i%4u),true,
            !glass && i%5u!=0,!glass && i%7u!=0,glass,float(i%37u)});
    }
    order.build(std::span<const Candidate>(draws));
    std::vector<bool> seen(draws.size());
    std::array<std::array<unsigned,4>,257> ends{};
    unsigned position=0;
    for (auto index:order.indices) {
        const auto& c=draws.at(index);
        require(!seen[index],"Repeated draw in mixed scene");
        seen[index]=true;
        if (position) {
            const auto prior=order.indices[position-1u];
            const auto& p=draws[prior];
            if (p.blended) {
                require(c.blended && (p.viewDepth>c.viewDepth ||
                    (p.viewDepth==c.viewDepth && prior<index)),"Transparency order changed");
            } else require(c.pipeline>=p.pipeline,"Pipeline group was split");
        }
        if (!c.blended) {
            auto& end=ends[static_cast<std::size_t>(c.mesh-meshes.data())][c.pipeline];
            require(!end || end==position,"Mesh or LOD batch was split");
            end=position+1u;
        }
        ++position;
    }
    require(position==draws.size(),"Lost draw in mixed scene");
    order.build(std::span<const Candidate>{});
    require(order.indices.empty(),"Leaked draws into an empty frame");
    order.build(std::span<const Candidate>(draws).first(1));
    require(order.indices.size()==1 && order.indices[0]==0,"Invalid glass-only frame");
}

void opaqueQueues() {
    struct Draw { float nearDepth; unsigned pipeline,first,count; };
    rf::gfx::dx12::OpaqueBatchOrder<Draw> order;
    const auto compare=[&](std::vector<Draw> input) {
        auto expected=input;
        std::ranges::sort(expected,[](const Draw& a,const Draw& b){ return opaqueBatchBefore(a,b); });
        order.sort(input);
        require(std::ranges::equal(input,expected,[](const Draw& a,const Draw& b) {
            return std::bit_cast<unsigned>(a.nearDepth)==std::bit_cast<unsigned>(b.nearDepth) &&
                a.pipeline==b.pipeline && a.first==b.first && a.count==b.count;
        }),"Opaque queue disagrees with depth, pipeline or instance order");
    };

    // Exercise every pipeline and ties at both digit boundaries. Reuse
    // the same scratch across city, empty, preview and full-size frames.
    constexpr std::array depths{1u,0x3f800000u,0x3f8007ffu,0x3f800800u,
        0x3f87ffffu,0x3f880000u,0x7f7fffffu};
    std::vector<Draw> city;
    unsigned first=0;
    for (unsigned i=0;i<20000u;++i) {
        const auto bits=i%3u?depths[i%depths.size()]:1u+((i*2654435761u)%0x7f7fffffu);
        const auto count=1u+i%13u;
        city.push_back({std::bit_cast<float>(bits),i%16u,first,count});
        first+=count;
    }
    compare(city);
    compare({});
    for (const auto size:{1u,1023u,1024u,4097u,20000u}) compare({city.begin(),city.begin()+size});

    // Invalid radix inputs must retain comparator behavior even when
    // discovered at the end of an otherwise valid queue.
    city.resize(2048);
    const auto tail=city.back();
    for (auto bits:{0u,0x80000000u,0xbf800000u,0x7f800000u,0x7fc00000u}) {
        city.back().nearDepth=std::bit_cast<float>(bits);
        compare(city);
    }
    city.back()=tail;
    city.back().pipeline=16u;
    compare(city);
    city.back()=tail;
    std::ranges::reverse(city);
    compare(city);
}

void indirectQueues() {
    using namespace rf::gfx::dx12;
    struct View { std::uint64_t BufferLocation; unsigned size,formatOrStride; };
    struct TestMesh { View vb,ib; unsigned count; };
    struct Item { const TestMesh* mesh; unsigned pipeline,first,count; };
    using Indexed=IndexedDraw<View,View>;
    using Vertices=VertexDraw<View>;
    static_assert(sizeof(Indexed)==56 && sizeof(Vertices)==40);
    std::vector<TestMesh> meshes;
    std::vector<Item> items;
    constexpr unsigned draws=20000;
    meshes.reserve(draws);
    for (unsigned i=0,base=0;i<draws;++i) {
        const auto address=0x100000000ull+std::uint64_t(i)*16384;
        const unsigned count=3u*(i%33u+1u);
        const bool indexed=(i/31u)%2u!=0u;
        meshes.push_back({{address,4096u,32u},{indexed?address+4096u:0u,1024u,42u},count});
        items.push_back({&meshes.back(),i/47u%4u,base,i%13u+1u});
        base+=items.back().count;
    }
    DrawPlan plan;
    const auto queue=std::span<const Item>(items);
    plan.build(queue);
    require(plan.commands>draws*9/10 && plan.commands<draws,"Indirect coverage or direct tail lost");
    require(plan.runs.size()<draws/10,"Too many indirect calls for grouped city geometry");
    std::vector<std::byte> bytes(plan.bytes);
    unsigned next=0,commands=0;
    std::size_t offset=0;
    for (const auto& run:plan.runs) {
        require(run.first>=next && run.count>=DrawPlan::minimumRun && run.first+run.count<=items.size(),
            "Overlapping or invalid indirect runs");
        require(run.offset==offset && offset%8u==0,"Invalid indirect argument offset");
        DrawPlan::pack(bytes.data(),queue,run);
        for (const auto& item:queue.subspan(run.first,run.count)) {
            const auto& mesh=*item.mesh;
            require(item.pipeline==items[run.first].pipeline && run.indexed==bool(mesh.ib.BufferLocation),
                "A draw crossed the pipeline or index binding boundary");
            const auto* src=bytes.data()+offset;
            require(std::memcmp(src,&mesh.vb,16)==0,"Indirect VBV changed");
            if (run.indexed) require(std::memcmp(src+16,&mesh.ib,16)==0,"Indirect IBV changed");
            std::array<unsigned,6> actual{};
            std::memcpy(actual.data(),src+(run.indexed?32:16),run.indexed?24:20);
            require(actual==std::array<unsigned,6>{item.first,mesh.count,item.count,0,0,0},
                "Indirect draw differs from direct draw or points to a different instance");
            offset+=run.indexed?sizeof(Indexed):sizeof(Vertices);
        }
        commands+=run.count;
        next=run.first+run.count;
    }
    require(offset==plan.bytes && commands==plan.commands,"Unaccounted indirect records");
    std::cout<<"DX12 packet test grouped "<<commands<<" of "<<draws<<" draws in "<<plan.runs.size()<<" calls\n";
    plan.build(queue.first(127));
    require(!plan.bytes && !plan.commands && plan.runs.empty(),"Small pass reused earlier commands");
    for (unsigned i=0;i<items.size();++i) items[i].pipeline=(i/5u)%2u;
    plan.build(queue);
    require(!plan.bytes && plan.runs.empty(),"Fragmented geometry should use direct draws");
    require(recordingLanes(767,7)<2 && recordingLanes(768,1)==2 && recordingLanes(20000,8)==4,
        "Command recording overcommitted workers or split a small pass");
}

void opaqueDepth() {
    std::vector<Batch> batches;
    for (unsigned i=0;i<1024;++i)
        batches.push_back({64.f+float(i)/64.f,i%4u,i});
    std::ranges::sort(batches,[](const auto& a,const auto& b){return opaqueBatchBefore(a,b);});
    unsigned switches=0;
    for (std::size_t i=1;i<batches.size();++i) {
        const auto& a=batches[i-1];
        const auto& b=batches[i];
        require(a.nearDepth<b.nearDepth*1.0625f,"Lost near-to-far depth bands");
        switches+=a.pipeline!=b.pipeline;
    }
    require(switches==15u,"Depth bands did not group pipeline states");
    require(opaqueBatchBefore(Batch{10.f,2,1},Batch{10.f,2,2}),"Depth tie was unstable");
}
}

int main() {
    cascades();
    cityAndGlass();
    opaqueDepth();
    opaqueQueues();
    indirectQueues();
    std::cout<<"DX12 scene order passed 127 cascade layouts, 20000 mixed draws, depth bands and opaque queue equivalence\n";
}
