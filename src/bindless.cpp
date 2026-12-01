#include "internal.hpp"
#include "shaders.hpp"
#include <algorithm>

namespace rf::gfx {
using namespace vl;

void Renderer::Impl::initializeBindless() {
    if (!caps.bindlessTextures)
        return;
    std::string source = shader::sceneFragment;
    const std::string maps = "uniform sampler2D albedoMap,normalMap,ormMap,emissiveMap,brdfMap;";
    const auto at = source.find(maps);
    if (at == std::string::npos)
        return;
    source.replace(at, maps.size(),
                   "layout(bindless_sampler) uniform sampler2D albedoMap,normalMap,ormMap,emissiveMap;"
                   "uniform sampler2D brdfMap;");
    source.replace(0, 17, "#version 420 core");
    source.insert(source.find('\n') + 1, "#extension GL_ARB_bindless_texture : require\n");
    schedule(bindlessSceneProgram, false, shader::meshVertex, std::move(source));
}
void Renderer::Impl::releaseBindlessTable() {
    for (std::size_t n = 0; n < bindlessFallback.size(); ++n)
        if (bindlessFallback[n]) {
            gl.MakeTextureHandleNonResident(bindlessFallbackHandle[n]);
            gl.DeleteTextures(1, &bindlessFallback[n]);
            bindlessFallback[n] = 0;
        }
}
void Renderer::Impl::releaseBindless(GpuTexture &t) {
    if (!t.bindlessObject)
        return;
    gl.MakeTextureHandleNonResident(t.bindlessHandle);
    gl.DeleteTextures(1, &t.bindlessObject);
    t.bindlessObject = 0;
    t.bindlessHandle = 0;
}
namespace {
unsigned long long makeResident(vl::GL &gl, unsigned texture) {
    const auto handle = gl.GetTextureHandle(texture);
    gl.MakeTextureHandleResident(handle);
    return handle;
}
} // namespace
unsigned long long Renderer::Impl::bindlessHandleFor(GpuTexture &t) {
    // Streamed textures change their sampling state as mips arrive, which an existing handle forbids.
    if (t.pixels.empty() || !t.mips.empty())
        return 0;
    const int cap = std::min(caps.maxTextureSize, textureEdgeLimit(settings().textureQuality));
    const float scale = std::min(1.f, float(cap) / float(std::max(t.width, t.height)));
    const int w = std::max(1, int(t.width * scale)), h = std::max(1, int(t.height * scale));
    if (t.bindlessHandle && t.bindlessWidth == w && t.bindlessHeight == h && t.bindlessSrgb == t.srgb)
        return t.bindlessHandle;
    releaseBindless(t);
    std::vector<unsigned char> resized;
    const unsigned char *pixels = t.pixels.data();
    if (w != t.width || h != t.height) {
        resized.resize(std::size_t(w) * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int x0 = x * t.width / w, x1 = std::max(x0 + 1, (x + 1) * t.width / w);
                const int y0 = y * t.height / h, y1 = std::max(y0 + 1, (y + 1) * t.height / h);
                unsigned sum[4]{};
                for (int sy = y0; sy < y1; ++sy)
                    for (int sx = x0; sx < x1; ++sx)
                        for (int c = 0; c < 4; ++c)
                            sum[c] += t.pixels[(std::size_t(sy) * t.width + sx) * 4 + c];
                const unsigned count = unsigned((x1 - x0) * (y1 - y0));
                for (int c = 0; c < 4; ++c)
                    resized[(std::size_t(y) * w + x) * 4 + c] = static_cast<unsigned char>(sum[c] / count);
            }
        pixels = resized.data();
    }
    gl.GenTextures(1, &t.bindlessObject);
    gl.BindTexture(GL_TEXTURE_2D, t.bindlessObject);
    gl.TexImage2D(GL_TEXTURE_2D, 0, t.srgb ? 0x8C43 : GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    gl.GenerateMipmap(GL_TEXTURE_2D);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2703);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x2901);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x2901);
    if (caps.anisotropicFiltering)
        gl.TexParameterf(GL_TEXTURE_2D, 0x84FE, settings().anisotropy);
    t.bindlessHandle = makeResident(gl, t.bindlessObject);
    t.bindlessWidth = w;
    t.bindlessHeight = h;
    t.bindlessSrgb = t.srgb;
    return t.bindlessHandle;
}
bool Renderer::Impl::bindlessEligible(const Material &m) {
    if (m.virtualTexture.value)
        return false;
    for (const auto id : {m.albedoTexture, m.normalTexture, m.ormTexture, m.emissiveTexture}) {
        if (!id.value)
            continue;
        const auto found = textures.find(id.value);
        if (found == textures.end() || found->second.pixels.empty() || !found->second.mips.empty())
            return false;
    }
    if (!bindlessFallback[0]) {
        // Unset maps still need a valid handle: opaque white, a flat normal, white ORM and no emission.
        const std::array<std::array<unsigned char, 4>, 4> neutral{{{255, 255, 255, 255}, {128, 128, 255, 255},
                                                                    {255, 255, 255, 255}, {0, 0, 0, 255}}};
        for (std::size_t n = 0; n < neutral.size(); ++n) {
            gl.GenTextures(1, &bindlessFallback[n]);
            gl.BindTexture(GL_TEXTURE_2D, bindlessFallback[n]);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, neutral[n].data());
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            bindlessFallbackHandle[n] = makeResident(gl, bindlessFallback[n]);
        }
    }
    return true;
}
} // namespace rf::gfx
