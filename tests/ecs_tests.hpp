#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <jsd/ecs.hpp>

inline void ecsStorageTests(const std::function<void(bool, const char *)> &test) {
    using jsd::Entity;
    using jsd::Registry;
    struct alignas(64) FixedComponent {
        explicit FixedComponent(int number) : value(number) {}
        FixedComponent(const FixedComponent &) = delete;
        FixedComponent &operator=(const FixedComponent &) = delete;
        int value{};
    };

    Registry registry;
    std::array<Entity, 290> ids{};
    for (auto &id : ids)
        id = registry.create();
    auto *stable = &registry.emplace<FixedComponent>(ids.front(), 17);
    for (std::size_t i = 1; i < ids.size(); ++i)
        registry.emplace<FixedComponent>(ids[i], int(i));
    for (std::size_t i = 1; i < 260; ++i)
        registry.remove<FixedComponent>(ids[i]);
    for (std::size_t i = 1; i < 260; ++i)
        registry.emplace<FixedComponent>(ids[i], int(i + 1000));
    test(registry.get<const FixedComponent>(ids.front()) == stable && stable->value == 17 &&
         reinterpret_cast<std::uintptr_t>(stable) % alignof(FixedComponent) == 0 &&
         registry.get<FixedComponent>(ids[197])->value == 1197,
         "ECS page growth and slot reuse preserve stable aligned component pointers");

    for (std::size_t i = 1; i < ids.size(); ++i)
        if (i != 63 && i != 64 && i != 67 && i != 128 && i != 289)
            registry.destroy(ids[i]);
    registry.emplace<int>(ids[0], 10);
    registry.emplace<int>(ids[64], 64);
    registry.emplace<int>(ids[67], 67);
    registry.emplace<int>(ids[289], 89);
    Entity replacement;
    std::vector<uint32_t> visited;
    registry.each<const int, FixedComponent>([&](Entity e, const int &number, FixedComponent &) {
        visited.push_back(e.index);
        if (number == 10) {
            registry.emplace<int>(ids[63], 63);
            registry.destroy(ids[64]);
            replacement = registry.create();
            registry.emplace<int>(replacement, 87);
            registry.emplace<FixedComponent>(replacement, 96);
            registry.remove<int>(ids[67]);
            registry.emplace<float>(ids[128], .75f);
            registry.destroy(e);
        }
    });
    test(visited == std::vector<uint32_t>{0, 63, 289} && replacement.index == 64 &&
         !registry.valid(ids[64]) && registry.valid(replacement),
         "ECS snapshot orders live entities and applies callback changes at visit time");
    visited.clear();
    registry.each([&](Entity e) { visited.push_back(e.index); });
    test(visited == std::vector<uint32_t>{63, 64, 67, 128, 289} && registry.size() == visited.size(),
         "ECS empty component query visits live entities in ascending index order");

    struct CheckedComponent {
        explicit CheckedComponent(bool fail) {
            if (fail)
                throw std::invalid_argument("fixture construction");
        }
    };
    registry.remove<CheckedComponent>(replacement);
    bool rejected = false;
    try {
        registry.emplace<CheckedComponent>(replacement, true);
    } catch (const std::invalid_argument &) {
        rejected = true;
    }
    const bool absent = registry.get<CheckedComponent>(replacement) == nullptr;
    auto *restored = &registry.emplace<CheckedComponent>(replacement, false);
    bool duplicate = false;
    try {
        registry.emplace<CheckedComponent>(replacement, false);
    } catch (const std::invalid_argument &) {
        duplicate = true;
    }
    test(rejected && absent && duplicate && restored == registry.get<CheckedComponent>(replacement),
         "ECS rolls back a failed component construction and rejects duplicate components");
}
