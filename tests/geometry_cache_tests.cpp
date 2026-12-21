#include "../src/mesh_archive.hpp"
#include "../src/dx12/geometry_pages.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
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

void forecastTest() {
    using Archive=detail::MeshArchive;
    Archive store(0);
    std::vector<Archive::Ref> refs;
    std::vector<unsigned> order;
    const auto add=[&](unsigned count) {
        const auto id=static_cast<unsigned>(refs.size());
        std::vector<Vertex> vertices(count);
        vertices.front().p.x=static_cast<float>(id);
        vertices.back().u=-vertices.front().p.x;
        std::vector<unsigned> indices{0u,1u,count-1u};
        refs.push_back(store.stage(vertices,indices));
        order.push_back(id);
    };
    const auto lookup=[&](unsigned id)->const auto& { return refs.at(id); };
    const auto await=[&](unsigned id) {
        const auto timeout=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while (!store.ready(refs[id]) && std::chrono::steady_clock::now()<timeout)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(store.ready(refs[id]));
    };
    const auto verify=[&](unsigned id) {
        const auto mesh=store.read(refs[id],{},{});
        check(mesh.vertices.front().p.x==static_cast<float>(id) &&
            mesh.vertices.back().u==-static_cast<float>(id) &&
            mesh.indices.size()==3u && mesh.indices.back()==mesh.vertices.size()-1u);
    };
    // Empty and RAM-only requests do not start a worker.
    store.prime(order,lookup);
    check(store.ready({}));
    for (unsigned i=0;i<Archive::maxRequests+10u;++i) add(i%2u?3u:300u);
    store.prime(order,lookup);
    // Append to the same chunk and exercise an urgent synchronous draw
    // while the worker is reading prior entries.
    add(600u);
    verify(order.back());
    await(Archive::maxRequests-1u);
    check(!store.ready(refs[Archive::maxRequests]));
    for (unsigned i=0;i<Archive::maxRequests;++i) verify(i);

    // Flip the forecast mid-decode. Dropped ready and queued items must
    // not survive the new selection, even with repeated frame updates.
    std::reverse(order.begin(),order.end());
    store.prime(order,lookup);
    order.resize(3);
    for (unsigned turn=0;turn<20u;++turn) store.prime(order,lookup);
    await(order.back());
    check(!store.ready(refs[0]));
    for (unsigned id:order) verify(id);
    store.prime({},lookup);
    verify(0);
    order.clear();
    constexpr unsigned vertices=(2u<<20)/sizeof(Vertex);
    constexpr unsigned admitted=Archive::maxDecodedBytes/(vertices*sizeof(Vertex)+3u*sizeof(unsigned));
    for (unsigned i=0;i<=admitted;++i) add(vertices);
    store.prime(order,lookup);
    await(order[admitted-1u]);
    check(!store.ready(refs[order.back()]));
    store.prime({},lookup);
    check(!store.ready(refs[order.front()]));
    store.prime(order,lookup); // Safe teardown with in-flight jobs.
}

void backgroundStagingTest() {
    using Archive=detail::MeshArchive;
    Archive store(0);
    std::vector<unsigned> empty;
    std::vector<Vertex> base(3);
    base.front().p.x=72.f;
    std::vector<Archive::Ref> refs{store.stage(base,empty)};
    const auto lookup=[&](unsigned id)->const auto& { return refs.at(id); };
    const unsigned zero=0;
    Archive::View live{};
    {
        // Stall the reader at the file cursor before putting writes on the
        // same worker. Neither staging nor first use may wait on the worker.
        std::lock_guard blocked(refs.front().file->cursor);
        store.prime(std::span(&zero,1u),lookup);
        {
            auto batch=store.tryBackground();
            check(bool(batch) && !store.tryBackground());
            for (unsigned i=1;i<=Archive::maxWrites;++i) {
                std::vector<Vertex> vertices(i%2u?3u:399u);
                vertices.front().p.x=float(i);
                const auto n=static_cast<unsigned>(vertices.size());
                std::vector<unsigned> indices{0u,1u,n-1u};
                const auto* address=vertices.data();
                refs.push_back(store.stage(vertices,indices));
                const auto& ref=refs.back();
                check(!vertices.capacity() && !indices.capacity() && store.ready(ref));
                check(ref.bytes()==n*sizeof(Vertex)+3u*sizeof(unsigned));
                live=store.read(ref,{},{});
                check(live.vertices.data()==address && live.vertices.front().p.x==float(i));
                check(live.indices.back()==n-1u);
            }
            // Oversized submissions preserve the original RAM geometry.
            std::vector<Vertex> extra(3);
            auto beyond=store.stage(extra,empty);
            check(!beyond.bytes() && extra.size()==3u);
        }
        check(!store.tryBackground());
        check(!store.ready(refs.front()));
    }
    const auto timeout=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while (store.ready(refs.back()) && std::chrono::steady_clock::now()<timeout) {
        store.prime({},lookup);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(!store.ready(refs.back()) && bool(store.tryBackground()));
    // Publication cannot invalidate a view borrowed until the next read.
    check(live.vertices.front().p.x==float(Archive::maxWrites));
    for (unsigned i=1;i<refs.size();++i) {
        const auto data=store.read(refs[i],{},{});
        check(data.vertices.front().p.x==float(i) && data.indices.back()+1u==data.vertices.size());
    }
    // Leaving the scope restores synchronous explicit loading.
    std::vector<Vertex> fresh(3);
    check(bool(store.stage(fresh,empty).file));

    // The byte cap also applies when the count limit has not been reached.
    // Tear down with outstanding writes and with their handles discarded.
    auto batch=store.tryBackground();
    check(bool(batch));
    for (unsigned i=0;i<Archive::maxWriteBytes/(2u<<20);++i) {
        std::vector<Vertex> vertices((2u<<20)/sizeof(Vertex));
        check(store.stage(vertices,empty).bytes()>0u);
    }
    std::vector<Vertex> over((2u<<20)/sizeof(Vertex));
    check(!store.stage(over,empty).bytes() && !over.empty());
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
    forecastTest();
    backgroundStagingTest();
    pageTest();
    std::cout<<"Archive round trips, nonblocking staging, bounded forecast, interleaved loads and 50000 page allocations passed\n";
}
