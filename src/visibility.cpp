#include "internal.hpp"
#include "shaders.hpp"
#include "visibility_shader.hpp"

namespace rf::gfx {
using namespace vl;

namespace {
constexpr unsigned rgba32ui = 0x8D70, rgbaInteger = 0x8D99, copyRead = 0x8F36, unsignedInt = 0x1405;
std::array<float, 4> multiply(const Mat4 &m, float x, float y, float z, float w) {
    return {m.m[0] * x + m.m[4] * y + m.m[8] * z + m.m[12] * w, m.m[1] * x + m.m[5] * y + m.m[9] * z + m.m[13] * w,
            m.m[2] * x + m.m[6] * y + m.m[10] * z + m.m[14] * w, m.m[3] * x + m.m[7] * y + m.m[11] * z + m.m[15] * w};
}
} // namespace

void Renderer::Impl::initializeVisibility() {
    schedule(visibilityProgram, false, shader::shadowVertex, lighting::visibilityFragment);
}
void Renderer::Impl::allocateVisibility() {
    visibilityValid = false;
    if (!settings().visibilityBuffer || compactScene || allocatedSamples > 1 || !gl.ClearBufferuiv)
        return;
    visibilityTexture = texture(width, height, rgba32ui, rgbaInteger, unsignedInt);
    gl.BindTexture(GL_TEXTURE_2D, visibilityTexture);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2600);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, 0x2600);
    gl.GenFramebuffers(1, &visibilityFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, visibilityFbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, visibilityTexture, 0);
    // The prepass depth copy is only tested against here, never written.
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, contactDepth, 0);
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        gl.DeleteFramebuffers(1, &visibilityFbo);
        gl.DeleteTextures(1, &visibilityTexture);
        visibilityFbo = visibilityTexture = 0;
    }
}
void Renderer::Impl::releaseVisibility() {
    if (visibilityFbo)
        gl.DeleteFramebuffers(1, &visibilityFbo);
    if (visibilityTexture)
        gl.DeleteTextures(1, &visibilityTexture);
    visibilityFbo = visibilityTexture = 0;
    visibilityBatches.clear();
    visibilityValid = false;
}
bool Renderer::Impl::visibilityActive() const {
    return visibilityFbo && settings().visibilityBuffer && depthPrepassed;
}

void Renderer::Impl::drawVisibility() {
    visibilityValid = false;
    visibilityBatches.clear();
    gl.BindFramebuffer(GL_FRAMEBUFFER, visibilityFbo);
    gl.Viewport(0, 0, width, height);
    const unsigned cleared[4]{};
    gl.ClearBufferuiv(0x1800, 0, cleared);
    gl.Disable(GL_BLEND);
    gl.Enable(0x0B71);
    gl.DepthFunc(0x0202);
    gl.DepthMask(0);
    common(visibilityProgram, vp);
    const bool counted = countDraws;
    countDraws = false;
    struct Group {
        const PreparedDraw *first = nullptr;
        unsigned level = 0;
        std::vector<GpuInstance> instances;
        std::vector<VisibilityDraw> draws;
    } group;
    const auto flush = [&] {
        if (!group.first)
            return;
        const auto &first = *group.first;
        integer(visibilityProgram, "batchId", int(visibilityBatches.size() + 1));
        material(visibilityProgram, first.source->material);
        drawInstances(group.level ? first.mesh->lods[group.level - 1] : *first.mesh, group.instances, false);
        stats.visibilityDraws += unsigned(group.draws.size());
        ++stats.visibilityBatches;
        visibilityBatches.push_back({group.first->source->mesh.value, group.level, std::move(group.draws)});
        group = {};
    };
    for (auto index : cameraOpaqueOrder) {
        const auto &draw = prepared[index];
        if (draw.source->material.alphaMode != AlphaMode::Opaque)
            continue;
        const unsigned level = draw.lodLevel;
        if (group.first) {
            // Draws merge when they share the drawn mesh and the displacement the vertex shader applies.
            const auto &a = group.first->source->material, &b = draw.source->material;
            const bool same = group.first->mesh == draw.mesh && group.level == level &&
                              a.windStrength == b.windStrength && a.windWeightFromAlpha == b.windWeightFromAlpha &&
                              a.waterMotion == b.waterMotion &&
                              a.waveStrength == b.waveStrength && a.depthBias == b.depthBias;
            if (!same)
                flush();
        }
        if (!group.first) {
            group.first = &draw;
            group.level = level;
        }
        group.instances.push_back(draw.instance);
        group.draws.push_back({unsigned(index), draw.source->objectId, draw.instance});
    }
    flush();
    countDraws = counted;
    visibilityInvVp = invVp;
    visibilityEye = camera.position;
    visibilityValid = true;
}

std::optional<VisibilityHit> Renderer::Impl::pick(int x, int y) {
    if (!visibilityValid || !visibilityFbo || x < 0 || y < 0 || x >= outputWidth || y >= outputHeight)
        return std::nullopt;
    const int column = std::min(width - 1, int((x + .5f) * width / outputWidth));
    const int row = std::min(height - 1, int((y + .5f) * height / outputHeight));
    const int bottomUp = height - 1 - row;
    unsigned ids[4]{};
    gl.BindFramebuffer(GL_FRAMEBUFFER, visibilityFbo);
    gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
    gl.ReadPixels(column, bottomUp, 1, 1, rgbaInteger, unsignedInt, ids);
    if (ids[0] == 0 || ids[0] > visibilityBatches.size())
        return std::nullopt;
    const auto &batch = visibilityBatches[ids[0] - 1];
    if (ids[1] >= batch.draws.size())
        return std::nullopt;
    const auto &draw = batch.draws[ids[1]];
    const auto found = meshes.find(batch.mesh);
    if (found == meshes.end() || batch.level > found->second.lods.size())
        return std::nullopt;
    const GpuMesh &mesh = batch.level ? found->second.lods[batch.level - 1] : found->second;
    const unsigned triangle = ids[2];
    if (std::size_t(triangle) * 3 + 2 >= std::size_t(mesh.count))
        return std::nullopt;
    unsigned corner[3]{triangle * 3, triangle * 3 + 1, triangle * 3 + 2};
    if (mesh.ibo) {
        gl.BindBuffer(copyRead, mesh.ibo);
        gl.GetBufferSubData(copyRead, std::ptrdiff_t(triangle) * 3 * sizeof(unsigned), sizeof corner, corner);
    }
    Vertex vertex[3];
    gl.BindBuffer(copyRead, mesh.vbo);
    for (int i = 0; i < 3; ++i) {
        const auto offset=mesh.vertexOffset()+std::size_t(corner[i])*mesh.vertexStride();
        if (mesh.compactVertices) {
            detail::CompactVertex packed;
            gl.GetBufferSubData(copyRead,offset,sizeof(packed),&packed);
            vertex[i]=packed.unpack();
        } else gl.GetBufferSubData(copyRead,offset,sizeof(Vertex),&vertex[i]);
    }
    gl.BindBuffer(copyRead, 0);

    // The pixel centre's ray, intersected with the triangle's plane; barycentrics follow from the hit point.
    V3 world[3];
    for (int i = 0; i < 3; ++i)
        world[i] = transformPoint(draw.instance.model, vertex[i].p);
    const float ndcX = (column + .5f) / width * 2.f - 1.f, ndcY = (bottomUp + .5f) / height * 2.f - 1.f;
    const auto far = multiply(visibilityInvVp, ndcX, ndcY, 1.f, 1.f);
    const V3 direction = normalized(V3{far[0], far[1], far[2]} * (1.f / far[3]) - visibilityEye);
    const V3 edgeA = world[1] - world[0], edgeB = world[2] - world[0];
    const V3 faceNormal = cross(edgeA, edgeB);
    const float facing = dot(direction, faceNormal);
    if (std::abs(facing) < 1e-20f)
        return std::nullopt;
    const float along = dot(world[0] - visibilityEye, faceNormal) / facing;
    const V3 hit = visibilityEye + direction * along;
    const V3 offset = hit - world[0];
    const float d00 = dot(edgeA, edgeA), d01 = dot(edgeA, edgeB), d11 = dot(edgeB, edgeB);
    const float d20 = dot(offset, edgeA), d21 = dot(offset, edgeB);
    const float denominator = d00 * d11 - d01 * d01;
    if (std::abs(denominator) < 1e-30f)
        return std::nullopt;
    float b1 = (d11 * d20 - d01 * d21) / denominator, b2 = (d00 * d21 - d01 * d20) / denominator;
    float b0 = 1.f - b1 - b2;
    // Pixels on a silhouette can land marginally outside the triangle.
    b0 = std::max(b0, 0.f);
    b1 = std::max(b1, 0.f);
    b2 = std::max(b2, 0.f);
    const float sum = b0 + b1 + b2;
    b0 /= sum;
    b1 /= sum;
    b2 /= sum;

    VisibilityHit result;
    result.objectId = draw.objectId;
    result.drawIndex = draw.index;
    result.mesh = {batch.mesh};
    result.meshLevel = batch.level;
    result.triangle = triangle;
    result.barycentric = {b0, b1, b2};
    result.position = world[0] * b0 + world[1] * b1 + world[2] * b2;
    const V3 localNormal = vertex[0].n * b0 + vertex[1].n * b1 + vertex[2].n * b2;
    const auto &n = draw.instance.normal;
    result.normal = normalized(V3{n[0], n[1], n[2]} * localNormal.x + V3{n[4], n[5], n[6]} * localNormal.y +
                               V3{n[8], n[9], n[10]} * localNormal.z);
    result.u = vertex[0].u * b0 + vertex[1].u * b1 + vertex[2].u * b2;
    result.v = vertex[0].v * b0 + vertex[1].v * b1 + vertex[2].v * b2;
    const auto channel = [&](float Color::*member, float tint) {
        return (vertex[0].c.*member * b0 + vertex[1].c.*member * b1 + vertex[2].c.*member * b2) * tint;
    };
    result.color = {channel(&Color::r, draw.instance.color.r), channel(&Color::g, draw.instance.color.g),
                    channel(&Color::b, draw.instance.color.b), channel(&Color::a, draw.instance.color.a)};
    result.distance = length(result.position - visibilityEye);
    return result;
}
} // namespace rf::gfx

namespace rf::gfx {
std::optional<VisibilityHit> Renderer::pick(int x, int y) {
    return impl->pick(x, y);
}
} // namespace rf::gfx
