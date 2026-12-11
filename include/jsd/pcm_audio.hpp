#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <type_traits>
#include <vector>

namespace jsd::audio {
struct PcmBuffer {
    unsigned sampleRate{};
    std::vector<std::int16_t> samples;
};

// Call on the loading thread. Keep the buffer alive and immutable during playback.
PcmBuffer loadMonoPcm(const std::filesystem::path&);
void spliceLoop(PcmBuffer&,float seconds=.0024f);
// Taper the boundary of an already looped recording without changing its duration.
void repairLoopSeam(PcmBuffer&,float seconds=.004f);
float pcmRms(const PcmBuffer&) noexcept;

template<class Frame>
class RealtimeSnapshot {
public:
    static_assert(std::is_trivially_copyable_v<Frame> && std::atomic<std::uint32_t>::is_always_lock_free);
    // Exactly one producer and one consumer may use the two ends of the exchange.
    void publish(const Frame& frame) noexcept {
        slots_[write_]=frame;
        write_=middle_.exchange(write_|dirty,std::memory_order_acq_rel)&~dirty;
    }
    bool consume(Frame& frame) noexcept {
        if (!(middle_.load(std::memory_order_acquire)&dirty)) return false;
        read_=middle_.exchange(read_,std::memory_order_acq_rel)&~dirty;
        frame=slots_[read_];
        return true;
    }
private:
    static constexpr std::uint32_t dirty=4u;
    std::array<Frame,3> slots_{};
    alignas(64) std::atomic<std::uint32_t> middle_{1};
    alignas(64) std::uint32_t write_=2,read_=0;
};

struct PcmVoice {
    double cursor{};

    void reset(const PcmBuffer& pcm,float phase=0.f) noexcept {
        cursor=double(pcm.samples.size())*std::clamp(phase,0.f,.999999f);
    }
    // Seek to a finite source position while retaining the fractional sample.
    void seekLoop(const PcmBuffer& pcm,double sourceFrame) noexcept {
        const double length=double(pcm.samples.size());
        cursor=0.;
        if (length==0.) return;
        cursor=sourceFrame>=0. && sourceFrame<length?sourceFrame:std::fmod(sourceFrame,length);
        if (cursor<0.) cursor+=length;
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

    float nextLoopCubic(const PcmBuffer& pcm,double step) noexcept {
        const auto size=pcm.samples.size();
        if (size<4 || finished(pcm)) return next(pcm,step,true);
        const auto i=std::size_t(cursor),j=i+1<size?i+1:0;
        const float fraction=float(cursor-double(i));
        const float a=pcm.samples[i?i-1:size-1],b=pcm.samples[i],c=pcm.samples[j],d=pcm.samples[j+1<size?j+1:0];
        cursor+=step;
        if (cursor>=double(size)) {
            cursor-=double(size);
            if (cursor>=double(size)) cursor=std::fmod(cursor,double(size));
        }
        return (b+.5f*fraction*((c-a)+fraction*((2.f*a-5.f*b+4.f*c-d)+fraction*(3.f*(b-c)+d-a))))*
            (1.f/32768.f);
    }

    float nextLoopFiltered(const PcmBuffer& pcm,double step) noexcept {
        if (step<=1.5 || pcm.samples.size()<4 || finished(pcm)) return nextLoopCubic(pcm,step);
        const double center=cursor;
        const float sample=nextLoopCubic(pcm,step);
        const double span=step/3.;
        PcmVoice neighbor;
        neighbor.seekLoop(pcm,center-span);
        const float before=neighbor.nextLoopCubic(pcm,0.);
        neighbor.seekLoop(pcm,center+span);
        const float after=neighbor.nextLoopCubic(pcm,0.);
        const float weight=float(std::min(1.,step-1.5));
        return sample+(before+after-2.f*sample)*(weight/3.f);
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

struct LoopTone {
    OnePole brightness,softness,body;

    float process(float sample,float lowpass,float lowBody,float warmth) noexcept {
        const float filtered=brightness.process(sample,lowpass);
        const float top=softness.process(filtered,lowpass);
        return filtered+(top-filtered)*.54f+body.process(filtered,lowBody)*warmth;
    }
};

struct StereoPeakLimiter {
    void configure(unsigned rate) noexcept { recovery=-std::expm1(-1.f/(.061f*float(rate))); }
    void process(float& left,float& right) noexcept {
        const float peak=std::max(std::abs(left),std::abs(right));
        const float aim=peak>.955f?.955f/peak:1.f;
        gain=std::min(aim,gain+recovery*(1.f-gain));
        left*=gain;
        right*=gain;
    }
private:
    float gain=1.f,recovery{};
};

inline float smoothing(float seconds,unsigned sampleRate) noexcept {
    return -std::expm1(-1.f/(seconds*float(sampleRate)));
}
}
