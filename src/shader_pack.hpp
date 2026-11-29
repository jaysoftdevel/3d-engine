#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace rf::gfx::detail {
// Cache-local encoding. Literal runs store 1-128 bytes. A match stores 4-131
// bytes using a little-endian distance to already decoded bytes.
inline std::vector<unsigned char> packShader(std::span<const unsigned char> source) {
    constexpr std::size_t buckets=1u<<15;
    std::vector<int> seen(buckets,-1);
    std::vector<unsigned char> output;
    output.reserve(source.size()/2);
    const auto literals=[&](std::size_t first,std::size_t end) {
        while (first<end) {
            const auto count=std::min<std::size_t>(end-first,128);
            output.push_back(static_cast<unsigned char>(count-1));
            output.insert(output.end(),source.begin()+first,source.begin()+first+count);
            first+=count;
        }
    };
    std::size_t start=0,at=0;
    while (at+4<=source.size()) {
        std::uint32_t word=0;
        std::memcpy(&word,source.data()+at,sizeof(word));
        const auto bucket=(word*2654435761u)>>(32-15);
        const int previous=seen[bucket];
        seen[bucket]=int(at);
        if (previous<0 || at-std::size_t(previous)>65535 ||
            std::memcmp(source.data()+previous,source.data()+at,4)!=0) { ++at; continue; }
        const auto length=std::min<std::size_t>(131,source.size()-at);
        std::size_t matched=4;
        while (matched<length && source[std::size_t(previous)+matched]==source[at+matched]) ++matched;
        literals(start,at);
        const auto distance=at-std::size_t(previous);
        output.push_back(static_cast<unsigned char>(128+matched-4));
        output.push_back(static_cast<unsigned char>(distance&255));
        output.push_back(static_cast<unsigned char>(distance>>8));
        at+=matched;
        start=at;
    }
    literals(start,source.size());
    return output;
}

inline bool unpackShader(std::span<const unsigned char> source,std::span<unsigned char> output) {
    std::size_t in=0,out=0;
    while (in<source.size()) {
        const unsigned tag=source[in++];
        if (tag<128) {
            const unsigned count=tag+1;
            if (count>source.size()-in || count>output.size()-out) return false;
            std::memcpy(output.data()+out,source.data()+in,count);
            in+=count;out+=count;
        } else {
            const unsigned count=(tag&127)+4;
            if (source.size()-in<2 || count>output.size()-out) return false;
            const unsigned distance=source[in]|(unsigned(source[in+1])<<8);
            in+=2;
            if (!distance || distance>out) return false;
            for (unsigned n=0;n<count;++n) output[out+n]=output[out+n-distance];
            out+=count;
        }
    }
    return out==output.size();
}
}
