#include "../src/mesh_archive.hpp"
#include "../src/dx12/geometry_pages.hpp"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

using namespace rf::gfx;
namespace {
void check(bool ok) {
    if (!ok) throw std::runtime_error("Geometry cache regression");
}

void archiveTest() {
    // Force page changes, alternate reads with writes, and exercise both
    // uncompressed and compressed paths on indexed and unindexed geometry.
    detail::MeshArchive store(0,1536);
    std::vector<detail::MeshArchive::Ref> refs;
    for (unsigned i=1;i<=128u;++i) {
        const auto count=i%2u?3u:300u;
        std::vector<Vertex> vertices(count);
        vertices.front().p.x=float(i);
        vertices.back().u=-float(i);
        std::vector<unsigned> indices;
        if (i%3u) indices={0u,1u,count-1u};
        const auto expected=vertices;
        const auto triangles=indices;
        refs.push_back(store.stage(vertices,indices));
        const auto& ref=refs.back();
        check(ref.file && !vertices.capacity() && !indices.capacity());
        check((ref.stored<ref.bytes())==(count>3u));
        const auto data=store.read(ref,vertices,indices);
        check(data.vertices.size()==count && std::memcmp(data.vertices.data(),expected.data(),count*sizeof(Vertex))==0);
        check(std::ranges::equal(data.indices,triangles));
        const auto first=store.read(refs.front(),{},{});
        check(first.vertices.front().p.x==1.f);
    }
    for (unsigned i=128;i;--i) {
        const auto data=store.read(refs[i-1u],{},{});
        check(data.vertices.front().p.x==float(i) && data.vertices.back().u==-float(i));
    }
    detail::MeshArchive resident(1024);
    std::vector<Vertex> small(3);
    std::vector<unsigned> indices;
    auto ref=resident.stage(small,indices);
    check(!ref.file && resident.read(ref,small,indices).vertices.data()==small.data());
}

void pageTest() {
    using Pool=dx12::GeometryPages<unsigned>;
    Pool pool;
    struct Record { Pool::Slot slot; unsigned bytes; };
    std::vector<Record> live;
    std::map<unsigned,std::map<unsigned,unsigned>> intervals;
    std::map<unsigned,unsigned> sizes;
    unsigned created=0,retired=0;
    const auto factory=[&](unsigned size) {
        check((size&65535u)==0);
        sizes.emplace(++created,size);
        return created;
    };
    const auto remove=[&](std::size_t n) {
        const auto slot=live[n].slot;
        auto& page=intervals.at(slot.page);
        check(page.erase(slot.offset)==1u);
        check(pool.release(slot)==page.empty());
        if (page.empty()) ++retired;
        live[n]=live.back();
        live.pop_back();
    };
    std::mt19937 random(137);
    for (unsigned i=0;i<50000;++i) {
        if (live.size()>500u && (random()%3u || live.size()>4096u)) remove(random()%live.size());
        const unsigned bytes=i<5000u?144u:1u+unsigned(random()%Pool::limit);
        const auto item=pool.acquire(bytes,i%2u==0,factory);
        auto& page=intervals[item.slot.page];
        check(item.fresh==page.empty());
        const auto offset=item.slot.offset;
        check((offset&15u)==0 && offset+bytes<=sizes.at(item.resource));
        const auto next=page.lower_bound(offset);
        if (next!=page.end()) check(next->first>=offset+bytes);
        if (next!=page.begin()) check(std::prev(next)->second<=offset);
        page.emplace(offset,offset+bytes);
        live.push_back({item.slot,bytes});
        if (i==4999u) check(created<10u);
    }
    while (!live.empty()) remove(live.size()-1u);
    check(created==retired);
}
}
int main() {
    archiveTest();
    pageTest();
    std::cout<<"Archive round trips, interleaved loads and 50000 page allocations passed\n";
}
