#include "jsd/audio.hpp"
#include "jsd/asset_package.hpp"
#include "jsd/pcm_audio.hpp"
#include <bit>
#include <cstring>
#include <fstream>
namespace jsd {
namespace {
struct Wave {
    std::vector<unsigned char> bytes;
    std::size_t offset{},frames{},bytesPerSample{};
    unsigned channels{},rate{},format{};

    unsigned u16(std::size_t p) const { return unsigned(bytes[p]) | (unsigned(bytes[p+1])<<8); }
    std::uint32_t u32(std::size_t p) const { return u16(p) | (std::uint32_t(u16(p+2))<<16); }
    float sample(std::size_t p) const {
        if (format==1) return float(std::bit_cast<std::int16_t>(std::uint16_t(u16(p))))*(1.f/32768.f);
        const float value=std::bit_cast<float>(u32(p));
        if (!std::isfinite(value)) throw std::runtime_error("nonfinite WAV sample");
        return std::clamp(value,-1.f,1.f);
    }
};

Wave readWave(const std::filesystem::path& path) {
    Wave wave;
    wave.bytes=readAssetFile(path);
    const auto* bytes=wave.bytes.data();
    if (wave.bytes.size()<44 || std::memcmp(bytes,"RIFF",4) || std::memcmp(bytes+8,"WAVE",4))
        throw std::runtime_error("invalid WAV");
    const std::size_t end=std::size_t(wave.u32(4))+8;
    if (end<44 || end>wave.bytes.size()) throw std::runtime_error("truncated WAV");
    unsigned bits=0,align=0;
    std::size_t count=0;
    for (std::size_t p=12;p+8<=end;) {
        const std::size_t bytesInChunk=wave.u32(p+4),data=p+8;
        if (bytesInChunk>end-data) throw std::runtime_error("truncated WAV chunk");
        if (!std::memcmp(bytes+p,"fmt ",4)) {
            if (bytesInChunk<16) throw std::runtime_error("short WAV format");
            wave.format=wave.u16(data);
            wave.channels=wave.u16(data+2);
            wave.rate=wave.u32(data+4);
            align=wave.u16(data+12);
            bits=wave.u16(data+14);
        } else if (!std::memcmp(bytes+p,"data",4)) {
            wave.offset=data;
            count=bytesInChunk;
        }
        p=data+bytesInChunk+(bytesInChunk&1);
    }
    wave.bytesPerSample=bits/8;
    if ((wave.format!=1 && wave.format!=3) || (wave.channels!=1 && wave.channels!=2) ||
        wave.rate<8000 || wave.rate>192000 || (wave.format==1 && bits!=16) || (wave.format==3 && bits!=32) ||
        !count || align!=wave.channels*wave.bytesPerSample || count%align)
        throw std::runtime_error("WAV requires aligned PCM16 or float32 mono/stereo");
    wave.frames=count/align;
    return wave;
}
}

std::shared_ptr<AudioClip> loadWav(const std::filesystem::path& path) {
    const auto wave=readWave(path);
    auto out=std::make_shared<AudioClip>();
    out->sampleRate=wave.rate;
    out->channels=wave.channels;
    out->samples.resize(wave.frames*wave.channels);
    for (std::size_t i=0;i<out->samples.size();++i)
        out->samples[i]=wave.sample(wave.offset+i*wave.bytesPerSample);
    return out;
}

audio::PcmBuffer audio::loadMonoPcm(const std::filesystem::path& path) {
    const auto wave=readWave(path);
    PcmBuffer pcm{wave.rate,std::vector<std::int16_t>(wave.frames)};
    for (std::size_t i=0;i<wave.frames;++i) {
        const auto at=wave.offset+i*wave.bytesPerSample*wave.channels;
        if (wave.format==1 && wave.channels==1) {
            pcm.samples[i]=std::bit_cast<std::int16_t>(std::uint16_t(wave.u16(at)));
            continue;
        }
        float sample=wave.sample(at);
        if (wave.channels==2) sample=.5f*(sample+wave.sample(at+wave.bytesPerSample));
        pcm.samples[i]=std::int16_t(std::clamp(std::lround(sample*32768.f),-32768l,32767l));
    }
    return pcm;
}
void audio::spliceLoop(PcmBuffer& pcm,float seconds) {
    if (!std::isfinite(seconds) || seconds<0.f || seconds>.1f)
        throw std::invalid_argument("Invalid PCM loop blend length");
    const auto overlap=std::min(pcm.samples.size()/12u,std::size_t(float(pcm.sampleRate)*seconds));
    if (overlap<2) return;
    const auto end=pcm.samples.size()-overlap;
    for (std::size_t i=0;i<overlap;++i) {
        const float fraction=float(i)/float(overlap-1u);
        const float weight=fraction*fraction*(3.f-2.f*fraction);
        pcm.samples[i]=static_cast<std::int16_t>(std::lround((1.f-weight)*pcm.samples[end+i]+weight*pcm.samples[i]));
    }
    pcm.samples.resize(end);
    std::int64_t sum=0;
    for (auto sample:pcm.samples) sum+=sample;
    const int center=int(sum/std::int64_t(end));
    for (auto& sample:pcm.samples)
        sample=static_cast<std::int16_t>(std::clamp(int(sample)-center,-32768,32767));
}
void audio::repairLoopSeam(PcmBuffer& pcm,float seconds) {
    if (!std::isfinite(seconds) || seconds<0.f || seconds>.1f)
        throw std::invalid_argument("Invalid PCM loop blend length");
    const auto length=pcm.samples.size();
    const auto count=std::min(length/8u,std::size_t(float(pcm.sampleRate)*seconds));
    if (count<2) return;
    const auto& samples=pcm.samples;
    const float headSlope=float(samples[1])-float(samples[0]);
    const float tailSlope=float(samples[length-1])-float(samples[length-2]);
    const float joinSlope=(headSlope+tailSlope)*.5f;
    const float seamOffset=(float(samples[0])-float(samples[length-1])-joinSlope)*.5f;
    auto storage=[&](std::size_t index,float offset) {
        pcm.samples[index]=std::int16_t(std::clamp(std::lround(float(pcm.samples[index])+offset),-32768l,32767l));
    };
    for (std::size_t i=0;i<count;++i) {
        const float t=float(i)/float(count-1);
        const float taper=1.f-t*t*(3.f-2.f*t);
        storage(i,-seamOffset*taper);
        storage(length-1-i,seamOffset*taper);
    }
}
float audio::pcmRms(const PcmBuffer& pcm) noexcept {
    if (pcm.samples.empty()) return 0.f;
    double power=0.;
    for (const auto sample:pcm.samples) power+=double(sample)*sample;
    return float(std::sqrt(power/double(pcm.samples.size()))*(1./32768.));
}
Sound AudioMixer::play(std::shared_ptr<const AudioClip> clip, V3 p, float gain, bool loop, bool spatial) {
    if (!clip || clip->samples.empty() || (clip->channels != 1 && clip->channels != 2) ||
        clip->sampleRate == 0 || !std::isfinite(gain))
        throw std::invalid_argument("invalid sound");
    std::lock_guard lock(mutex);
    if (voices.size() >= 128)
        throw std::runtime_error("voice budget exhausted");
    Sound id{next++};
    voices.push_back({id, std::move(clip), 0, p, gain, loop, spatial});
    return id;
}
bool AudioMixer::update(Sound s, V3 p, float gain, bool spatial) {
    if (!std::isfinite(gain) || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
        throw std::invalid_argument("invalid voice update");
    std::lock_guard lock(mutex);
    for (auto &v : voices) if (v.sound.id == s.id) {
        v.position = p; v.gain = std::max(0.f, gain); v.spatial = spatial;
        return true;
    }
    return false;
}
void AudioMixer::stop(Sound s) {
    std::lock_guard lock(mutex);
    std::erase_if(voices, [&](auto &v) { return v.sound.id == s.id; });
}
void AudioMixer::setListener(V3 p, V3 r) {
    std::lock_guard lock(mutex);
    listener = p;
    right = rf::normalized(r);
}
void AudioMixer::mix(std::span<float> out, unsigned rate) {
    if (out.size() % 2 || rate == 0)
        throw std::invalid_argument("stereo output required");
    std::fill(out.begin(), out.end(), 0.f);
    std::lock_guard lock(mutex);
    for (auto &v : voices) {
        size_t frames = v.clip->samples.size() / v.clip->channels;
        V3 delta = v.position - listener;
        float dist = rf::length(delta), pan = v.spatial ? rf::dot(rf::normalized(delta), right) : 0,
              attenuation = v.spatial ? 1 / (1 + .04f * dist * dist) : 1;
        float left = std::sqrt((1 - pan) * .5f) * v.gain * attenuation,
              r = std::sqrt((1 + pan) * .5f) * v.gain * attenuation;
        if (!v.initialized) { v.left = left; v.right = r; v.initialized = true; }
        const float smooth = 1.f - std::exp(-1.f / (rate * .025f));
        for (size_t frame = 0; frame < out.size() / 2; frame++) {
            v.left += (left - v.left) * smooth;
            v.right += (r - v.right) * smooth;
            if (v.cursor >= frames) {
                if (v.loop)
                    v.cursor = std::fmod(v.cursor, double(frames));
                else
                    break;
            }
            size_t a = size_t(v.cursor), b = std::min(a + 1, frames - 1);
            float t = static_cast<float>(v.cursor - static_cast<double>(a));
            float l = rf::mix(v.clip->samples[a * v.clip->channels], v.clip->samples[b * v.clip->channels],
                              t),
                  rightSample = v.clip->channels == 2
                                    ? rf::mix(v.clip->samples[a * 2 + 1], v.clip->samples[b * 2 + 1], t)
                                    : l;
            out[frame * 2] += l * v.left;
            out[frame * 2 + 1] += rightSample * v.right;
            v.cursor += double(v.clip->sampleRate) / rate;
        }
    }
    std::erase_if(voices,
                  [](auto &v) { return !v.loop && v.cursor >= v.clip->samples.size() / v.clip->channels; });
    for (auto &sample : out)
        sample = rf::clamp(sample, -1, 1);
}
AudioDevice::AudioDevice(AudioMixer &m) : mixer(m) {
    if (SDL_Init(vl::sdl::audio) < 0)
        throw std::runtime_error(SDL_GetError());
    SDL_AudioSpec desired{}, obtained{};
    desired.freq = 48000;
    desired.format = 0x8120;
    desired.channels = 2;
    desired.samples = 512;
    desired.userdata = &mixer;
    desired.callback = [](void *data, U8 *stream, int bytes) {
        auto *m = static_cast<AudioMixer *>(data);
        m->mix({reinterpret_cast<float *>(stream), size_t(bytes) / sizeof(float)}, 48000);
    };
    device = SDL_OpenAudioDevice(nullptr, 0, &desired, &obtained, 0);
    if (!device)
        throw std::runtime_error(SDL_GetError());
    SDL_PauseAudioDevice(device, 0);
}
AudioDevice::~AudioDevice() {
    if (device)
        SDL_CloseAudioDevice(device);
}
} // namespace jsd
