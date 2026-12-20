#include "../src/dx12/driving_budget.hpp"
#include "../src/shadow_work.hpp"
#include "../src/dx12/async_schedule.hpp"
#include <frontier/detail/sun_shadow_grid.hpp>
#include <frontier/detail/camera_depth.hpp>

#include <iostream>
#include <cmath>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
namespace shadowTest {
using uint=unsigned;
#include "../src/dx12/shaders/shadow_bounds.inc"
}
namespace reflectionTest {
float smoothstep(float start,float end,float value) {
    const float t=std::clamp((value-start)/(end-start),0.f,1.f);
    return t*t*(3.f-2.f*t);
}
#define JSD_REACH_TEXT(...) __VA_ARGS__
#include "../src/dx12/shaders/reflection_reach.inc"
#undef JSD_REACH_TEXT
}
void reflectionReachTests() {
    using reflectionTest::roadTraceReach;
    using reflectionTest::reflectionRootFraction;
    using reflectionTest::reflectionFilmWeight;
    require(std::abs(reflectionRootFraction(.03f,.09f,1.f)-.25f)<.00001f &&
        reflectionRootFraction(.03f,.09f,0.f)==0.f &&
        reflectionRootFraction(0.f,0.f,1.f)==0.f &&
        reflectionRootFraction(.15f,-.05f,1.f)==0.f,
        "Reflection interpolation crossed a depth discontinuity");
    require(reflectionFilmWeight(1.f,1.f,1.35f,.2f)==1.f &&
        reflectionFilmWeight(0.f,1.f,1.35f,.2f)==0.f &&
        reflectionFilmWeight(1.f,0.f,1.35f,.2f)==0.f &&
        reflectionFilmWeight(1.f,1.f,1.35f,.6f)==0.f &&
        reflectionFilmWeight(1.f,1.f,.2f,.2f)==0.f,
        "Glossy wet receiver weighting leaked onto dry, rough or vertical materials");
    for (float up:{0.f,.72f,.81f,.96f,1.f}) {
        for (float rough:{.08f,.18f,.31f,.42f,.60f,.79f}) {
            float previous=1.f;
            for (int i=0;i<1200;++i) {
                const float z=i*.1f;
                const float reach=roadTraceReach(z,up,rough);
                require(reach>=0.f && reach<=previous+.000001f && previous-reach<.01f,
                    "Road reflection reach must fade continuously with distance");
                if (up<=.72f || z<=14.f)
                    require(reach==1.f,"Vehicle-scale detail and vertical reflections lost trace range");
                if (z>=96.f && up>=.96f)
                    require(reach==0.f,"Horizon road reflections should use the filtered environment");
                previous=reach;
            }
        }
    }
    require(roadTraceReach(46.f,1.f,.10f)==1.f && roadTraceReach(46.f,1.f,.52f)==0.f,
        "Glassy puddles should keep detail farther than broad reflected lobes");
}
void shadowReductionTests() {
    using namespace rf::gfx::dx12;
    using namespace shadowTest;
    for (unsigned i=0;i<=100;++i) {
        const float weight=i*.01f;
        for (unsigned j=0;j<=100;++j) {
            const float mapped=j*.01f;
            const float darkest=std::lerp(1.f,1.f-contactOpacityLimit,weight);
            if (!sunContactCanDarken(mapped,weight))
                require(mapped<=darkest+.000001f,"Skipped a visible sun contact blocker");
        }
    }
    require(!sunContactCanDarken(.5f,.5f) && sunContactCanDarken(.9f,.5f),
        "Sun contact skip must follow both mapped visibility and receiver weight");
    const ComputeSchedule full{true,true,true},withoutFog{false,true,true};
    require(reduceSunDepth(full,3,2048,1920,1080) && !reduceSunDepth(full,2,2048,1920,1080) &&
        !reduceSunDepth(withoutFog,4,2048,1920,1080) && !reduceSunDepth(full,4,2048,960,540),
        "Shadow reduction must reuse an existing cut with enough receivers for the heavy filter");
    // Enumerate each texel footprint, including both sides of tile seams.
    for (unsigned y=1;y<63;++y) for (unsigned x=1;x<63;++x) {
        const bool same=(x-1u)/16u==(x+2u)/16u && (y-1u)/16u==(y+2u)/16u;
        require(shadowFootprintFits(x,y)==same,"A shadow filter outside the reduced tile was accepted");
    }
    // Sweep fractions of a depth code through a sloping receiver. For each
    // fast path, all compared texels must agree even at the worst PCF tap.
    unsigned lit=0,shadowed=0,filtered=0;
    for (unsigned i=0;i<65536;++i) {
        const float low=float(i)/65535.f;
        const float high=std::min(1.f,low+float(i%7u)*.000067f);
        const auto bounds=packShadowBounds(low,high);
        require(float(bounds&65535u)/65535.f<=low && float(bounds>>16u)/65535.f>=high,
            "Packed shadow depth interval lost coverage");
        const float sx=(float(i%19u)-9.f)*.00012f,sy=(float(i%11u)-5.f)*.00018f;
        const float z=low+(float(i%31u)-15.f)*.00025f,band=.000012f;
        const auto result=classifyShadowBounds(bounds,z,std::abs(sx)+std::abs(sy),band);
        if (!result) { ++filtered; continue; }
        if (result==1u) ++lit;
        else ++shadowed;
        for (int dy=-2;dy<=2;++dy) for (int dx=-2;dx<=2;++dx) {
            const float ref=z+float(dx)*sx+float(dy)*sy;
            require(result==1u?low-ref>=band:high-ref<=-band,
                "A slope or penumbra escaped the conservative shadow bounds");
        }
    }
    require(lit && shadowed && filtered,"Missing full light, umbra or penumbra cases");
}
void computeScheduleTests() {
    using namespace rf::gfx::dx12;
    for (const auto disabled:{
            computeSchedule(false,true,1920,1080,900,true,true,2000),
            computeSchedule(true,false,1920,1080,900,true,true,2000),
            computeSchedule(true,true,96,96,900,true,true,2000),
            computeSchedule(true,true,1920,1080,63,true,true,2000),
            computeSchedule(true,true,1920,1080,900,false,false,2000)})
        require(!disabled.fog && !disabled.occlusion && !disabled.particles,
            "Small, unsupported, or dependency-bound draws must stay on the direct list");
    const auto dense=computeSchedule(true,true,1280,720,270,true,true,1539);
    require(dense.fog && dense.occlusion && !dense.particlesWithFog() && dense.particlesWithOcclusion(),
        "Only one dispatch should expand particle axes while shading proceeds");
    require(computeSchedule(true,true,1920,1080,512,true,false,512).particlesWithFog() &&
        !computeSchedule(true,true,1920,1080,512,true,false,511).particles,
        "Fog-only frames share an existing cut for large particle batches");
    require(!computeSchedule(true,true,1920,1080,512,true,true,4194305).particles,
        "Oversized particle batches must not overflow the setup texture");

    ComputeTimeline timeline;
    std::uint64_t published=0,consumed=0;
    auto publish=[&](std::uint64_t serial) {
        require(serial==published+1 && published-consumed<=1,"Compute submissions lost frame order");
        published=serial;
    };
    auto wait=[&](std::uint64_t serial) {
        require(serial==consumed+1 && serial<=published,"Compute consumer ran before its producer");
        consumed=serial;
    };
    // Alternate zero, one and two cuts over many allocator-ring wraps.
    for (unsigned frame=0;frame<128;++frame) {
        const auto cuts=(frame/3u)%3u;
        const auto start=published;
        for (unsigned i=0;i<cuts;++i) {
            timeline.launch(publish,wait);
            require(timeline.pending() && consumed==start+i && published==consumed+1,
                "The direct queue must overlap the current dispatch and retire only prior work");
        }
        timeline.join(wait);
        timeline.join(wait);
        require(!timeline.pending() && published==consumed && consumed==start+cuts,
            "A frame fence must cover all compute data before allocator reuse");
    }
}
void shadowWorkTests() {
    using namespace rf;
    using namespace rf::gfx::detail;
    const auto validate=[](const std::array<bool,64>& dirty,bool full=false) {
        const auto regions=redrawRegions(dirty,full);
        int touched=0;
        PageRect single;
        for (int i=0;i<64;++i) {
            const int x=i%8,y=i/8;
            int visits=0;
            for (const auto& region:regions)
                visits+=x>=region.x0 && x<region.x1 && y>=region.y0 && y<region.y1;
            if (full || dirty[i]) {
                require(visits==1,"Shadow split skipped a dirty page");
                single.add(x,y);
            }
            require(visits<=1,"Shadow regions must not overlap");
            touched+=visits;
        }
        require(touched<=single.area() && (!regions[1].area() || touched+8<=single.area()),
            "Shadow split increased raster work");
        return touched;
    };
    std::array<bool,64> dirty{};
    require(validate(dirty)==0 && validate(dirty,true)==64,"Empty or invalidated shadow pages");
    for (int i=0;i<8;++i) dirty[i]=dirty[i*8]=true;
    require(validate(dirty)==15,"One-page diagonal scroll should preserve 49 of 64 pages");
    unsigned seed=53299;
    for (unsigned i=0;i<4096;++i) {
        for (auto& page:dirty) {
            seed=seed*1664525u+1013904223u;
            page=(seed>>26)<(i%64u);
        }
        validate(dirty);
    }

    const V3 eye{6200,4,-3900};
    const auto view=cameraVisibilityMatrix(eye,{0,0,1},60.f,1.6f,.1f,2300.f);
    const SunReceiverHull midday(view,{0,1,0},.1f);
    require(!midday.contributes({eye+V3{0,0,-80},{1,1,1}}),
        "Caster behind the eye should not reach the forward view at midday");
    require(midday.contributes({eye+V3{0,125,1},{1,1,1}}),
        "High offscreen roof casts onto the road");
    for (V3 sun:{V3{0,1,0},V3{0,.20f,-1},V3{-.9f,.01f,.4f},V3{1,.1f,1},V3{0,-1,0}}) {
        sun=normalized(sun);
        const SunReceiverHull hull(view,sun,.1f);
        for (float z:{.25f,22.f,186.f}) for (float x:{-.92f,.92f}) for (float y:{-.57f,.57f})
            for (float reach:{.1f,32.f,150.f,520.f}) {
                const auto caster=eye+V3{x*z,y*z,z}+sun*reach;
                require(hull.contributes({caster,{.01f,.01f,.01f}}),
                    "A caster on a visible receiver's ray was incorrectly rejected");
            }
    }
}

void shadowGridTests() {
    using namespace rf;
    using gfx::detail::SunShadowGrid;
    const auto budget=gfx::dx12::drivingBudget(1);
    const float pitch=2.f*budget.nearRange/float(budget.nearEdge);
    const V3 road{4096.f,2.f,-6144.f};
    for (const auto sun:{V3{.53f,.12f,-.41f},V3{.26f,.74f,-.52f},V3{0.f,1.f,0.f}}) {
        const SunShadowGrid grid(sun);
        const auto view=grid.snapped(road,pitch,80.f,road);
        const auto jittered=grid.snapped(road+grid.right*(.002f),pitch,80.f,road);
        const auto scrolled=grid.snapped(road+grid.right*pitch,pitch,80.f,road);
        require(view.m==jittered.m,"Sub-texel camera motion inside a grid cell changed the shadow map");
        auto expected=view;
        expected.m[12]-=pitch;
        require(scrolled.m==expected.m,"A one-texel scroll must only shift the light-space origin");
        const auto page=grid.aligned(4096.f,-6144.f,256.f);
        const auto next=grid.aligned(4104.f,-6144.f,256.f);
        const auto delta=transformPoint(page,road)-transformPoint(next,road);
        require(delta.x==8.f && delta.y==0.f && delta.z==0.f,
            "Cached shadow pages must align after a scroll kilometres from the world origin");
        const SunShadowGrid later(sun+V3{.0001f,0.f,.00005f});
        const auto drift=transformPoint(view,road)-transformPoint(later.snapped(road,pitch,80.f,road),road);
        require(std::abs(drift.x)<.002f && std::abs(drift.y)<.002f,
            "Daylight movement must not sweep the texel grid across a parked car");
        for(const auto axis:{grid.right,grid.up}) {
            const float a=grid.phase(road+V3{63.99f,0,0},axis,pitch);
            const float b=grid.phase(road+V3{64.01f,0,0},axis,pitch);
            require(std::abs(std::remainder(a-b,pitch))<.0001f,
                "Camera jitter across a sector seam must not switch texel grids");
        }
    }
    const SunShadowGrid before({.045f,1.f,0.f}),after({.044f,1.f,0.f});
    require(dot(before.right,after.right)>.99999f && dot(before.up,after.up)>.99999f,
        "No shadow-grid rotation discontinuity at overhead sun");
}
}

int main() {
    reflectionReachTests();
    shadowReductionTests();
    computeScheduleTests();
    shadowGridTests();
    shadowWorkTests();
    {
        rf::gfx::detail::CameraDepthCost small{1.7f},broad{1.7f},expensive{1.7f};
        for (unsigned i=0;i<100;++i) {
            small.add({.05f,.05f,.05f},18.f,36);
            broad.add({2.f,2.f,.01f},8.f,36);
            expensive.add({2.f,2.f,.01f},8.f,150000);
        }
        require(!small.worthwhile(1280,720) && broad.worthwhile(1280,720),
            "Subpixel props must not trigger the dense scene depth pass");
        require(!broad.worthwhile(96,96) && !expensive.worthwhile(1280,720) && expensive.worthwhile(1920,1080),
            "Depth policy must account for the triangle budget at the internal resolution");
    }
    using namespace rf::gfx;
    using namespace rf::gfx::dx12;
    Capabilities caps;
    caps.nativeDirect3D12=caps.nvidiaAdapter=caps.hardwareRayTracing=true;
    caps.rayTracingTier=11;
    GraphicsSettings settings;
    settings.textureQuality=TextureQuality::Ultra;
    settings.gpuProfiling=true;
    const auto tier=[&]{ return drivingTier(settings,caps); };
    require(tier()==0u,"Fixed reference captures must preserve the full shader budget");
    settings.gpuTargetHz=30;
    require(tier()==1u,"Native interactive Max must select the first driving tier");
    settings.renderScale=.85f;
    require(tier()==2u,"The first sustained load change must reduce trace work");
    settings.renderScale=2.f/3.f;
    require(tier()==3u,"DLSS Quality and temporal fallback must use the same pass limits");
    caps.vendorUpscaling=true;
    require(tier()==3u,"DLSS availability must not change the trace budget");
    settings.gpuProfiling=false;
    require(tier()==0u,"Unprofiled graphics must not change");
    settings.gpuProfiling=true;
    settings.wireframe=true;
    require(tier()==0u,"Wireframe is outside the budget");
    settings.wireframe=false;
    settings.textureQuality=TextureQuality::Lowest;
    require(tier()==0u,"Minimal has its own 30 Hz path");
    settings.textureQuality=TextureQuality::Ultra;
    for (auto member:{&Capabilities::nativeDirect3D12,&Capabilities::nvidiaAdapter,&Capabilities::hardwareRayTracing}) {
        caps.*member=false;
        require(tier()==0u,"A missing hardware prerequisite must keep reference settings");
        caps.*member=true;
    }
    caps.rayTracingTier=10;
    require(tier()==0u,"DXR 1.0 does not support inline ray queries");

    require(traceExtent(1920,1080,0)==std::array{960u,540u},"Native 1080p reference changed");
    require(traceExtent(3840,2160,0)==std::array{1280u,720u},"Native UHD reference changed");
    require(traceExtent(1920,1080,1)==std::array{800u,450u},"1080p budget must preserve a 16:9 sample grid");
    require(traceExtent(1280,720,3)==std::array{560u,315u},"Quality mode trace resolution");
    const auto native=drivingBudget(0);
    for (unsigned i=1;i<=3u;++i) {
        const auto limit=drivingBudget(i);
        const auto previous=drivingBudget(i-1u);
        require(limit.nearRange*native.nearEdge==native.nearRange*limit.nearEdge,
            "The road shadow texel pitch must remain stable at every tier");
        require(limit.farEdge==drivingBudget(1).farEdge && limit.nearEdge==drivingBudget(1).nearEdge,
            "A scale change should not recreate fixed sun cascades");
        require(limit.fogSlices<previous.fogSlices && limit.aoQuality<=previous.aoQuality &&
            limit.rayRange<=previous.rayRange && limit.rayRange>=180u && limit.reflectionSteps>=20u &&
            limit.reflectionSteps<(i==1u?44u:previous.reflectionSteps),
            "Reduced scale must reduce the workload while retaining city reflections and fog");
        for (unsigned width=1;width<=16384u;width+=97u) {
            for (unsigned height=1;height<=8192u;height+=73u) {
                const auto [w,h]=traceExtent(width,height,i);
                require(w && h && w<=(width+1u)/2 && h<=(height+1u)/2 &&
                    w<=limit.width && h<=limit.height,"Trace extents must be valid at odd, wide and portrait sizes");
                const auto full=traceExtent(width,height,i-1u);
                require(w<=full[0] && h<=full[1],"Trace budgets must decrease monotonically");
            }
        }
    }
    std::cout<<"Direct3D 12 interactive driving budgets passed\n";
}
