#include "../internal.hpp"
#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace rf::gfx {

using namespace vl;

void Renderer::screenshot(const std::string &path) {
    screenshot(std::filesystem::path(path));
}
void Renderer::screenshot(const std::filesystem::path &path) {
    std::ofstream output(path, std::ios::binary);
    if (!output)
        throw std::runtime_error("Cannot write capture");
    screenshot(output);
}
FramePixels Renderer::captureRgba() {
    auto &i = *impl;
    if (i.outputWidth<=0 || i.outputHeight<=0)
        throw std::logic_error("Render a frame before capturing it");
    const auto stride=static_cast<std::size_t>(i.outputWidth)*4u;
    FramePixels frame{i.outputWidth,i.outputHeight,
                      std::vector<unsigned char>(stride*static_cast<std::size_t>(i.outputHeight))};
    constexpr unsigned readFramebuffer=0x8CA8,readFramebufferBinding=0x8CAA;
    int previous=0;
    i.gl.GetIntegerv(readFramebufferBinding,&previous);
    const auto output=i.outputFramebuffer();
    i.gl.BindFramebuffer(readFramebuffer,output);
    if (output) i.gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
    i.gl.ReadPixels(0,0,frame.width,frame.height,GL_RGBA,GL_UNSIGNED_BYTE,frame.rgba.data());
    i.gl.BindFramebuffer(readFramebuffer,static_cast<unsigned>(previous));
    check();
    auto* first=frame.rgba.data();
    auto* last=first+frame.rgba.size()-stride;
    for (;first<last;first+=stride,last-=stride)
        std::swap_ranges(first,first+stride,last);
    return frame;
}
void Renderer::screenshot(std::ostream &output) {
    const auto frame=captureRgba();
    const auto width=static_cast<std::size_t>(frame.width);
    std::vector<char> row(width*3u);
    output << "P6\n" << frame.width << ' ' << frame.height << "\n255\n";
    for (int y=0;y<frame.height;++y) {
        const auto* source=frame.rgba.data()+static_cast<std::size_t>(y)*width*4u;
        for (std::size_t x=0;x<width;++x) {
            row[3*x]=char(source[4*x]);
            row[3*x+1]=char(source[4*x+1]);
            row[3*x+2]=char(source[4*x+2]);
        }
        output.write(row.data(),std::streamsize(row.size()));
    }
    if (!output)
        throw std::runtime_error("Capture write failed");
}
void Renderer::check() {
    unsigned error = impl->gl.GetError();
    if (error)
        throw std::runtime_error("OpenGL error: " + std::to_string(error));
}

void Renderer::captureBuffers(const std::filesystem::path &directory) {
    auto &i = *impl;
    std::filesystem::create_directories(directory);
    i.gl.Finish();
    for (int pass = 0; pass < 5; pass++) {
        i.gl.BindFramebuffer(0x8CA8, pass == 4 && !i.compactScene ? i.lit.fbo : i.sceneFbo);
        if(!i.compactScene||pass==0||pass==4)i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0 + (pass == 4 ? 0 : pass));
        std::vector<unsigned char> bytes(size_t(i.width) * i.height * 4);
        if(!i.compactScene||pass==0||pass==4)i.gl.ReadPixels(0, 0, i.width, i.height, vl::GL_RGBA, vl::GL_UNSIGNED_BYTE, bytes.data());else for(size_t n=0;n<bytes.size();n+=4){bytes[n]=pass==1?128:0;bytes[n+1]=pass==1?128:0;bytes[n+2]=pass==1?255:0;bytes[n+3]=255;}
        const char *name[] = {"scene", "normal", "material", "motion", "lighting"};
        std::ofstream f(directory / (std::string(name[pass]) + ".ppm"), std::ios::binary);
        f << "P6\n" << i.width << ' ' << i.height << "\n255\n";
        for (int y = i.height - 1; y >= 0; y--)
            for (int x = 0; x < i.width; x++)
                f.write(reinterpret_cast<char *>(bytes.data() + (size_t(y) * i.width + x) * 4), 3);
    }
    std::ofstream(directory/"pipeline.txt") << (i.compactScene?"lightweight forward; deferred normal/material/motion dumps are neutral placeholders\n":"full material pipeline\n");
    if(i.exposureValid && i.exposure[i.exposureIndex].fbo){
        std::array<float,4> exposure{};i.gl.BindFramebuffer(0x8CA8,i.exposure[i.exposureIndex].fbo);i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0);
        i.gl.ReadPixels(0,0,1,1,vl::GL_RGBA,vl::GL_FLOAT,exposure.data());
        std::ofstream(directory/"lighting-state.txt")<<"meteredExposure="<<exposure[0]<<"\ncompensationEV="<<i.settings().exposureCompensation<<"\nlocalExposure="<<i.settings().localExposure<<"\nshadowedSpots="<<i.stats.localShadowMaps<<"\nshadowUpdates="<<i.stats.localShadowUpdates<<'\n';
    }
    if (i.focusValid && i.focus[i.focusIndex].fbo) {
        std::array<float, 4> distance{};
        i.gl.BindFramebuffer(0x8CA8, i.focus[i.focusIndex].fbo);
        i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0);
        i.gl.ReadPixels(0, 0, 1, 1, vl::GL_RGBA, vl::GL_FLOAT, distance.data());
        std::ofstream(directory / "autofocus.txt") << distance[0] << '\n';
    }
    i.gl.BindFramebuffer(0x8CA8, i.outputFramebuffer());
}

void Renderer::validateFrame() {
    auto &i = *impl;
    // A standalone map or menu targets the output directly. Its scene
    // attachments are either unallocated or belong to an earlier drive.
    if (i.uiBackground) {
        check();
        return;
    }
    i.gl.Finish();
    std::vector<float> pixels(size_t(i.width) * i.height * 4);
    for (int pass = 0; pass < 5; pass++) {
        if(i.compactScene&&pass>0&&pass<4)continue;
        i.gl.BindFramebuffer(0x8CA8, pass == 4 && !i.compactScene ? i.lit.fbo : i.sceneFbo);
        i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0 + (pass == 4 ? 0 : pass));
        i.gl.ReadPixels(0, 0, i.width, i.height, vl::GL_RGBA, vl::GL_FLOAT, pixels.data());
        auto bad = std::find_if(pixels.begin(), pixels.end(), [](float f) { return !std::isfinite(f); });
        if (bad != pixels.end()) {
            size_t index = bad - pixels.begin();
            int x = int(index / 4 % i.width), y = int(index / 4 / i.width);
            std::string message = "Nonfinite frame buffer " + std::to_string(pass) + " at " +
                                  std::to_string(x) + "," + std::to_string(y) + " channel " +
                                  std::to_string(index % 4) + " value " + std::to_string(*bad);
            i.gl.BindFramebuffer(0x8CA8, i.sceneFbo);
            for (int attachment : {1, 2}) {
                if(i.compactScene)break;
                std::array<float, 4> values{};
                i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0 + attachment);
                i.gl.ReadPixels(x, y, 1, 1, vl::GL_RGBA, vl::GL_FLOAT, values.data());
                message += " attachment " + std::to_string(attachment) + ":";
                for (float value : values)
                    message += " " + std::to_string(value);
            }
            i.gl.BindFramebuffer(0x8CA8, i.outputFramebuffer());
            throw std::runtime_error(message);
        }
    }
    i.gl.BindFramebuffer(0x8CA8, i.outputFramebuffer());
}

} // namespace rf::gfx
