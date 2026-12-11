#pragma once

#include <algorithm>
#include <utility>
#include <vector>

namespace rf::gfx {

template<class Distance>
void sortMeshRequests(std::vector<unsigned>& requests,
                      std::vector<std::pair<float,unsigned>>& priorities,
                      Distance distance) {
    if (requests.size()<2) return;
    priorities.clear();
    priorities.reserve(requests.size());
    for (const auto id:requests) priorities.emplace_back(distance(id),id);
    std::sort(priorities.begin(),priorities.end());
    std::ranges::transform(priorities,requests.begin(),&std::pair<float,unsigned>::second);
}

} // namespace rf::gfx
