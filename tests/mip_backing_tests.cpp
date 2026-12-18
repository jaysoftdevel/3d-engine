#include "../src/mip_backing.hpp"

#include <algorithm>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace rf::gfx::detail;

namespace {
void require(bool ok) {
    if (!ok) throw std::runtime_error("Texture source backing regression");
}

void exercise(bool expectUnavailable) {
    MipCache cache;
    std::vector<unsigned char> original((1u<<20)+37u);
    for (std::size_t n=0;n<original.size();++n)
        original[n]=static_cast<unsigned char>((n*17u)^(n>>7u));
    std::vector<unsigned char> small(4096,0xc3);
    MipBacking active;
    cache.stage(active,small,512,256);
    require(!active.mapped() && active.view(small).data()==small.data());
    auto hot=original;
    cache.stage(active,hot,512,512);
    require(!active.mapped() && hot==original);

    for (unsigned pass=0;pass<8u;++pass) {
        auto source=original;
        MipBacking cold;
        cache.stage(cold,source,512,256);
        require(cold.mapped()!=expectUnavailable);
        if (expectUnavailable) {
            require(source==original && cache.mappedBytes()==0u);
            continue;
        }
        require(source.capacity()==0 && cache.mappedBytes()==(pass+1u)*original.size());
        require(std::ranges::equal(cold.view(source),original));
        // A pending upload holds a copy while the render thread destroys the texture.
        std::promise<void> release;
        auto job=std::async(std::launch::async,[owner=cold,ready=release.get_future(),&original] {
            ready.wait();
            const auto view=owner.view({});
            return std::ranges::equal(view,original) &&
                std::ranges::equal(view.subspan(1553,4096),std::span(original).subspan(1553,4096));
        });
        cold={};
        release.set_value();
        require(job.get());
    }
}
}

int main(int argc,char** argv) {
    const bool expectUnavailable=argc==2 && std::string_view(argv[1])=="--expect-unavailable";
    exercise(expectUnavailable);
    std::cout<<(expectUnavailable?"Texture source RAM fallback":"Mapped mip round trips and worker lifetime")
             <<" passed\n";
}
