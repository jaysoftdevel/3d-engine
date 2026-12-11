#include "internal.hpp"
#include <limits>
#include <stdexcept>

namespace rf::gfx {
namespace {
using Texel=std::array<float,4>;
struct Shape {
    V3 lo,hi;
    std::array<Texel,3> data;
};

unsigned buildNodes(std::vector<Texel>& nodes,std::span<Shape> boxes) {
    V3 lo=boxes.front().lo,hi=boxes.front().hi;
    for (const auto& box:boxes) {
        lo={std::min(lo.x,box.lo.x),std::min(lo.y,box.lo.y),std::min(lo.z,box.lo.z)};
        hi={std::max(hi.x,box.hi.x),std::max(hi.y,box.hi.y),std::max(hi.z,box.hi.z)};
    }
    const auto index=unsigned(nodes.size());
    nodes.push_back({lo.x,lo.y,lo.z,0.f});
    nodes.push_back({hi.x,hi.y,hi.z,0.f});
    if (boxes.size()==1) {
        nodes[index][3]=1.f;
        nodes.insert(nodes.end(),boxes.front().data.begin(),boxes.front().data.end());
    } else {
        const auto span=hi-lo;
        const auto axis=span.x>=std::max(span.y,span.z)?0u:span.z>=span.y?2u:1u;
        const auto half=boxes.size()/2;
        std::nth_element(boxes.begin(),boxes.begin()+half,boxes.end(),[axis](const Shape& a,const Shape& b) {
            return a.data.front()[axis]<b.data.front()[axis];
        });
        buildNodes(nodes,boxes.first(half));
        buildNodes(nodes,boxes.subspan(half));
    }
    nodes[index+1][3]=float(nodes.size());
    return unsigned(nodes.size());
}
}

void Renderer::setReflectionGeometry(std::span<const ReflectionBox> boxes) {
    auto& i=*impl;
    if (boxes.empty()) {
        if (i.rayGeometryNodes) i.historyValid=false;
        i.releaseReflectionGeometry();
        return;
    }
    if (boxes.size()>4096) throw std::invalid_argument("Reflection geometry supports up to 4096 boxes");
    std::vector<Shape> shape;
    shape.reserve(boxes.size());
    for (const auto& box:boxes) {
        const auto c=box.center,h=box.halfExtent;
        const auto color=box.color;
        for (const float f:{c.x,c.y,c.z,h.x,h.y,h.z,box.yaw,color.r,color.g,color.b,box.litWindows})
            if (!std::isfinite(f)) throw std::invalid_argument("Nonfinite reflection proxy");
        if (h.x<=0 || h.y<=0 || h.z<=0 || color.r<0 || color.g<0 || color.b<0 || box.litWindows<0 || box.litWindows>1)
            throw std::invalid_argument("Invalid reflection proxy");
        const float cosine=std::cos(box.yaw),sine=std::sin(box.yaw);
        const V3 extent{std::abs(cosine)*h.x+std::abs(sine)*h.z,h.y,std::abs(sine)*h.x+std::abs(cosine)*h.z};
        shape.push_back({c-extent,c+extent,{{{c.x,c.y,c.z,cosine},{h.x,h.y,h.z,sine},
            {color.r,color.g,color.b,box.litWindows}}}});
    }
    std::vector<Texel> words;
    words.reserve(7*boxes.size());
    const auto count=buildNodes(words,shape);
    int capacity=0;
    i.gl.GetIntegerv(0x8C2B,&capacity); // GL_MAX_TEXTURE_BUFFER_SIZE is measured in texels.
    if (count>unsigned(std::max(0,capacity))) throw std::runtime_error("Reflection geometry exceeds texture buffer capacity");
    constexpr unsigned bufferTarget=0x8C2A;
    if (!i.rayGeometryBuffer) i.gl.GenBuffers(1,&i.rayGeometryBuffer);
    if (!i.rayGeometryTexture) i.gl.GenTextures(1,&i.rayGeometryTexture);
    i.gl.BindBuffer(bufferTarget,i.rayGeometryBuffer);
    i.gl.BufferData(bufferTarget,words.size()*sizeof(Texel),words.data(),0x88E4);
    i.gl.BindTexture(bufferTarget,i.rayGeometryTexture);
    i.gl.TexBuffer(bufferTarget,0x8814,i.rayGeometryBuffer); // RGBA32F, exact indices within the supported budget.
    i.rayGeometryNodes=count;
    i.historyValid=false;
}

void Renderer::Impl::releaseReflectionGeometry() {
    if (rayGeometryTexture) gl.DeleteTextures(1,&rayGeometryTexture);
    if (rayGeometryBuffer) gl.DeleteBuffers(1,&rayGeometryBuffer);
    rayGeometryTexture=rayGeometryBuffer=rayGeometryNodes=0;
}
}
