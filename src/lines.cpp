#include "overlay_shaders.hpp"
#include "internal.hpp"
#include <cstring>
#include <stdexcept>

namespace rf::gfx {
using namespace vl;
void Renderer::Impl::initializeLines(){
    // Each segment is one instance. Expand in clip space on the GPU; no CPU
    // triangle extrusion, normals, shadow passes or PBR work for guide lines.
    schedule(lineProgram,false,shader::lineVertex,shader::lineFragment);
    gl.GenVertexArrays(1,&lineVao);gl.GenBuffers(1,&lineVbo);
    gl.BindVertexArray(lineVao);gl.BindBuffer(GL_ARRAY_BUFFER,lineVbo);
    for(unsigned i=0;i<4;++i){gl.EnableVertexAttribArray(i);gl.VertexAttribDivisor(i,1);}
    bindLineAttributes(0);
    gl.BindVertexArray(0);
}
void Renderer::Impl::bindLineAttributes(std::size_t first){
    const int sizes[]{3,3,4,1};
    const std::size_t offsets[]{offsetof(LineSegment,a),offsetof(LineSegment,b),offsetof(LineSegment,color),offsetof(LineSegment,width)};
    for(unsigned i=0;i<4;++i)
        gl.VertexAttribPointer(i,sizes[i],GL_FLOAT,0,sizeof(LineSegment),reinterpret_cast<void*>(first*sizeof(LineSegment)+offsets[i]));
    lineAttributeStart=first;
}
void Renderer::Impl::releaseLines(){
    gl.DeleteBuffers(1,&lineVbo);gl.DeleteVertexArrays(1,&lineVao);
}
void Renderer::lines(std::span<const LineSegment> segments,const Mat4& transform){
    if (inspection_.stage<InspectionStage::Effects) return;
    auto& i=*impl;
    if(segments.size()>2000000 || i.lineCommands.size()+segments.size()>2000000)throw std::invalid_argument("Too many guide segments");
    const auto first=i.lineCommands.size();i.lineCommands.resize(first+segments.size());
    i.stats.linePreparationWorkers=i.jobs.parallelFor(segments.size(),8192,[&](std::size_t lo,std::size_t hi){
      for(auto index=lo;index<hi;++index){
        const auto& s=segments[index];
        for(float f:{s.a.x,s.a.y,s.a.z,s.b.x,s.b.y,s.b.z,s.color.r,s.color.g,s.color.b,s.color.a,s.width})
            if(!std::isfinite(f))throw std::invalid_argument("Nonfinite guide segment");
        if(s.width<=0 || s.width>128)throw std::invalid_argument("Guide width outside 0..128 pixels");
        auto line=s;line.a=transformPoint(transform,line.a);line.b=transformPoint(transform,line.b);
        if(!std::isfinite(line.a.x)||!std::isfinite(line.a.y)||!std::isfinite(line.a.z)||
           !std::isfinite(line.b.x)||!std::isfinite(line.b.y)||!std::isfinite(line.b.z))throw std::invalid_argument("Nonfinite guide transform");
        i.lineCommands[first+index]=line;
      }
    });
}
void Renderer::Impl::drawLines(){
    if(lineCommands.empty())return;
    gl.BindFramebuffer(GL_FRAMEBUFFER,outputFramebuffer());gl.Viewport(0,0,outputWidth,outputHeight);
    gl.Disable(0x0B71);gl.Disable(0x0B44);gl.Disable(GL_SCISSOR_TEST);
    gl.Enable(GL_BLEND);gl.BlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    gl.UseProgram(lineProgram);gl.BindVertexArray(lineVao);gl.BindBuffer(GL_ARRAY_BUFFER,lineVbo);
    constexpr std::size_t blockSize=256;
    if(uploadedLines.size()!=lineCommands.size() || std::memcmp(uploadedLines.data(),lineCommands.data(),lineCommands.size()*sizeof(LineSegment))){
        gl.BufferData(GL_ARRAY_BUFFER,lineCommands.size()*sizeof(LineSegment),lineCommands.data(),GL_STREAM_DRAW);
        lineBounds.clear();
        widestGuide=0;
        if(lineCommands.size()>=4096){
            for(std::size_t first=0;first<lineCommands.size();first+=blockSize){
                GuideBounds box{lineCommands[first].a,lineCommands[first].a};
                const auto end=std::min(first+blockSize,lineCommands.size());
                for(auto i=first;i<end;++i){
                    const auto& line=lineCommands[i];
                    widestGuide=std::max(widestGuide,line.width);
                    for(const auto& p:{line.a,line.b}){
                        box.low={std::min(box.low.x,p.x),std::min(box.low.y,p.y),std::min(box.low.z,p.z)};
                        box.high={std::max(box.high.x,p.x),std::max(box.high.y,p.y),std::max(box.high.z,p.z)};
                    }
                }
                lineBounds.push_back(box);
            }
        }
        uploadedLines=lineCommands;stats.lineUploadBytes=lineCommands.size()*sizeof(LineSegment);
    }
    auto stableProjection=projection;
    stableProjection.m[8]+=2.f*jitter[0];
    stableProjection.m[9]+=2.f*jitter[1];
    const auto lineVP=stableProjection*view;
    matrix(lineProgram,"lineVP",lineVP);
    gl.Uniform2f(uniform(lineProgram,"viewport"),float(outputWidth),float(outputHeight));
    gl.Uniform2f(uniform(lineProgram,"depthOffset"),jitter[0],jitter[1]);
    sampler(lineProgram,"depthMap",sceneDepth,0);
    const auto drawRange=[&](std::size_t first,std::size_t end){
        if(first==end)return;
        if(first!=lineAttributeStart)bindLineAttributes(first);
        gl.DrawArraysInstanced(0x0006 /* GL_TRIANGLE_FAN */,0,4,static_cast<int>(end-first));
        stats.lineSegments+=static_cast<unsigned>(end-first);
        ++stats.drawCalls;
    };
    std::size_t first=0;
    if(!lineBounds.empty()){
        // A guide is expanded in screen space after near clipping. Pad the
        // four side planes for the widest stroke, its AA fringe and roundoff.
        std::array<std::array<double,4>,4> planes{};
        for(int side=0;side<4;++side){
            const int row=side/2;
            const double pad=1.+(std::max(1.f,widestGuide)+4.)/(row==0?outputWidth:outputHeight);
            const double sign=side%2==0?1.:-1.;
            for(int c=0;c<4;++c)planes[side][c]=pad*lineVP.m[4*c+3]+sign*lineVP.m[4*c+row];
        }
        for(std::size_t block=0;block<lineBounds.size();++block){
            const auto& box=lineBounds[block];
            const bool outside=std::any_of(planes.begin(),planes.end(),[&](const auto& p){
                const double x=p[0]*(p[0]>=0?box.high.x:box.low.x);
                const double y=p[1]*(p[1]>=0?box.high.y:box.low.y);
                const double z=p[2]*(p[2]>=0?box.high.z:box.low.z);
                const double tolerance=1.e-5*(1.+std::abs(x)+std::abs(y)+std::abs(z)+std::abs(p[3]));
                return x+y+z+p[3]<-tolerance;
            });
            if(outside){
                drawRange(first,block*blockSize);
                first=std::min((block+1)*blockSize,lineCommands.size());
            }
        }
    }
    drawRange(first,lineCommands.size());
    gl.BindVertexArray(0);gl.Disable(GL_BLEND);
}
}
