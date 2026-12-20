#include "../src/render_graph.hpp"
#include <iostream>

using namespace rf::gfx::graph;
using I=Image;
void check(bool ok) {
    if (!ok) throw std::runtime_error("Render graph invariant failed");
}
template<class F> void reject(F action) {
    try { action(); } catch (const std::logic_error&) { return; }
    throw std::runtime_error("Invalid render graph accepted");
}

int main() {
    reject([]{Plan p;p.pass(I::Motion,{I::Scene});p.compile(I::Motion);});
    reject([]{Plan p;p.pass(I::Exposure,{I::Motion});p.pass(I::Motion,{I::Exposure});p.compile(I::Motion);});
    reject([]{Plan p;p.import(I::Motion);p.pass(I::Motion,{});});
    reject([]{Plan p;p.pass(I::Display,{},Extent{0,32,Format::R16});});
    Plan p;
    p.pass(I::Display,{I::Ao});
    p.pass(I::Sky,{});
    p.pass(I::Ao,{});
    p.compile(I::Display);
    check(p.size()==2 && !p.used(I::Sky));
    check(occlusion.size()==3 && occlusion.storage(I::Vertical)==I::Ao);
    check(occlusion.storage(I::Horizontal)!=I::Ao);
    for (unsigned i=0;i<scenePlans.size();++i) {
        const auto& scene=scenePlans[i];
        check(scene.used(I::Lit)==bool(i&2u));
        check(scene.used(I::Transparent)==bool(i&1u));
        bool shadows=false,probes=false,atmosphere=false;
        scene.execute([&](I stage) {
            if (stage==I::Shadow) shadows=true;
            if (stage==I::Probe) {check(shadows);probes=true;}
            if (stage==I::Opaque) check(probes);
            if (stage==I::Atmosphere) atmosphere=true;
            if (stage==I::Scene || stage==I::Transparent) check(atmosphere);
        });
        check(shadows && probes && atmosphere);
    }
    for (unsigned flags=0;flags<1024;++flags) {
        auto on=[&](unsigned i){return (flags&(1u<<i))!=0;};
        const auto plan=postPlan({on(0),on(1),on(2),on(3),on(4),on(5),on(6),on(7),on(8),
                                  1920,1080,on(9)?2560u:1920u,1080});
        check(plan.used(I::Temporal)==on(0) && plan.used(I::Motion)==on(3));
        check((plan.storage(I::Motion)==I::Scene)==(on(8)&&on(0)&&on(3)&&!on(9)));
        check(!on(3)||!on(4)||plan.storage(I::Motion)!=plan.storage(I::Lens));
        check(!on(4)||!on(5)||plan.storage(I::Lens)!=plan.storage(I::Speed));
        check(!on(3)||!on(4)||!on(5)||plan.storage(I::Speed)==plan.storage(I::Motion));
        std::array<bool,unsigned(I::Count)> writing{},done{};
        writing[unsigned(I::Scene)]=true;
        unsigned n=0;
        plan.execute([&](I physical,Use access) {
            bool& was=writing[unsigned(physical)];
            check(was!=(access==Use::Target));
            was=!was;
        },[&](I node){
            check(!done[unsigned(node)] && writing[unsigned(plan.storage(node))]);
            if (node==I::Display) {
                for (auto input:{I::Temporal,I::Speed,I::Motion,I::Lens})
                    if (plan.used(input)) check(done[unsigned(input)]);
                check(!on(2)||done[unsigned(I::Bloom)]);
                check(!on(1)||done[unsigned(I::Exposure)]);
            }
            if (node==I::Bloom && on(1)) check(done[unsigned(I::Exposure)]);
            if (node==I::Present) check(done[unsigned(I::Display)]);
            if (node==I::Motion && on(0)) check(done[unsigned(I::Temporal)]);
            done[unsigned(node)]=true;
            ++n;
        });
        check(n==plan.size());
        for (auto v:writing) check(!v);
    }
    std::cout<<"Render graph: 1024 configurations, transitions, lifetimes and error paths passed\n";
}
