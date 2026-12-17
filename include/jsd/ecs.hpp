#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>
namespace jsd {
struct Entity {
    uint32_t index = ~0u, generation = 0;
    bool operator==(const Entity &) const = default;
    uint64_t value() const { return uint64_t(generation) << 32 | index; }
};
class Registry {
    static constexpr uint32_t invalid = std::numeric_limits<uint32_t>::max();
    static constexpr unsigned bitmapWidth = 64;

    struct Base {
        virtual ~Base() = default;
        virtual void remove(uint32_t) = 0;
    };
    template <class T> struct Pool : Base {
        struct Cell {
            std::optional<T> value;
            uint32_t nextFree = invalid;
        };
        static constexpr std::size_t lookupSize = 64;
        static constexpr std::size_t pageSize = std::clamp(std::size_t{4096} / sizeof(Cell),
                                                            std::size_t{1}, std::size_t{64});
        using LookupPage = std::array<uint32_t, lookupSize>;
        using ComponentPage = std::array<Cell, pageSize>;
        // Entity-to-component entries point into individually allocated pages.
        // A component address stays stable as the owning vectors grow.
        std::vector<std::unique_ptr<LookupPage>> lookup;
        std::vector<std::unique_ptr<ComponentPage>> components;
        uint32_t nextSlot = 0, freeHead = invalid;

        Cell &cell(uint32_t index) {
            return (*components[index / pageSize])[index % pageSize];
        }
        uint32_t *entry(uint32_t entity) {
            const auto page = entity / lookupSize;
            if (page >= lookup.size() || !lookup[page])
                return nullptr;
            return &(*lookup[page])[entity % lookupSize];
        }
        T *get(uint32_t index) {
            const auto mapped = entry(index);
            return mapped && *mapped ? std::addressof(*cell(*mapped - 1).value) : nullptr;
        }
        template <class... A> T &emplace(uint32_t entity, A &&...args) {
            const auto page = entity / lookupSize;
            if (page >= lookup.size())
                lookup.resize(page + 1);
            if (!lookup[page])
                lookup[page] = std::make_unique<LookupPage>();
            auto &mapped = (*lookup[page])[entity % lookupSize];
            if (mapped)
                throw std::invalid_argument("component already exists");

            const bool reuse = freeHead != invalid;
            const uint32_t index = reuse ? freeHead : nextSlot;
            if (index == invalid)
                throw std::length_error("Component index limit reached");
            if (index / pageSize == components.size())
                components.push_back(std::make_unique<ComponentPage>());
            auto &slot = cell(index);
            auto &value = slot.value.emplace(std::forward<A>(args)...);
            if (reuse)
                freeHead = slot.nextFree;
            else
                ++nextSlot;
            mapped = index + 1;
            return value;
        }
        void remove(uint32_t entity) override {
            auto *mapped = entry(entity);
            if (!mapped || !*mapped)
                return;
            const auto index = std::exchange(*mapped, 0) - 1;
            auto &slot = cell(index);
            slot.value.reset();
            slot.nextFree = freeHead;
            freeHead = index;
        }
    };
    std::unordered_map<std::type_index, std::unique_ptr<Base>> pools;
    std::vector<uint32_t> generations, free;
    std::vector<uint64_t> living;
    template <class T> Pool<std::remove_cv_t<T>> *findPool() {
        const auto it = pools.find(typeid(T));
        return it == pools.end() ? nullptr : static_cast<Pool<std::remove_cv_t<T>> *>(it->second.get());
    }
    template <class T> Pool<std::remove_cv_t<T>> &pool() {
        using Type = std::remove_cv_t<T>;
        auto key = std::type_index(typeid(T));
        auto it = pools.find(key);
        if (it == pools.end())
            it = pools.emplace(key, std::make_unique<Pool<Type>>()).first;
        return static_cast<Pool<Type> &>(*it->second);
    }
    static constexpr uint64_t bit(uint32_t i) { return uint64_t{1} << (i % bitmapWidth); }
    bool alive(uint32_t i) const { return (living[i / bitmapWidth] & bit(i)) != 0; }

    std::vector<Entity> liveSnapshot() const {
        std::vector<Entity> snapshot;
        snapshot.reserve(size());
        for (std::size_t word = 0; word < living.size(); ++word) {
            for (auto active = living[word]; active; active &= active - 1) {
                const auto index = static_cast<uint32_t>(
                    word * bitmapWidth + static_cast<unsigned>(std::countr_zero(active)));
                snapshot.push_back({index, generations[index]});
            }
        }
        return snapshot;
    }

  public:
    Entity create() {
        uint32_t i;
        if (free.empty()) {
            if (generations.size() >= invalid)
                throw std::length_error("Entity index limit reached");
            i = static_cast<uint32_t>(generations.size());
            if (i / bitmapWidth == living.size())
                living.push_back(0);
            generations.push_back(0);
        } else {
            i = free.back();
            free.pop_back();
        }
        living[i / bitmapWidth] |= bit(i);
        return {i, generations[i]};
    }
    bool valid(Entity e) const {
        return e.index < generations.size() && alive(e.index) && generations[e.index] == e.generation;
    }
    void destroy(Entity e) {
        if (!valid(e))
            return;
        if (free.size() == free.capacity())
            free.reserve(std::max(std::size_t{16}, free.size() * 2));
        for (auto &[type, p] : pools) {
            (void)type;
            p->remove(e.index);
        }
        living[e.index / bitmapWidth] &= ~bit(e.index);
        generations[e.index]++;
        free.push_back(e.index);
    }
    template <class T, class... A> T &emplace(Entity e, A &&...args) {
        if (!valid(e))
            throw std::invalid_argument("stale entity");
        return pool<T>().emplace(e.index, std::forward<A>(args)...);
    }
    template <class T> T *get(Entity e) {
        if (!valid(e))
            return nullptr;
        auto *storage = findPool<T>();
        return storage ? storage->get(e.index) : nullptr;
    }
    template <class T> void remove(Entity e) {
        if (valid(e))
            if (auto *storage = findPool<T>())
                storage->remove(e.index);
    }
    template <class... T, class F> void each(F fn) {
        const auto storage = std::tuple{findPool<T>()...};
        if (!std::apply([](auto *...pool) { return (pool && ...); }, storage))
            return;
        // Snapshot membership is based on live entities. A callback can add
        // components to another entity before that entity is visited.
        for (auto e : liveSnapshot()) {
            if (!valid(e))
                continue;
            const auto components = std::apply([&](auto *...pool) {
                return std::tuple<T *...>{pool->get(e.index)...};
            }, storage);
            std::apply([&](auto *...component) {
                if ((component && ...))
                    fn(e, *component...);
            }, components);
        }
    }
    std::size_t size() const { return generations.size() - free.size(); }
};
} // namespace jsd
