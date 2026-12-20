#pragma once
#include <string>
#include <frontier/frontier.hpp>
#include <frontier/culling.hpp>
#include <atomic>
#include <fstream>
#include "process_id.hpp"
#include "../src/instance_packing.hpp"
#include "../src/queue_order.hpp"
#include "../src/dx12/upload_page_cache.hpp"

template <class Check> void processingTests(Check check) {
    using namespace rf;
    using namespace rf::gfx;
    for (int i = 0; i < 5; ++i) {
        GraphicsPreset preset;
        check(parseGraphicsPreset(name(GraphicsPreset(i)), preset) && int(preset) == i,
              "all five preset names parse without ambiguity");
        auto settings = graphicsPreset(preset);
        check(settings.renderScale == 1 && !settings.wireframe && settings.autoFocus,
              "presets keep native resolution, textured surfaces and autofocus");
    }
    auto maximum = GraphicsSettings::max();
    check(maximum.bloom == Quality::Ultra && maximum.depthOfField == Quality::Ultra &&
          maximum.shadows == Quality::Ultra && maximum.terrainTessellation == Quality::Ultra,
          "max preset selects the highest effect quality");
    GraphicsPreset alias;
    check(parseGraphicsPreset("ultra", alias) && alias == GraphicsPreset::Max &&
          parseGraphicsPreset("balanced", alias) && alias == GraphicsPreset::Medium,
          "legacy preset aliases remain accepted");
    check(!parseGraphicsPreset("unknown", alias), "invalid preset is rejected");
    auto path = std::filesystem::temp_directory_path() / ("jsd-focus-settings-" + std::to_string(jsdTestProcessId()));
    auto settings = GraphicsSettings::max();
    settings.autoFocus = false;
    settings.focusAdaptation = 7.25f;
    std::string error;
    check(saveSettings(path, settings, error), "autofocus settings save");
    auto restored = GraphicsSettings::minimal();
    check(loadSettings(path, restored, error) && restored == settings,
          "preset, manual focus and focus response roundtrip exactly");
    { std::ofstream file(path); file << "version=1\nauto_focus=2\n"; }
    check(!loadSettings(path, restored, error) && restored == settings,
          "invalid autofocus settings leave current configuration unchanged");
    std::filesystem::remove(path);
    Jobs pool(2);
    std::vector<unsigned> values(10000);
    pool.parallelFor(values.size(), 512, [&](size_t lo, size_t hi) {
        for (size_t i = lo; i < hi; ++i) values[i] = unsigned(i * i);
    });
    bool complete = true;
    for (size_t i = 0; i < values.size(); ++i) complete &= values[i] == i * i;
    check(complete, "parallel work partitions every element exactly once");
    {
        struct TestDraw { unsigned instance; };
        std::vector<TestDraw> draws(11001);
        std::vector<std::size_t> order;
        std::vector<unsigned> storage,slots(draws.size(),~0u);
        for (std::size_t i=draws.size();i>0;--i) {
            draws[i-1].instance=unsigned(i*5u);
            if (i%4u!=0u) order.push_back(i-1);
        }
        rf::gfx::detail::packInstances(pool,draws,order,storage,slots);
        bool packed=storage.size()==order.size();
        for (unsigned i=0;packed && i<draws.size();++i)
            packed=i%4u==3u?slots[i]==~0u:slots[i]<storage.size() && order[slots[i]]==i &&
                storage[slots[i]]==draws[i].instance;
        check(packed,"parallel instance packing preserves batch order, inverse slots and culled holes");
        order.resize(3);
        rf::gfx::detail::packInstances(pool,draws,order,storage);
        check(storage.size()==3 && storage.back()==draws[order.back()].instance,
              "compact GPU source gathering reuses large-frame storage without stale instances");
        order.clear();
        for (std::size_t i=0;i<16123;++i) order.push_back(16123-i);
        std::vector<std::size_t> scratch,expected=order;
        const auto depth=[](std::size_t a,std::size_t b) { return a%77u>b%77u; };
        std::stable_sort(expected.begin(),expected.end(),depth);
        rf::gfx::detail::orderQueue(pool,order,scratch,depth);
        check(order==expected,"uneven parallel draw queue preserves equal-depth submission order");
    }
    auto nested = pool.submit([&] {
        return pool.parallelFor(100, 1, [](size_t, size_t) {});
    });
    check(nested.get() == 1, "nested parallel work avoids worker-pool deadlocks");
    std::atomic<bool> callerNested{false};
    pool.parallelFor(128, 4, [&](size_t lo, size_t) {
        if (lo == 0) callerNested = pool.parallelFor(128, 4, [](size_t, size_t) {}) == 1;
    });
    check(callerNested, "parallel range callbacks can nest on the submitter");
    std::atomic<unsigned> visits{0};
    bool propagated = false;
    try {
        pool.parallelFor(10000, 512, [&](size_t lo, size_t) {
            ++visits;
            if (lo == 0) throw std::runtime_error("expected worker error");
        });
    } catch (const std::runtime_error &) { propagated = true; }
    check(propagated && visits == std::min(pool.count() + 1u, availableHardwareThreads()),
          "parallel processing joins all lanes and propagates failures");
    check(pool.submit([] { return 7; }).get() == 7, "the pool accepts work after a batch failure");
    const V3 eye{218.f,12.f,-143.f};
    const auto heading=normalized(V3{.42f,-.1f,1.f});
    const CullingFrustum frustum(cameraVisibilityMatrix(eye,heading,70.f,16.f/9.f,.06f,7400.f),
                                eye,heading,7400.f);
    bool sameMasks=true;
    for (int x=-11;x<=11;++x) for (int z=-8;z<33;++z) {
        const VisibilityBounds box{eye+V3{float(x)*147.f,float(x*z%19)*8.f,float(z)*260.f},{36.f,23.f,63.f}};
        const int sides=frustum.clip(box,0x0f),depth=frustum.clip(box,0x30);
        const int expected=sides<0 || depth<0?CullingFrustum::outside:sides|depth;
        sameMasks=sameMasks && frustum.clip(box)==expected;
    }
    check(sameMasks, "packed frustum planes preserve scalar visibility and child masks");
    using namespace rf::gfx::dx12;
    using Clock=std::chrono::steady_clock;
    struct ScratchPage { size_t size,used; Clock::time_point lastUsed; };
    const auto reused=Clock::time_point{}+std::chrono::seconds(30);
    std::vector<ScratchPage> pages{{uploadPageSize,0,{}},{uploadPageSize,0,{}},
        {uploadPageSize,0,{}},{2u*uploadPageSize,1024,{}},{3u*uploadPageSize,0,{}}};
    recycleUploadPages(pages,reused);
    check(pages.size()==3 && pages.back().size==2u*uploadPageSize && !pages.back().used,
          "the retired upload slot retains its warm pages and recently active large page");
    recycleUploadPages(pages,reused+uploadPageIdleLimit);
    check(pages.size()==2 && pages.front().size==uploadPageSize && pages.back().size==uploadPageSize,
          "a cold upload burst returns its extra pages after the idle limit");
}

template <class Check> void autofocusGraphicsTests(Check check, rf::gfx::Renderer &renderer) {
    using namespace rf;
    using namespace rf::gfx;
    auto settings = GraphicsSettings::legacy();
    settings.viewDistance = 64;
    settings.depthOfField = Quality::Low;
    settings.focusAdaptation = 6;
    renderer.setSettings(settings);
    auto draw = [&](float z, float cameraZ = 0, bool box = true) {
        Environment environment;
        environment.deltaSeconds = 1.f / 60;
        renderer.begin({{0, 0, cameraZ}, {0, 0, 1}, 60, .08f}, environment);
        if (box) renderer.primitive(Primitive::Box, {{0, 0, z}, {2, 2, 2}, 0});
        renderer.end();
        renderer.check();
    };
    auto directory = std::filesystem::temp_directory_path() / ("jsd-focus-" + std::to_string(jsdTestProcessId()));
    auto focus = [&] {
        std::filesystem::remove_all(directory);
        renderer.captureBuffers(directory);
        float value = -1;
        std::ifstream(directory / "autofocus.txt") >> value;
        return value;
    };
    draw(8);
    check(std::abs(focus() - 7) < .03f, "autofocus acquires the actual center surface depth");
    draw(24);
    float transition = focus();
    check(transition > 7 && transition < 23, "autofocus adapts smoothly instead of jumping");
    for (int i = 0; i < 60; ++i) draw(24);
    check(std::abs(focus() - 23) < .1f, "autofocus converges on the new subject");
    draw(24, 12);
    check(std::abs(focus() - 11) < .03f, "camera cuts reacquire focus immediately");
    for (int i = 0; i < 90; ++i) draw(0, 12, false);
    check(std::abs(focus() - 64) < .2f, "empty sky converges to the far focus distance");
    unsigned passes = renderer.statistics().postPasses;
    settings.autoFocus = false;
    settings.focusDistance = 11;
    renderer.setSettings(settings);
    draw(24, 12);
    check(renderer.statistics().postPasses + 1 == passes,
          "manual focus omits the autofocus pass while retaining depth of field");
    std::filesystem::remove_all(directory);
    renderer.begin({{0, 0, 0}, {0, 0, 1}, 60, .08f});
    for (int i = 0; i < 8192; ++i)
        renderer.primitive(Primitive::Box, {{1000.f + i, 0, 5}, {1, 1, 1}, 0});
    renderer.end();
    renderer.check();
    check(renderer.statistics().preparationWorkers <= availableHardwareThreads() &&
          (availableHardwareThreads() == 1 || renderer.statistics().preparationWorkers > 1),
          "large scenes prepare draws across available CPU cores");
}
