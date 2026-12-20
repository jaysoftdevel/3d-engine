#include <bit>
#include "internal.hpp"
#include "frontier/detail/sun_shadow_grid.hpp"

#include <algorithm>

namespace rf::gfx {
using namespace vl;

namespace {
constexpr int pages = 8;
constexpr float zStep = 64.f;
constexpr unsigned depthBit = 0x100, nearest = 0x2600, readFramebuffer = 0x8CA8, drawFramebuffer = 0x8CA9;

std::uint64_t mix(std::uint64_t hash, std::uint64_t value) {
    return (hash ^ value) * 1099511628211ull;
}
std::uint64_t bits(float value) {
    return std::bit_cast<std::uint32_t>(value);
}
} // namespace

bool Renderer::Impl::pagedShadowsActive() const {
    return settings().pagedShadows && shadowFbo && shadowScratchFbo;
}
std::uint64_t Renderer::Impl::pagedCasterHash(const SunShadowCaster &c, unsigned level) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::uint64_t value : {std::uint64_t(c.mesh), std::uint64_t(c.revision), std::uint64_t(c.maskTexture),
                                std::uint64_t(c.maskObject), std::uint64_t(unsigned(c.maskMip)),
                                std::uint64_t(unsigned(c.alphaMode)), bits(c.alphaCutoff), bits(c.alpha),
                                bits(c.windStrength), bits(c.waveStrength), std::uint64_t(unsigned(c.waterMotion)),
                                std::uint64_t(c.windWeightFromAlpha),
                                std::uint64_t(c.damageStamp), bits(c.tireRadius), bits(c.tireCompression), std::uint64_t(level)})
        h = mix(h, value);
    for (float value : c.model)
        h = mix(h, bits(value));
    return h;
}
void Renderer::Impl::allocatePagedShadows() {
    pagedCascades = {};
    previousPagedCasters.clear();
    if (!settings().pagedShadows || !shadowSize)
        return;
    shadowScratch = texture(shadowSize, shadowSize, 0x81A6, 0x1902, GL_FLOAT);
    gl.BindTexture(GL_TEXTURE_2D, shadowScratch);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nearest);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nearest);
    gl.GenFramebuffers(1, &shadowScratchFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, shadowScratchFbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, shadowScratch, 0);
    gl.DrawBuffer(0);
    gl.ReadBuffer(0);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        releasePagedShadows();
    }
}
void Renderer::Impl::releasePagedShadows() {
    if (shadowScratchFbo)
        gl.DeleteFramebuffers(1, &shadowScratchFbo);
    if (shadowScratch)
        gl.DeleteTextures(1, &shadowScratch);
    shadowScratchFbo = shadowScratch = 0;
    pagedCascades = {};
}

// A camera-centred orthographic box whose xy origin moves in whole pages and whose depth reference moves in coarse
// steps. Everything that would make a cached page invalid is recorded so the next frame can compare.
Mat4 Renderer::Impl::pagedCascadeMatrix(int c, float end, float casterReach, V3 sun) {
    const float tanHalf = std::tan(camera.fovDegrees * pi / 360.f);
    const float aspect = float(outputWidth) / float(std::max(outputHeight, 1));
    // The far corner of the frustum slice is the farthest point the cascade must hold from the camera.
    const float reach = end * std::sqrt(1.f + tanHalf * tanHalf * (1.f + aspect * aspect));
    // Half a page of slack keeps the camera inside the tile wherever the origin snaps.
    const float extent = std::ceil(reach * 8.f / 7.f / 4.f) * 4.f;
    const float pageWorld = extent / 4.f;
    const detail::SunShadowGrid grid(sun);
    PagedCascade state;
    state.valid = true;
    state.sun = sun;
    state.right = grid.right;
    state.up = grid.up;
    state.extent = extent;
    const float texel = 2.f * extent / float(shadowSize / 2);
    // Wider sectors for coarser cascades stagger their seams, keeping all
    // other levels reusable when a single grid changes its pivot.
    const double sector = 128 << c;
    const float x = grid.phase(camera.position, state.right, texel, sector);
    const float y = grid.phase(camera.position, state.up, texel, sector);
    state.ix = int(std::lround((dot(camera.position, state.right) - x) / pageWorld));
    state.iy = int(std::lround((dot(camera.position, state.up) - y) / pageWorld));
    state.axis = std::round(dot(camera.position, grid.sun) / zStep) * zStep;
    pagedNext[c] = state;
    const float toEye = casterReach + zStep;
    const auto projection = orthographic(-extent, extent, -extent, extent, .1f, toEye + extent + zStep);
    const auto matrix = [&](const PagedCascade &page) {
        return projection * grid.aligned(float(page.ix) * pageWorld + x, float(page.iy) * pageWorld + y, page.axis + toEye);
    };
    // Reproject the previous page indices with today's pivot. Cached texels
    // can scroll only when their original projection is still exact.
    auto &previous = pagedCascades[c];
    if (previous.valid && matrix(previous).m != shadowMatrices[c].m)
        previous.valid = false;
    return matrix(state);
}

void Renderer::Impl::renderPagedShadows(int previousCascades) {
    const int tile = shadowSize / 2, pageTexels = tile / pages;
    std::array<std::array<bool, pages * pages>, 4> dirty{};
    std::array<bool, 4> everything{};

    // Casters that appeared, vanished or changed since the cached frame mark the pages they touch.
    const auto byHash = [](const PagedCaster &a, const PagedCaster &b) { return a.hash < b.hash; };
    std::sort(pagedCasters.begin(), pagedCasters.end(), byHash);
    std::sort(previousPagedCasters.begin(), previousPagedCasters.end(), byHash);
    std::vector<DrawBounds> changed;
    for (std::size_t i = 0, j = 0; i < pagedCasters.size() || j < previousPagedCasters.size();) {
        if (j == previousPagedCasters.size() || (i < pagedCasters.size() && pagedCasters[i].hash < previousPagedCasters[j].hash))
            changed.push_back(pagedCasters[i++].bounds);
        else if (i == pagedCasters.size() || previousPagedCasters[j].hash < pagedCasters[i].hash)
            changed.push_back(previousPagedCasters[j++].bounds);
        else {
            // Wind and water move a caster without changing what identifies it.
            if (pagedCasters[i].animated)
                changed.push_back(pagedCasters[i].bounds);
            ++i;
            ++j;
        }
    }

    for (int c = 0; c < cascadeCount; ++c) {
        const auto &before = pagedCascades[c];
        const auto &now = pagedNext[c];
        const bool sameSpace = c < previousCascades && before.valid && before.extent == now.extent &&
                               before.axis == now.axis && before.sun.x == now.sun.x && before.sun.y == now.sun.y &&
                               before.sun.z == now.sun.z;
        const int dx = now.ix - before.ix, dy = now.iy - before.iy;
        if (!sameSpace || std::abs(dx) >= pages || std::abs(dy) >= pages) {
            everything[c] = true;
            continue;
        }
        if (dx || dy) {
            // The clipmap scrolled: keep the overlap by copying it through the scratch depth, then redraw what entered.
            const int originX = (c % 2) * tile, originY = (c / 2) * tile;
            const int first[2]{std::max(0, -dx), std::max(0, -dy)}, last[2]{std::min(pages, pages - dx), std::min(pages, pages - dy)};
            const int destination[4]{originX + first[0] * pageTexels, originY + first[1] * pageTexels,
                                     originX + last[0] * pageTexels, originY + last[1] * pageTexels};
            const int source[4]{destination[0] + dx * pageTexels, destination[1] + dy * pageTexels,
                                destination[2] + dx * pageTexels, destination[3] + dy * pageTexels};
            gl.BindFramebuffer(readFramebuffer, shadowFbo);
            gl.BindFramebuffer(drawFramebuffer, shadowScratchFbo);
            gl.BlitFramebuffer(source[0], source[1], source[2], source[3], destination[0], destination[1],
                               destination[2], destination[3], depthBit, nearest);
            gl.BindFramebuffer(readFramebuffer, shadowScratchFbo);
            gl.BindFramebuffer(drawFramebuffer, shadowFbo);
            gl.BlitFramebuffer(destination[0], destination[1], destination[2], destination[3], destination[0],
                               destination[1], destination[2], destination[3], depthBit, nearest);
            for (int py = 0; py < pages; ++py)
                for (int px = 0; px < pages; ++px)
                    if (px + dx < 0 || px + dx >= pages || py + dy < 0 || py + dy >= pages)
                        dirty[c][py * pages + px] = true;
        }
        const float pageWorld = now.extent / 4.f;
        const float left = (-shadowMatrices[c].m[12] - 1.f) * now.extent;
        const float bottom = (-shadowMatrices[c].m[13] - 1.f) * now.extent;
        for (const auto &bounds : changed) {
            float low[2]{1e30f, 1e30f}, high[2]{-1e30f, -1e30f};
            for (int corner = 0; corner < 8; ++corner) {
                const V3 point{bounds.center.x + ((corner & 1) ? bounds.halfExtent.x : -bounds.halfExtent.x),
                               bounds.center.y + ((corner & 2) ? bounds.halfExtent.y : -bounds.halfExtent.y),
                               bounds.center.z + ((corner & 4) ? bounds.halfExtent.z : -bounds.halfExtent.z)};
                const float u = (dot(point, now.right) - left) / pageWorld, v = (dot(point, now.up) - bottom) / pageWorld;
                low[0] = std::min(low[0], u);
                high[0] = std::max(high[0], u);
                low[1] = std::min(low[1], v);
                high[1] = std::max(high[1], v);
            }
            // A margin of a few texels covers filtering at the page edge.
            const int x0 = std::max(0, int(std::floor(low[0] - .03f))), x1 = std::min(pages - 1, int(std::floor(high[0] + .03f)));
            const int y0 = std::max(0, int(std::floor(low[1] - .03f))), y1 = std::min(pages - 1, int(std::floor(high[1] + .03f)));
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                    dirty[c][py * pages + px] = true;
        }
    }

    gl.BindFramebuffer(GL_FRAMEBUFFER, shadowFbo);
    gl.Enable(0x8037);
    gl.PolygonOffset(.92f, 1.75f);
    unsigned rendered = 0;
    for (int c = 0; c < cascadeCount; ++c) {
        int low[2]{pages, pages}, high[2]{-1, -1};
        for (int py = 0; py < pages; ++py)
            for (int px = 0; px < pages; ++px)
                if (everything[c] || dirty[c][py * pages + px]) {
                    low[0] = std::min(low[0], px);
                    high[0] = std::max(high[0], px);
                    low[1] = std::min(low[1], py);
                    high[1] = std::max(high[1], py);
                }
        if (high[0] < 0)
            continue;
        const int x = (c % 2) * tile + low[0] * pageTexels, y = (c / 2) * tile + low[1] * pageTexels;
        const int w = (high[0] - low[0] + 1) * pageTexels, h = (high[1] - low[1] + 1) * pageTexels;
        rendered += unsigned((high[0] - low[0] + 1) * (high[1] - low[1] + 1));
        gl.Enable(0x0C11);
        gl.Scissor(x, y, w, h);
        gl.Clear(depthBit);
        gl.Viewport((c % 2) * tile, (c / 2) * tile, tile, tile);
        // Crop the culling frustum only. Keep the viewport, vertex transform
        // and raster precision identical to a full-cascade redraw.
        const float x0 = -1.f + 2.f * float(low[0]) / pages, x1 = -1.f + 2.f * float(high[0] + 1) / pages;
        const float y0 = -1.f + 2.f * float(low[1]) / pages, y1 = -1.f + 2.f * float(high[1] + 1) / pages;
        Mat4 crop = Mat4::identity();
        crop.m[0] = 2.f / (x1 - x0);
        crop.m[5] = 2.f / (y1 - y0);
        crop.m[12] = -(x1 + x0) / (x1 - x0);
        crop.m[13] = -(y1 + y0) / (y1 - y0);
        lightVP = shadowMatrices[c];
        drawCommands(shadowProgram, crop * lightVP, true);
        gl.Disable(0x0C11);
    }
    gl.Disable(0x8037);
    lightVP = shadowMatrices[cascadeCount - 1];
    pagedCascades = pagedNext;
    previousPagedCasters.swap(pagedCasters);
    sunShadowsValid = true;
    stats.pagedShadows = true;
    stats.shadowPagesRendered = rendered;
    stats.shadowPagesReused = unsigned(cascadeCount * pages * pages) - rendered;
}
} // namespace rf::gfx
