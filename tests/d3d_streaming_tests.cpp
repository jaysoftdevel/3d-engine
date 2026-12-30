#include "../src/dx11/stream_demand.hpp"
#include "../src/dx12/geometry_pages.hpp"
#include "../src/dx12/geometry_writes.hpp"
#include "../src/dx12/residency_budget.hpp"
#include "../src/dx12/vapour_budget.hpp"
#include "../src/dx12/upload_page_cache.hpp"
#include <frontier/detail/light_clusters.hpp>
#include <frontier/punctual.hpp>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <vector>

using namespace rf::gfx;
namespace {
void require(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}

void lightCoverage() {
    constexpr unsigned width=1280,height=720;
    const auto projection=rf::perspective(1.1f,float(width)/height,.08f,800.f);
    std::array<Light,5> lamps{};
    std::vector<detail::ProjectedLight> bounds;
    std::vector<detail::LightSliceClip> clips;
    for (unsigned i=0;i<lamps.size();++i) {
        auto& lamp=lamps[i];
        lamp.position={float(i)-1.5f,-.5f,-4.f};
        lamp.falloff=LightFalloff::Punctual;
        lamp.type=i<3u?LightType::Spot:LightType::Point;
        lamp.spotPattern=i<2u?SpotPattern::TrafficLowBeam:SpotPattern::Circular;
        lamp.direction=rf::normalized({.08f,-.028f,-1.f});
        lamp.outerCone=lowBeamHalfAngle;
        lamp.radius=i==4u?0.f:i<3u?100.f:2.5f;
        if (i==1u) lamp.sourceSpan={.24f,0.f,0.f};
        const auto projected=detail::projectEmitter(i,projection,.08f,800.f,lamp.position,lamp.direction,lamp);
        require(projected.has_value(),"test light outside the frustum");
        bounds.push_back(*projected);
        clips.emplace_back(*projected,lamp,lamp.direction,rf::Mat4::identity(),projection);
    }
    std::vector<std::array<unsigned,2>> ranges;
    std::vector<unsigned> indices;
    const auto before=detail::buildLightGrid(bounds,width,height,5,12,true,16384,ranges,indices,&projection);
    const auto grid=detail::buildLightGrid(bounds,width,height,5,12,true,16384,ranges,indices,&projection,clips);
    require(grid.shift==before.shift && grid.references<before.references,"beam clipping or tile budget changed");
    // Sample both sides of tile and logarithmic depth boundaries. Each
    // contributing receiver must still find its lamp in submission order.
    std::array<unsigned,5> hits{};
    for (float depth:{3.99f,4.01f,4.5f,6.f,7.99f,8.f,16.f,32.f,64.f}) {
        for (unsigned y=0;y<height;y+=7) for (unsigned x=0;x<width;x+=9) {
            const rf::V3 p{((float(x)+.5f)*2.f/width-1.f)*depth/projection.m[0],
                (1.f-(float(y)+.5f)*2.f/height)*depth/projection.m[5],-depth};
            const auto row=detail::lightDepthSlice(depth,grid.slices)*grid.rows+(y>>grid.shift);
            const auto [first,count]=ranges.at(row*grid.columns+(x>>grid.shift));
            require(first+count<=indices.size(),"light list outside the upload");
            const auto list=std::span(indices).subspan(first,count);
            require(std::is_sorted(list.begin(),list.end()),"light order changed");
            for (unsigned i=0;i<lamps.size();++i) if (punctualWeight(lamps[i],p)>0.f) {
                ++hits[i];
                require(std::binary_search(list.begin(),list.end(),i),"contributing light removed");
            }
        }
    }
    for (auto count:hits) require(count>0u,"unexercised light");
}

void firstRequest() {
    dx11::StreamDemand demand;
    std::vector<unsigned> queue;
    for (unsigned frame=0;frame<1000u;++frame) {
        demand.request(queue,42u,std::numeric_limits<float>::max());
        require(queue.size()==1u && queue[0]==42u,"first request was lost");
        demand.request(queue,42u,100.f);
        demand.request(queue,42u,12.f);
        demand.request(queue,42u,60.f);
        require(queue.size()==1u && demand.distance==12.f,"nearest demand must win once");
        queue.clear();
        demand={};
    }
}

void plumeCoverage() {
    dx12::VapourBudget plume;
    plume.include(ParticleStyle::LightCone,4.f,20.f,1.f,1.f);
    plume.include(ParticleStyle::Rain,1.f,30.f,1.f,1.f);
    plume.include(ParticleStyle::Steam,1.f,1.f,-1.f,1.f);
    plume.include(ParticleStyle::WaterMist,.2f,.25f,2.f,1.5f);
    require(plume.radiusScale()==1.f && plume.area<.03f,"ordinary spray and other effects kept");
    for (unsigned i=0;i<512;++i) {
        plume.include(ParticleStyle::Smoke,.18f,.22f,2.f,1.5f);
        const float gain=plume.radiusScale();
        require(gain>0.f && gain<=1.f && gain*gain*plume.area<=1.40001f,"dense plume exceeds budget");
    }
    float size=.2f,alpha=.16f;
    dx12::VapourBudget::apply(ParticleStyle::Light,plume.radiusScale(),size,alpha);
    require(size==.2f && alpha==.16f,"light intensity or size changed");
    dx12::VapourBudget::apply(ParticleStyle::WaterMist,plume.radiusScale(),size,alpha);
    require(size<.2f && alpha>.16f && alpha<=.32f,"mist radius or depth compensation");
}

void meshRecency() {
    using namespace dx12;
    MeshRecency queue;
    std::vector<MeshRecency::Link> links(65537);
    for (unsigned i=1;i<links.size();++i) queue.use(links[i],i,1,128);
    require(!queue.victim(1) && queue.size()==65536,"loaded meshes must be pinned");
    for (unsigned i=1;i<=64000;++i) {
        queue.use(links[i],i,2,128);
        queue.use(links[i],i,2,128);
    }
    require(queue.pinned(2)==64000u*128 && queue.pinned(3)==0,"duplicate or stale pins");
    for (unsigned i=64001;i<=65536;++i) {
        require(queue.victim(2)==i,"evicted requested or out-of-order mesh");
        queue.remove(links[i],128);
    }
    require(!queue.victim(2) && queue.victim(3)==1u,"read-ahead protection lost");
    queue.remove(links[1],128);
    queue.remove(links[57],128);
    queue.remove(links[64000],128);
    queue.use(links[1],1,3,1024);
    require(queue.victim(3)==2 && queue.pinned(3)==1024 && queue.size()==63998,"recycle or unlink failed");
    MeshRecency single;
    MeshRecency::Link link;
    single.use(link,3,1,16);
    single.remove(link,16);
    require(!single.size() && !single.pinned(1) && !single.victim(2),"last link not retired");
}

void localResidency() {
    using namespace dx12;
    constexpr auto mib=detail::streamMiB;
    constexpr auto gib=1024ull*mib;
    const auto plan=[](std::uint64_t dedicated,std::uint64_t budget,std::uint64_t usage,
                       bool nvidia=true,bool uma=false) {
        return residencyBudget(dedicated,budget,usage,320u*mib,960u*mib,nvidia,uma);
    };
    for (auto fallback:{plan(12*gib,0,0),plan(4*gib,3*gib,0),plan(12*gib,10*gib,2*gib,true,true)}) {
        require(fallback.limits.meshes==96u*mib && fallback.limits.textureDetail==384u*mib &&
            fallback.limits.meshUpload==3u*mib && fallback.limits.copyMipUpload==0u,
            "unknown, small or unified memory did not retain the bounded fallback");
    }
    const auto ordinary=plan(12*gib,10*gib,4*gib,false).limits;
    const auto roomy=plan(12*gib,10*gib,4*gib).limits;
    require(ordinary.meshes==640u*mib && ordinary.copyMipUpload==24u*mib &&
        roomy.meshes>ordinary.meshes && roomy.textureDetail>ordinary.textureDetail &&
        roomy.copyMipUpload==32u*mib && roomy.directMipUpload==4u*mib,
        "healthy discrete cache and transfer rates");
    const auto smaller=plan(8*gib,7*gib,3*gib).limits;
    require(smaller.copyMipUpload==24u*mib && smaller.meshUpload==8u*mib,
        "prepared 4K block-compressed level can fit the mid-tier copy lane");
    const auto squeezed=plan(12*gib,10*gib,9*gib);
    require(!squeezed.pressure && squeezed.limits.meshes==320u*mib &&
        squeezed.limits.textureDetail==960u*mib && !squeezed.limits.copyMipUpload,
        "transient reserve dip must stop expansion without flushing warm data");
    for (auto pressure:{plan(12*gib,10*gib,11*gib),plan(8*gib,12*gib,8*gib)}) {
        require(pressure.pressure && pressure.limits.meshes==288u*mib &&
            pressure.limits.textureDetail==864u*mib && !pressure.limits.copyMipUpload,
            "pressure must honor both DXGI and physical capacity, trimming cold data in steps");
    }
    for (unsigned used=0;used<=13000;used+=7) {
        auto p=plan(12*gib,10*gib,used*mib);
        const auto free=10*gib-std::min<std::uint64_t>(10*gib,used*mib);
        const auto growth=remainingBytes(p.limits.meshes,320u*mib)+remainingBytes(p.limits.textureDetail,960u*mib);
        require(growth<=remainingBytes(free,10*gib/6u)*7u/8u,"combined cache grant exceeded available room");
    }
    const auto first=copyAllowance(roomy.copyMipUpload,0,0,false);
    require(first.fits(16u*mib,22u*mib) && !first.fits(64u*mib,86u*mib),
        "oversized levels must go directly to sliced uploads");
    const auto second=copyAllowance(roomy.copyMipUpload,1,70u*mib,false);
    require(second.upload==16u*mib && second.destinations==10u*mib && !second.fits(8u*mib,11u*mib),
        "a second batch must fit both the upload and destination windows");
    require(!copyAllowance(roomy.copyMipUpload,2,20u*mib,false).upload &&
        !copyAllowance(roomy.copyMipUpload,1,10u*mib,true).upload &&
        copyAllowance(roomy.copyMipUpload,0,0,true).upload==8u*mib &&
        !copyAllowance(smaller.copyMipUpload,1,70u*mib,false).destinations,
        "backpressure or a smaller budget must stop additional copy submissions");
    constexpr auto driving=evictionAllowance(true,false,false);
    constexpr auto urgent=evictionAllowance(true,false,true);
    constexpr auto loading=evictionAllowance(false,false,false);
    constexpr auto pressure=evictionAllowance(true,true,false);
    static_assert(driving.meshes==128u && driving.mips==12u);
    static_assert(urgent.meshes==loading.meshes && urgent.mips==driving.mips && loading.mips==~0u);
    static_assert(pressure.meshes==48u && pressure.mips==4u);
    const auto preferred=[](unsigned a,unsigned b) { return a%9u==b%9u?a<b:a%9u>b%9u; };
    std::vector<unsigned> candidates;
    for (unsigned i=0;i<1024;++i) candidates.push_back((i*37u)%1024u);
    auto expected=candidates;
    std::ranges::sort(expected,preferred);
    for (unsigned count:{0u,4u,48u,driving.meshes,driving.mips,1024u,~0u}) {
        auto ordered=candidates;
        orderForEviction(ordered,count,preferred);
        const auto n=std::min<std::size_t>(ordered.size(),count);
        require(std::equal(ordered.rbegin(),ordered.rbegin()+n,expected.rbegin()),
            "partial pressure trim changed the deterministic eviction order");
    }
}

void visibleCopies() {
    using namespace dx12;
    constexpr auto mib=detail::streamMiB;
    constexpr auto room=copyAllowance(32*mib,0,0,false);
    constexpr auto busy=copyAllowance(32*mib,2,0,false);
    constexpr auto loading=copyWork(true,true,true,false,false,room,10,20);
    constexpr auto remainder=copyWork(false,false,true,false,false,room,10,0);
    static_assert(loading==CopyWork::Loading && remainder==CopyWork::Remainder);
    static_assert(copyWork(false,false,true,false,false,room,10,1)==CopyWork::Forecast);
    static_assert(copyWork(true,false,true,false,false,room,10,20)==CopyWork::Disabled);
    static_assert(copyWork(true,true,false,false,false,room,10,20)==CopyWork::Disabled);
    static_assert(copyWork(true,true,true,false,false,busy,10,20)==CopyWork::Disabled);
    static_assert(copyWork(true,true,true,true,false,room,10,20)==CopyWork::Disabled);
    static_assert(copyWork(true,true,true,false,true,room,10,20)==CopyWork::Disabled);
    static_assert(copyWork(true,true,true,false,false,room,3,20)==CopyWork::Disabled);
    static_assert(!copyCandidate(loading,true,4,0,0,16*mib));
    static_assert(!copyCandidate(loading,false,4,2,0,4*mib));
    static_assert(!copyCandidate(loading,false,4,0,0,64*1024u));
    static_assert(copyCandidate(loading,false,4,0,0,16*mib));
    static_assert(!copyCandidate(remainder,false,0,0,0,0)); // already handled by DIRECT
    static_assert(copyCandidate(remainder,true,1,0,0,4*mib));
    static_assert(copyCandidate(CopyWork::Forecast,true,4,2,0,4*mib));
    std::vector<std::pair<float,unsigned>> requests(24u);
    const auto oneMiB=[](unsigned){ return detail::streamMiB; };
    require(!exceedsDirectSlice(requests,24u*mib,oneMiB),"a final direct batch must finish this pass");
    require(exceedsDirectSlice(requests,24u*mib-1u,oneMiB),"large view should permit parallel copies");
    requests.resize(loadingTextureAllocations+1);
    require(exceedsDirectSlice(requests,80u*mib,oneMiB),"direct allocation limit ignored");
}

void uploadLifetime() {
    using namespace dx12;
    using Clock=std::chrono::steady_clock;
    const auto now=Clock::time_point{}+std::chrono::seconds(30);
    struct Page { std::size_t size,used; Clock::time_point lastUsed; };
    static_assert(!matchingUploadPage(32u*uploadPageSize,256u));
    static_assert(!matchingUploadPage(32u*uploadPageSize,2u*uploadPageSize));
    static_assert(matchingUploadPage(2u*uploadPageSize,uploadPageSize+100u));
    static_assert(matchingUploadPage(uploadPageSize,256u));
    std::vector<Page> pages(24u,Page{uploadPageSize,uploadPageSize,{}});
    pages.insert(pages.begin(),{32u*uploadPageSize,32u*uploadPageSize,{}});
    recycleUploadPages(pages,now);
    require(pages.size()==25u,"recently used upload pages must survive");
    recycleUploadPages(pages,now+std::chrono::milliseconds(20));
    std::size_t reserved=0;
    for (const auto& page:pages) reserved+=page.size;
    require(reserved<=2u*uploadPageSize+spareUploadBytes,"idle burst escaped the spare limit");
    recycleUploadPages(pages,now+uploadPageIdleLimit);
    require(pages.size()==2u,"expired upload pages were retained");
}

void pageCopies() {
    dx12::GeometryPages<unsigned> pool;
    dx12::GeometryWrites<unsigned> writes;
    unsigned generated=0,previous=0,barriers=0,publications=0;
    std::set<unsigned> writing;
    const auto publish=[&](std::span<const unsigned> pages) {
        require(!pages.empty() && pages.size()<=writes.capacity,"invalid page batch");
        for (auto page:pages) require(writing.erase(page)==1u,"invalid read transition");
        require(writing.empty(),"missing page at boundary");
        ++publications;
        barriers+=static_cast<unsigned>(pages.size());
    };
    const auto copy=[&](unsigned size,bool staged) {
        const auto part=pool.acquire(size,staged,[&](unsigned){ return ++generated; });
        const bool changed=writes.begin(part.resource,publish);
        require(changed==writing.insert(part.resource).second,"duplicate write transition");
        previous+=part.fresh?1u:2u;
        if (changed && !part.fresh) ++barriers;
        return part.slot;
    };
    // Exercise page reuse, bounded publication, draws and upload-list splits.
    // These are synthetic writes, not timing samples from a GPU.
    for (unsigned i=0;i<50000u;++i) {
        const auto slot=copy(144u*(1u+(i*37u)%64u),i%3u==0u);
        if (i%7u==0u) pool.release(slot);
        if (i%1019u==0u) {
            writes.flush(publish);
            require(writing.empty(),"page still writable at draw");
        }
    }
    writes.flush(publish);
    writes.flush(publish);
    require(writing.empty() && barriers<previous/2u,"geometry barriers were not batched");
    std::cout<<"50000 modeled pooled mesh copies: "<<previous<<" individual barriers, "
             <<barriers<<" grouped barriers, "<<publications<<" publication calls\n";
}
}
int main() {
    lightCoverage();
    firstRequest();
    meshRecency();
    plumeCoverage();
    localResidency();
    visibleCopies();
    pageCopies();
    uploadLifetime();
    std::cout<<"Request order, residency limits, copy backpressure, eviction, recycling and draw boundaries passed\n";
}
