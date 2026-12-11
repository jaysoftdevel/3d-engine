#include "internal.hpp"
#include <cctype>
#include <unordered_map>
namespace rf::gfx {
using namespace vl;

void Renderer::Impl::drawUi(bool repaint) {
    std::size_t vertex=repaint?0:presentedUiVertices;
    std::size_t image=repaint?0:presentedUiImages;
    if (vertex==ui.size() && image==uiImages.size()) return;

    gl.BindFramebuffer(GL_FRAMEBUFFER,outputFramebuffer());
    gl.Viewport(0,0,outputWidth,outputHeight);
    gl.Disable(0x0B71);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    if (vertex<ui.size()) {
        gl.BindBuffer(GL_ARRAY_BUFFER,uiVbo);
        gl.BufferData(GL_ARRAY_BUFFER,ui.size()*sizeof(UiVertex),ui.data(),GL_STREAM_DRAW);
    }
    const auto drawShapes=[&](std::size_t end) {
        if (end<=vertex) return;
        gl.UseProgram(uiProgram);
        gl.BindVertexArray(uiVao);
        gl.DrawArrays(GL_TRIANGLES,static_cast<GLint>(vertex),static_cast<GLsizei>(end-vertex));
        vertex=end;
        ++stats.drawCalls;
    };
    while (image<uiImages.size()) {
        const auto& first=uiImages[image];
        drawShapes(first.vertexOffset);
        auto end=image+1;
        while (end<uiImages.size() && uiImages[end].vertexOffset==first.vertexOffset &&
               uiImages[end].texture==first.texture)
            ++end;
        if (const auto texture=textures.find(first.texture.value);texture!=textures.end()) {
            imageScratch.clear();
            for (auto k=image;k<end;++k)
                imageScratch.push_back(uiImages[k].instance);
            gl.UseProgram(imageProgram);
            gl.BindVertexArray(imageVao);
            gl.BindBuffer(GL_ARRAY_BUFFER,imageVbo);
            sampler(imageProgram,"source",texture->second.object,0);
            gl.BufferData(GL_ARRAY_BUFFER,imageScratch.size()*sizeof(ImageInstance),imageScratch.data(),GL_STREAM_DRAW);
            gl.DrawArraysInstanced(GL_TRIANGLES,0,6,static_cast<GLsizei>(imageScratch.size()));
            ++stats.drawCalls;
        }
        image=end;
    }
    drawShapes(ui.size());
    gl.Disable(GL_BLEND);
    presentedUiVertices=vertex;
    presentedUiImages=image;
}

#include "ui_shapes.inc"

} // namespace rf::gfx
