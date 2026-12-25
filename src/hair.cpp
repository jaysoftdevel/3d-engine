#include "hair_shader.hpp"
#include "internal.hpp"
#include "shaders.hpp"
#include <stdexcept>

namespace rf::gfx {
using namespace vl;

void Renderer::hair(const HairStrands &strands, const Mat4 &model, std::uint64_t objectId) {
    if (inspection_.stage<InspectionStage::Effects) return;
    auto &i = *impl;
    const auto count = strands.points.size();
    if (count < 2 || count > 1048576 || strands.starts.empty() || strands.starts.size() > 262144 ||
        strands.starts.front() != 0)
        throw std::invalid_argument("Hair needs between two and 1,048,576 points and at least one strand");
    for (std::size_t s = 0; s < strands.starts.size(); ++s) {
        const unsigned first = strands.starts[s], end = s + 1 < strands.starts.size() ? strands.starts[s + 1] : unsigned(count);
        if (end <= first || end > count || end - first < 2 || end - first > 128)
            throw std::invalid_argument("Each hair strand needs two to 128 ascending points");
    }
    for (const auto &p : strands.points)
        if (!std::isfinite(p.x + p.y + p.z))
            throw std::invalid_argument("Nonfinite hair point");
    for (float value : model.m)
        if (!std::isfinite(value))
            throw std::invalid_argument("Nonfinite hair model matrix");
    if (!(strands.rootWidth > 0) || !(strands.tipWidth > 0) || strands.rootWidth > .05f || strands.tipWidth > .05f ||
        !(strands.roughness >= 0 && strands.roughness <= 1) || !std::isfinite(strands.cuticleShift) ||
        std::abs(strands.cuticleShift) > .3f || !(strands.specular >= 0 && strands.specular <= 8) ||
        !(strands.scatter >= 0 && strands.scatter <= 1))
        throw std::invalid_argument("Invalid hair shading parameters");
    for (const auto &c : {strands.rootColor, strands.tipColor})
        if (!(c.r >= 0 && c.g >= 0 && c.b >= 0) || !std::isfinite(c.r + c.g + c.b))
            throw std::invalid_argument("Invalid hair colour");
    if (i.hairCommands.size() >= 64)
        throw std::runtime_error("hair groom budget exceeded");
    Impl::HairCommand command;
    command.model = model;
    command.objectId = objectId;
    command.strandCount = unsigned(strands.starts.size());
    command.strands = strands;
    command.strands.points = {};
    command.strands.starts = {};
    command.points.reserve(count);
    for (std::size_t s = 0; s < strands.starts.size(); ++s) {
        const unsigned first = strands.starts[s], end = s + 1 < strands.starts.size() ? strands.starts[s + 1] : unsigned(count);
        for (unsigned k = first; k < end; ++k) {
            const auto &p = strands.points[k];
            command.points.push_back({p.x, p.y, p.z, float(k - first) / float(end - first - 1)});
        }
    }
    i.hairCommands.push_back(std::move(command));
    i.rendered = false;
}
void Renderer::Impl::initializeHair() {
    schedule(hairProgram, false, shader::hairVertex, shader::hairFragment);
    gl.GenBuffers(2, hairBuffers.data());
    gl.GenTextures(2, hairTextures.data());
}
void Renderer::Impl::releaseHair() {
    gl.DeleteTextures(2, hairTextures.data());
    gl.DeleteBuffers(2, hairBuffers.data());
}
bool Renderer::Impl::hairActive() const {
    return !hairCommands.empty() && !customMaterialShader;
}
void Renderer::Impl::drawHair() {
    stats.hairGrooms = 0;
    if (!hairActive()) {
        hairHistory.clear();
        return;
    }
    const auto upload = [&](unsigned buffer, unsigned texture, const std::vector<std::array<float, 4>> &points) {
        gl.BindBuffer(0x8C2A, buffer);
        gl.BufferData(0x8C2A, points.size() * sizeof(points[0]), points.data(), GL_STREAM_DRAW);
        gl.BindTexture(0x8C2A, texture);
        gl.TexBuffer(0x8C2A, 0x8814, buffer);
    };
    gl.PolygonMode(0x0408, 0x1B02);
    gl.Enable(0x0B71);
    gl.DepthFunc(0x0203);
    gl.DepthMask(1);
    common(hairProgram, vp);
    scalar(hairProgram, "pixelScale", 2.f / (projection.m[5] * float(height)));
    gl.BindVertexArray(fullscreenVao);
    for (const auto &command : hairCommands) {
        const auto &s = command.strands;
        // A groom keeps its previous positions only when it has a stable identity and the same point count.
        const auto old = command.objectId ? hairHistory.find(command.objectId) : hairHistory.end();
        const bool moving = historyValid && old != hairHistory.end() && old->second.points.size() == command.points.size();
        upload(hairBuffers[0], hairTextures[0], command.points);
        upload(hairBuffers[1], hairTextures[1], moving ? old->second.points : command.points);
        bind(hairProgram, "points", hairTextures[0], 0, 0x8C2A);
        bind(hairProgram, "previousPoints", hairTextures[1], 1, 0x8C2A);
        integer(hairProgram, "pointCount", int(command.points.size()));
        matrix(hairProgram, "model", command.model);
        matrix(hairProgram, "previousModel", moving ? old->second.model : command.model);
        vector(hairProgram, "rootColor", {s.rootColor.r, s.rootColor.g, s.rootColor.b});
        vector(hairProgram, "tipColor", {s.tipColor.r, s.tipColor.g, s.tipColor.b});
        scalar(hairProgram, "rootWidth", s.rootWidth);
        scalar(hairProgram, "tipWidth", s.tipWidth);
        scalar(hairProgram, "hairRoughness", s.roughness);
        scalar(hairProgram, "cuticleShift", s.cuticleShift);
        scalar(hairProgram, "hairSpecular", s.specular);
        scalar(hairProgram, "hairScatter", s.scatter);
        integer(hairProgram, "receiveShadow", 1);
        gl.DrawArraysInstanced(5, 0, 4, int(command.points.size()) - 1);
        stats.drawCalls++;
        stats.triangles += unsigned(command.points.size() - command.strandCount) * 2;
        stats.hairSegments += unsigned(command.points.size() - command.strandCount);
        ++stats.hairGrooms;
    }
    hairHistory.clear();
    for (const auto &command : hairCommands)
        if (command.objectId)
            hairHistory[command.objectId] = {command.points, command.model};
    gl.DepthFunc(0x0201);
}
} // namespace rf::gfx
