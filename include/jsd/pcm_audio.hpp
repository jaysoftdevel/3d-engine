#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace jsd::audio {
struct PcmBuffer {
    unsigned sampleRate{};
    std::vector<std::int16_t> samples;
};

// Call on the loading thread. Keep the buffer alive and immutable during playback.
PcmBuffer loadMonoPcm(const std::filesystem::path&);

struct PcmVoice {
    double cursor{};

    void reset(const PcmBuffer& pcm,float phase=0.f) noexcept {
        cursor=double(pcm.samples.size())*std::clamp(phase,0.f,.999999f);
    }
    bool finished(const PcmBuffer& pcm) const noexcept { return cursor>=double(pcm.samples.size()); }

    // step is source frames per output frame. The caller keeps it finite and nonnegative.
    float next(const PcmBuffer& pcm,double step,bool loop) noexcept {
        const auto length=pcm.samples.size();
        if (finished(pcm)) return 0.f;
        const auto a=std::size_t(cursor);
        const auto b=a+1<length?a+1:loop?0:a;
        const float fraction=float(cursor-double(a));
        const float start=float(pcm.samples[a]),end=float(pcm.samples[b]);
        cursor+=step;
        if (loop && cursor>=double(length)) {
            cursor-=double(length);
            if (cursor>=double(length)) cursor=std::fmod(cursor,double(length));
        }
        return (start+fraction*(end-start))*(1.f/32768.f);
    }
};

struct OnePole {
    float value{};

    static float coefficient(float cutoff,unsigned sampleRate) noexcept {
        constexpr float tau=6.28318530718f;
        const float rate=float(sampleRate);
        return -std::expm1(-tau*std::clamp(cutoff,0.f,rate*.49f)/rate);
    }
    float process(float input,float alpha) noexcept {
        value+=alpha*(input-value);
        return value;
    }
};

inline float smoothing(float seconds,unsigned sampleRate) noexcept {
    return -std::expm1(-1.f/(seconds*float(sampleRate)));
}
}
