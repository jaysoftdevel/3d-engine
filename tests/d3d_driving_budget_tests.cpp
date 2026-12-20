#include "../src/dx12/driving_budget.hpp"
#include <frontier/detail/sun_shadow_grid.hpp>

#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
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
    shadowGridTests();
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
