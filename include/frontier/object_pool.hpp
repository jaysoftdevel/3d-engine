#pragma once

#include <cstddef>
#include <ranges>
#include <utility>
#include <vector>

namespace rf {

// Bounded slots for reusable effect records. Keep iteration in emission
// order (translucent sprites). Expiring a particle only moves slot IDs.
// Slots have pool lifetime, so T should be a lightweight value type.
template<class T>
class ObjectPool {
    std::vector<T> slots_;
    std::vector<unsigned> live_,free_;
public:
    explicit ObjectPool(unsigned budget=0) { resetBudget(budget); }
    void resetBudget(unsigned budget) {
        clear();
        slots_.resize(budget);
        live_.reserve(budget);
        free_.reserve(budget);
        free_.clear();
        for (auto i=budget;i>0;--i) free_.push_back(i-1);
    }
    void clear() {
        for (auto i:live_) free_.push_back(i);
        live_.clear();
    }
    std::size_t size() const { return live_.size(); }
    bool push_back(T value) {
        if (free_.empty()) return false;
        const auto i=free_.back();
        slots_[i]=std::move(value);
        live_.push_back(i);
        free_.pop_back();
        return true;
    }
    template<class Predicate>
    void eraseIf(Predicate expired) {
        std::size_t keep=0;
        for (auto i:live_) {
            if (expired(slots_[i])) free_.push_back(i);
            else live_[keep++]=i;
        }
        live_.resize(keep);
    }
    auto active() {
        return live_ | std::views::transform([this](unsigned i)->T& {return slots_[i];});
    }
};
}
