#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace rf::gfx::detail {
class SampleBudget {
public:
    void observe(double milliseconds,int targetHz) {
        if (targetHz<=0 || !std::isfinite(milliseconds) || milliseconds<=0.) return;
        const double limit=1000./targetHz;
        milliseconds=std::min(milliseconds,limit*3.);
        average_=average_>0.?average_+.09*(milliseconds-average_):milliseconds;
        if (average_>limit*1.06) {
            under_=0;
            if (++over_>=12 && level_<3) { ++level_; over_=0; }
        } else if (average_<limit*.75) {
            over_=0;
            if (++under_>=90 && level_>0) { --level_; under_=0; }
        } else {
            under_=over_=0;
        }
        over_=std::min(over_,12u);
        under_=std::min(under_,90u);
    }
    unsigned level() const { return level_; }
    int samples(int full,int floor) const {
        if (!full) return 0;
        constexpr std::array factors{100,82,67,53};
        return std::max(std::min(full,floor),(full*factors[level_]+50)/100);
    }
private:
    double average_{};
    unsigned level_{},over_{},under_{};
};
}
