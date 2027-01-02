#include <iterator>
#include <algorithm>
#include <jsd/game_shell.hpp>
#include <jsd/detail/shell_font.hpp>
#ifdef JSD_NATIVE_D3D11
#include "../dx11/overlay.hpp"
#elif defined(_WIN32)
#include "../dx12/overlay.hpp"
#else
#include <frontier/detail/gl.hpp>
#endif
#include <frontier/platform.hpp>
#include <frontier/renderer.hpp>
#include <chrono>
#include <stdexcept>
#include <string>

namespace jsd::shell {
#ifdef JSD_NATIVE_D3D11
namespace win_gpu=rf::gfx::dx11;
#elif defined(_WIN32)
namespace win_gpu=rf::gfx::dx12;
#endif

const std::array<std::uint8_t, detail::atlasWidth * detail::atlasHeight>& detail::fontAtlas() {
    static const auto atlas=[] {
        constexpr std::uint8_t data[]{
#include "shell_font_atlas.inc"
        };
        std::array<std::uint8_t, atlasWidth * atlasHeight> pixels{};
        std::size_t source=0, destination=0;
        while (source<std::size(data)) {
            const auto packet=data[source++];
            const std::size_t count=(packet&127u)+1;
            if (packet&128u) {
                std::copy_n(data+source,count,pixels.data()+destination);
                source+=count;
            }
            destination+=count;
        }
        return pixels;
    }();
    return atlas;
}

namespace {
using namespace vl;
using Clock=std::chrono::steady_clock;
constexpr U8 windowClose=14;
constexpr int keypadEnter=88;
constexpr U32 mouseFocus=0x400;
#ifndef _WIN32
constexpr auto viewportBinding=0x0BA2, programBinding=0x8B8D, vaoBinding=0x85B5, arrayBufferBinding=0x8894;
constexpr auto drawFramebuffer=0x8CA9, readFramebuffer=0x8CA8, drawFramebufferBinding=0x8CA6, readFramebufferBinding=0x8CAA;
constexpr auto activeTexture=0x84E0, textureBinding=0x8069, samplerBinding=0x8919;
constexpr auto colorWriteMask=0x0C23, blendSourceRgb=0x80C9, blendDestRgb=0x80C8;
constexpr auto blendSourceAlpha=0x80CB, blendDestAlpha=0x80CA;
constexpr auto blendEquationRgb=0x8009, blendEquationAlpha=0x883D, blendAdd=0x8006;
constexpr auto pixelUnpackBuffer=0x88EC, unpackBufferBinding=0x88EF;
constexpr std::array<GLenum,6> capabilities{0x0B71,0x0B44,GL_SCISSOR_TEST,0x8DB9,0x0B90,0x8C89};
using BlendEquation = void (*)(GLenum, GLenum);
using IndexedCapability = void (*)(GLenum, GLuint);

struct DrawFunctions {
    BlendEquation blendEquation{};
    IndexedCapability enable{}, disable{};
};

int integer(GL& gl, GLenum name) {
    int value=0;
    gl.GetIntegerv(name,&value);
    return value;
}

// Shader progress may interrupt the renderer with a program, framebuffer and
// textures already bound. The splash uses an independent pipeline on the backbuffer.
class DrawState {
    GL& gl;
    DrawFunctions functions;
    int viewport[4]{}, mask[4]{};
    int program, vao, buffer, draw, read, unit;
    std::array<int,2> texture{},sampler{};
    int srcRgb, dstRgb, srcAlpha, dstAlpha, opRgb, opAlpha, blend;
    std::array<int,capabilities.size()> enabled{};

  public:
    DrawState(GL& api, DrawFunctions callbacks) :
        gl(api), functions(callbacks), program(integer(gl,programBinding)), vao(integer(gl,vaoBinding)),
        buffer(integer(gl,arrayBufferBinding)), draw(integer(gl,drawFramebufferBinding)), read(integer(gl,readFramebufferBinding)),
        unit(integer(gl,activeTexture)), srcRgb(integer(gl,blendSourceRgb)), dstRgb(integer(gl,blendDestRgb)),
        srcAlpha(integer(gl,blendSourceAlpha)), dstAlpha(integer(gl,blendDestAlpha)),
        opRgb(integer(gl,blendEquationRgb)), opAlpha(integer(gl,blendEquationAlpha)), blend(integer(gl,GL_BLEND)) {
        gl.GetIntegerv(viewportBinding,viewport);
        gl.GetIntegerv(colorWriteMask,mask);
        for (unsigned i=0;i<texture.size();++i) {
            gl.ActiveTexture(GL_TEXTURE0+i);
            texture[i]=integer(gl,textureBinding);
            sampler[i]=integer(gl,samplerBinding);
        }
        gl.ActiveTexture(GL_TEXTURE0);
        for (std::size_t i=0;i<capabilities.size();++i)
            enabled[i]=integer(gl,capabilities[i]);
    }

    void prepare(int w, int h) {
        gl.BindFramebuffer(GL_FRAMEBUFFER,0);
        gl.Viewport(0,0,w,h);
        gl.ColorMaski(0,1,1,1,1);
        for (const auto cap : capabilities)
            gl.Disable(cap);
        functions.enable(GL_BLEND,0);
        gl.BlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
        functions.blendEquation(blendAdd,blendAdd);
        gl.BindSampler(0,0);
        gl.BindSampler(1,0);
    }

    ~DrawState() {
        gl.BindFramebuffer(drawFramebuffer,draw);
        gl.BindFramebuffer(readFramebuffer,read);
        gl.Viewport(viewport[0],viewport[1],viewport[2],viewport[3]);
        gl.ColorMaski(0,GLboolean(mask[0]),GLboolean(mask[1]),GLboolean(mask[2]),GLboolean(mask[3]));
        gl.UseProgram(program);
        gl.BindVertexArray(vao);
        gl.BindBuffer(GL_ARRAY_BUFFER,buffer);
        for (unsigned i=0;i<texture.size();++i) {
            gl.ActiveTexture(GL_TEXTURE0+i);
            gl.BindSampler(i,sampler[i]);
            gl.BindTexture(GL_TEXTURE_2D,texture[i]);
        }
        gl.ActiveTexture(unit);
        gl.BlendFuncSeparate(srcRgb,dstRgb,srcAlpha,dstAlpha);
        functions.blendEquation(opRgb,opAlpha);
        (blend ? functions.enable : functions.disable)(GL_BLEND,0);
        for (std::size_t i=0;i<capabilities.size();++i) {
            if (enabled[i]) gl.Enable(capabilities[i]);
            else gl.Disable(capabilities[i]);
        }
    }
};
#endif

struct Vertex {
    Point position, uv;
    std::array<std::uint8_t,4> color;
};
static_assert(sizeof(Vertex)==20);

auto pack(rf::Color color) {
    const auto byte=[](float v){return static_cast<std::uint8_t>(std::clamp(v,0.f,1.f)*255.f+.5f);};
    return std::array{byte(color.r),byte(color.g),byte(color.b),byte(color.a)};
}

bool closeEvent(const SDL_Event& event) {
    return event.type==sdl::quit || (event.type==sdl::window && event.window.event==windowClose);
}
} // namespace

struct Window::Impl final : Canvas {
    rf::Platform& platform;
    std::string title, lastPhase;
#ifdef _WIN32
    std::unique_ptr<win_gpu::Overlay> overlay;
    std::unique_ptr<win_gpu::OverlayBitmap> atlasBitmap,filmBitmap;
    std::vector<win_gpu::OverlayVertex> nativeVertices;
    int filmWidth{},filmHeight{};
#else
    GL gl;
    DrawFunctions drawFunctions;
    unsigned program{}, vao{}, vbo{}, atlas{}, filmTexture{};
    int viewportUniform{}, fontUniform{}, filmUniform{}, filmWidth{}, filmHeight{};
#endif
    std::vector<Vertex> vertices;
    std::optional<unsigned> filmFrame;
    bool skipOpening{};
    std::function<StartupFrame(float)> scene;
    Clock::time_point began=Clock::now();
    Clock::time_point updated{};

    explicit Impl(rf::Platform& p, std::string_view t) : platform(p), title(t) {}
#ifdef _WIN32
    void initialize() {
        auto& gpu=platform.direct3DDevice();
        overlay=std::make_unique<win_gpu::Overlay>(gpu);
        atlasBitmap=std::make_unique<win_gpu::OverlayBitmap>(gpu);
        filmBitmap=std::make_unique<win_gpu::OverlayBitmap>(gpu);
        atlasBitmap->update(detail::atlasWidth,detail::atlasHeight,DXGI_FORMAT_R8_UNORM,detail::fontAtlas());
    }

    void uploadFilm(const StartupFrame& frame) {
        if (filmFrame==frame.index && filmWidth==frame.width && filmHeight==frame.height) return;
        filmBitmap->update(frame.width,frame.height,win_gpu::outputFormat,frame.rgba);
        filmFrame=frame.index;
        filmWidth=frame.width;
        filmHeight=frame.height;
    }
#else
    ~Impl() override {
        if (program) gl.DeleteProgram(program);
        if (vao) gl.DeleteVertexArrays(1,&vao);
        if (vbo) gl.DeleteBuffers(1,&vbo);
        if (atlas) gl.DeleteTextures(1,&atlas);
        if (filmTexture) gl.DeleteTextures(1,&filmTexture);
    }

    unsigned compile(unsigned stage, const char* source) {
        const auto shader=gl.CreateShader(stage);
        gl.ShaderSource(shader,1,&source,nullptr);
        gl.CompileShader(shader);
        int ready=0;
        gl.GetShaderiv(shader,GL_COMPILE_STATUS,&ready);
        if (!ready) {
            std::array<char,1024> log{};
            gl.GetShaderInfoLog(shader,int(log.size()),nullptr,log.data());
            gl.DeleteShader(shader);
            throw std::runtime_error(std::string("Game shell shader compilation failed: ")+log.data());
        }
        return shader;
    }

    void initialize() {
        gl.load([&](const char* name){return platform.resolve(name);});
        drawFunctions.blendEquation=reinterpret_cast<BlendEquation>(platform.resolve("glBlendEquationSeparate"));
        drawFunctions.enable=reinterpret_cast<IndexedCapability>(platform.resolve("glEnablei"));
        drawFunctions.disable=reinterpret_cast<IndexedCapability>(platform.resolve("glDisablei"));
        if (!drawFunctions.blendEquation || !drawFunctions.enable || !drawFunctions.disable)
            throw std::runtime_error("Game shell requires OpenGL blending and indexed draw functions");

        const auto vs=compile(GL_VERTEX_SHADER,R"GLSL(#version 450 core
layout(location=0) in vec2 position;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 tint;
uniform vec2 viewport;
out vec2 vUV;
out vec4 vTint;
void main(){
    gl_Position=vec4(position.x/viewport.x*2.-1.,1.-position.y/viewport.y*2.,0,1);
    vUV=uv;
    vTint=tint;
})GLSL");
        unsigned fs=0;
        try {
            fs=compile(GL_FRAGMENT_SHADER,R"GLSL(#version 450 core
in vec2 vUV;
in vec4 vTint;
uniform sampler2D fontAtlas,startupImage;
out vec4 color;
void main(){
    if(vUV.y>=2.){color=texture(startupImage,vec2(vUV.x,vUV.y-2.))*vTint;return;}
    float coverage=1.;
    if(vUV.x>=0.){
        float d=texture(fontAtlas,vUV).r;
        float edge=clamp(fwidth(d)*.55,.017,.28);
        coverage=smoothstep(.49-edge,.49+edge,d);
    }
    color=vec4(vTint.rgb,vTint.a*coverage);
})GLSL");
        } catch (...) {
            gl.DeleteShader(vs);
            throw;
        }
        program=gl.CreateProgram();
        gl.AttachShader(program,vs);
        gl.AttachShader(program,fs);
        gl.LinkProgram(program);
        gl.DeleteShader(vs);
        gl.DeleteShader(fs);
        int linked=0;
        gl.GetProgramiv(program,GL_LINK_STATUS,&linked);
        if (!linked)
            throw std::runtime_error("Game shell shader linking failed");
        viewportUniform=gl.GetUniformLocation(program,"viewport");
        fontUniform=gl.GetUniformLocation(program,"fontAtlas");
        filmUniform=gl.GetUniformLocation(program,"startupImage");

        const DrawState state(gl,drawFunctions);
        gl.GenVertexArrays(1,&vao);
        gl.GenBuffers(1,&vbo);
        gl.BindVertexArray(vao);
        gl.BindBuffer(GL_ARRAY_BUFFER,vbo);
        for (unsigned i=0;i<3;++i) gl.EnableVertexAttribArray(i);
        gl.VertexAttribPointer(0,2,GL_FLOAT,0,sizeof(Vertex),nullptr);
        gl.VertexAttribPointer(1,2,GL_FLOAT,0,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,uv)));
        gl.VertexAttribPointer(2,4,GL_UNSIGNED_BYTE,1,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,color)));
        gl.GenTextures(1,&atlas);
        gl.BindTexture(GL_TEXTURE_2D,atlas);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);

        unpack([&] {
            gl.TexImage2D(GL_TEXTURE_2D,0,0x8229,detail::atlasWidth,detail::atlasHeight,0,0x1903,
                GL_UNSIGNED_BYTE,detail::fontAtlas().data());
        });
    }

    void unpack(const auto& upload) {
        // Startup can draw while the renderer has its own pixel upload state bound.
        const int unpack=integer(gl,unpackBufferBinding);
        constexpr std::array<GLenum,4> stores{0x0CF5,0x0CF2,0x0CF3,0x0CF4};
        std::array<int,stores.size()> previous{};
        for (std::size_t i=0;i<stores.size();++i) {
            previous[i]=integer(gl,stores[i]);
            gl.PixelStorei(stores[i],i==0?1:0);
        }
        gl.BindBuffer(pixelUnpackBuffer,0);
        upload();
        gl.BindBuffer(pixelUnpackBuffer,unpack);
        for (std::size_t i=0;i<stores.size();++i)
            gl.PixelStorei(stores[i],previous[i]);
    }

    void uploadFilm(const StartupFrame& frame) {
        gl.ActiveTexture(GL_TEXTURE0+1);
        if (!filmTexture) {
            gl.GenTextures(1,&filmTexture);
            gl.BindTexture(GL_TEXTURE_2D,filmTexture);
            gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        } else gl.BindTexture(GL_TEXTURE_2D,filmTexture);
        if (filmFrame==frame.index && filmWidth==frame.width && filmHeight==frame.height) return;
        unpack([&] {
            if (filmWidth==frame.width && filmHeight==frame.height)
                gl.TexSubImage2D(GL_TEXTURE_2D,0,0,0,frame.width,frame.height,GL_RGBA,GL_UNSIGNED_BYTE,frame.rgba.data());
            else
                gl.TexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,frame.width,frame.height,0,GL_RGBA,GL_UNSIGNED_BYTE,frame.rgba.data());
        });
        filmFrame=frame.index;
        filmWidth=frame.width;
        filmHeight=frame.height;
    }
#endif

    void quad(Rect r, rf::Color top, rf::Color bottom, Point uv0={-1,-1}, Point uv1={-1,-1}) {
        if (r.w<=0 || r.h<=0) return;
        const auto a=pack(top), b=pack(bottom);
        const Vertex tl{{r.x,r.y},uv0,a}, tr{{r.x+r.w,r.y},{uv1.x,uv0.y},a};
        const Vertex bl{{r.x,r.y+r.h},{uv0.x,uv1.y},b}, br{{r.x+r.w,r.y+r.h},uv1,b};
        vertices.insert(vertices.end(),{tl,tr,br,tl,br,bl});
    }

    void gradient(Rect r, rf::Color top, rf::Color bottom) override { quad(r,top,bottom); }

    void triangles(std::span<const rf::V3> positions, rf::Color color) override {
        const auto rgba=pack(color);
        for (const auto p : positions)
            vertices.push_back({{p.x,p.y},{-1,-1},rgba});
    }

    void line(Point a, Point b, rf::Color color, float width) override {
        const float dx=b.x-a.x, dy=b.y-a.y, length=std::hypot(dx,dy);
        if (length<=0 || width<=0) return;
        const float x=-dy*(width*.5f/length), y=dx*(width*.5f/length);
        const auto rgba=pack(color);
        const Vertex a0{{a.x-x,a.y-y},{-1,-1},rgba}, a1{{a.x+x,a.y+y},{-1,-1},rgba};
        const Vertex b0{{b.x-x,b.y-y},{-1,-1},rgba}, b1{{b.x+x,b.y+y},{-1,-1},rgba};
        vertices.insert(vertices.end(),{a0,b0,b1,a0,b1,a1});
    }

    void text(Point p, std::string_view text, float scale, rf::Color color) override {
        const auto start=p.x;
        for (unsigned char ch : text) {
            if (ch=='\n') {
                p={start,p.y+detail::lineAdvance*scale};
                continue;
            }
            if (ch!=' ') {
                const int glyph=(ch>=33 && ch<=126?ch:'?')-32;
                const float x=float(glyph%16*detail::glyphWidth);
                const float y=float(glyph/16*detail::glyphHeight);
                const Point uv0{(x+.5f)/detail::atlasWidth,(y+.5f)/detail::atlasHeight};
                const Point uv1{(x+detail::glyphWidth-.5f)/detail::atlasWidth,(y+detail::glyphHeight-.5f)/detail::atlasHeight};
                quad({p.x-.48f*scale,p.y-.34f*scale,6.4f*scale,8.f*scale},color,color,uv0,uv1);
            }
            p.x+=detail::glyphAdvance*scale;
        }
    }

    void circle(Point center, float radius, rf::Color color) {
        const auto rgba=pack(color);
        for (int i=0;i<64;++i) {
            const float a=2*rf::pi*i/64, b=2*rf::pi*(i+1)/64;
            vertices.push_back({center,{-1,-1},rgba});
            vertices.push_back({{center.x+std::cos(a)*radius,center.y+std::sin(a)*radius},{-1,-1},rgba});
            vertices.push_back({{center.x+std::cos(b)*radius,center.y+std::sin(b)*radius},{-1,-1},rgba});
        }
    }

    void flush(float w, float h,const StartupFrame* frame=nullptr,rf::gfx::FramePixels* capture=nullptr) {
#ifdef _WIN32
        auto& gpu=platform.direct3DDevice();
        gpu.beginOutput(platform.width,platform.height);
        if (frame) uploadFilm(*frame);
        nativeVertices.clear();
        nativeVertices.reserve(vertices.size());
        constexpr float colorScale=1.f/255.f;
        for (const auto& vertex:vertices) {
            const auto [r,g,b,a]=vertex.color;
            nativeVertices.push_back({vertex.position.x,vertex.position.y,vertex.uv.x,vertex.uv.y,
                {r*colorScale,g*colorScale,b*colorScale,a*colorScale}});
        }
        overlay->begin(w,h,true);
        const auto data=overlay->uploadVertices(nativeVertices);
        overlay->vertices(data,0,static_cast<unsigned>(nativeVertices.size()),
            atlasBitmap->descriptor(),filmBitmap->descriptor());
#else
        DrawState state(gl,drawFunctions);
        state.prepare(platform.width,platform.height);
        gl.UseProgram(program);
        gl.Uniform2f(viewportUniform,w,h);
        gl.Uniform1i(fontUniform,0);
        gl.Uniform1i(filmUniform,1);
        if (frame) uploadFilm(*frame);
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindTexture(GL_TEXTURE_2D,atlas);
        gl.BindVertexArray(vao);
        gl.BindBuffer(GL_ARRAY_BUFFER,vbo);
        gl.BufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(vertices.size()*sizeof(Vertex)),vertices.data(),GL_STREAM_DRAW);
        gl.DrawArrays(GL_TRIANGLES,0,static_cast<int>(vertices.size()));
#endif
        // The shell runs before Renderer construction. The swap chain still
        // holds this exact loading frame here, including its progress overlay.
        if (capture) {
            try {
#ifdef _WIN32
                *capture=gpu.capture();
#else
                const auto stride=std::size_t(platform.width)*4u;
                capture->width=platform.width;
                capture->height=platform.height;
                capture->rgba.resize(stride*std::size_t(platform.height));
                gl.ReadPixels(0,0,platform.width,platform.height,GL_RGBA,GL_UNSIGNED_BYTE,capture->rgba.data());
                for (int y=0;y<platform.height/2;++y) {
                    auto* row=capture->rgba.data()+stride*std::size_t(y);
                    std::swap_ranges(row,row+stride,capture->rgba.data()+stride*std::size_t(platform.height-1-y));
                }
#endif
            } catch (const std::exception&) {
                *capture={}; // A failed screenshot must not abort startup.
            }
        }
        platform.present();
    }
};

Window::Window(rf::Platform& platform, std::string_view title) : impl(std::make_unique<Impl>(platform,title)) {
    impl->initialize();
}
Window::~Window() = default;

void Window::setStartupScene(std::function<StartupFrame(float)> scene) {
    impl->scene=std::move(scene);
    beginStartup();
}

void Window::beginStartup() {
    impl->began=Clock::now();
    impl->updated={};
    impl->filmFrame.reset();
    impl->skipOpening=false;
}

void Window::showStartup(std::string_view phase, std::string_view detailText, bool force,std::optional<float> completion) {
    auto& p=*impl;
    const auto now=Clock::now();
    if (!force && phase==p.lastPhase && now-p.updated<std::chrono::milliseconds(33))
        return;
    const auto input=pollInput();
    if (input.quit || input.back)
        throw StartupCancelled{};
    p.skipOpening|=input.select;
    if (p.platform.width<=0 || p.platform.height<=0)
        return;

    p.updated=now;
    p.lastPhase=phase;
    const float w=float(p.platform.width), h=float(p.platform.height);
    const float scale=std::min({w/1280.f,h/720.f,3.f}), cx=w*.5f, cy=h*.37f;
    p.vertices.clear();
    const float elapsed=std::chrono::duration<float>(now-p.began).count();
    const auto picture=p.scene?p.scene(elapsed):StartupFrame{};
    if (picture.width>0 && picture.height>0 && picture.width<=4096 && picture.height<=4096 &&
        picture.rgba.size()==std::size_t(picture.width)*picture.height*4u) {
        const float aspect=float(picture.width)/float(picture.height);
        const float keepX=std::min(1.f,(w/h)/aspect),keepY=std::min(1.f,aspect/(w/h));
        p.quad({0,0,w,h},{1,1,1,1},{1,1,1,1},{.5f-.5f*keepX,2.5f-.5f*keepY},{.5f+.5f*keepX,2.5f+.5f*keepY});
        p.gradient({0,h*.51f,w,h*.49f},{.013f,.022f,.037f,0},{.013f,.019f,.027f,.95f});
        const float x=48.f*scale,y=h-146.f*scale;
        const rf::Color cream{.94f,.96f,.95f,1}, accent{.76f,.98f,.46f,1}, mute{.71f,.77f,.82f,1};
        p.text({x,y},p.title,3.75f*scale,cream);
        p.text({x,y+46.f*scale},phase,2.10f*scale,accent);
        p.text({x,y+73.f*scale},detailText,1.56f*scale,mute);
        const float bar=std::min(w-x*2.f,428.f*scale),level=y+111.f*scale;
        p.gradient({x,level,bar,3.f*scale},{.27f,.34f,.39f,.89f},{.27f,.34f,.39f,.89f});
        if (completion) p.gradient({x,level,bar*rf::clamp(*completion),3.f*scale},accent,accent);
        else p.gradient({x+bar*.78f*std::fmod(elapsed*.40f,1.f),level,bar*.22f,3.f*scale},accent,accent);
        p.flush(w,h,&picture);
        return;
    }
    p.gradient({0,0,w,h},{.015f,.024f,.038f,1},{.035f,.055f,.075f,1});
    for (int i=0;i<90;++i) {
        const float x=float((i*193+31)%1279)/1280*w, y=float((i*317+47)%719)/720*h;
        const float size=(i%4==0?2.f:1.f)*scale;
        const rf::Color color{.42f,.54f,.61f,.65f};
        p.gradient({x,y,size,size},color,color);
    }
    p.circle({cx,cy},78*scale,{.12f,.22f,.27f,1});
    p.circle({cx-4*scale,cy-4*scale},72*scale,{.67f,.72f,.72f,1});
    for (const auto crater : std::array<rf::V3,5>{{{25,-23,13},{-24,-13,18},{8,29,16},{-33,26,8},{36,13,6}}})
        p.circle({cx+crater.x*scale,cy+crater.y*scale},crater.z*scale,{.49f,.56f,.57f,1});
    p.line({cx-105*scale,cy+35*scale},{cx+105*scale,cy-35*scale},{.35f,.85f,.79f,.8f},2*scale);
    const auto centered=[&](float y, std::string_view text, float font, rf::Color color) {
        if (text.empty()) return;
        const float width=float(text.size())*detail::glyphAdvance;
        const float size=std::min(font*scale,w*.92f/width);
        p.text({cx-width*size*.5f,y},text,size,color);
    };
    centered(cy+115*scale,p.title,4.2f,{.92f,.97f,.95f,1});
    centered(cy+169*scale,phase,2.3f,{.55f,.86f,.82f,1});
    centered(cy+201*scale,detailText,1.65f,{.57f,.65f,.71f,1});
    const float barW=380*scale, barY=cy+245*scale;
    const rf::Color track{.11f,.19f,.23f,1}, progress{.38f,.88f,.78f,1};
    p.gradient({cx-barW*.5f,barY,barW,3*scale},track,track);
    const float t=std::fmod(elapsed*.40f,1.f);
    if (completion) p.gradient({cx-barW*.5f,barY,barW*rf::clamp(*completion),3*scale},progress,progress);
    else p.gradient({cx-barW*.5f+t*(barW-70*scale),barY,70*scale,3*scale},progress,progress);
    p.flush(w,h);
}

void Window::showShaderProgress(const rf::gfx::ShaderBuildProgress& progress) {
    auto detailText=std::to_string(progress.completed);
    if (progress.planned) detailText+=" of "+std::to_string(progress.planned);
#ifdef _WIN32
    detailText+=" graphics pipelines ready";
#else
    detailText+=" shaders ready";
#endif
    if (progress.caching)
        detailText+=" / "+std::to_string(progress.cached)+" cached";
    const auto completed=progress.planned?std::optional(float(progress.completed)/progress.planned):std::nullopt;
    showStartup(progress.phase,detailText,false,completed);
}

void Window::presentLoading(std::string_view phase,int percent,const StartupFrame& backdrop,float opening,rf::gfx::FramePixels* capture) {
    auto& p=*impl;
    if (p.platform.width<=0 || p.platform.height<=0) return;
    const float w=float(p.platform.width),h=float(p.platform.height);
    const float scale=std::min(w/960.f,h/540.f);
    const float margin=w*.077f,width=w-2.f*margin,rail=h*.882f;
    const int progress=std::clamp(percent,0,100);
    const auto value=std::to_string(progress)+"%";
    const float textSize=1.50f*scale;
    const float valueWidth=float(value.size())*detail::glyphAdvance*textSize;
    const float phaseScale=std::min(textSize,(width-valueWidth-14.f*scale)/
        (float(std::max(std::size_t{1},phase.size()))*detail::glyphAdvance));
    const float t=std::isfinite(opening)?std::clamp(opening,0.f,1.f):1.f;
    const float eased=t*t*(3.f-2.f*t);
    const rf::Color top{.025f,.040f,.064f,1},base{.010f,.015f,.024f,1};
    const rf::Color text{.93f,.95f,.97f,1};
    const rf::Color amber{1.f,.50f,.20f,1},hot{1.f,.76f,.47f,1};
    const bool hasArt=backdrop.width>0 && backdrop.height>0 && backdrop.width<=4096 && backdrop.height<=4096 &&
        backdrop.rgba.size()==std::size_t(backdrop.width)*backdrop.height*4u;
    p.vertices.clear();
    p.gradient({0,0,w,h},top,base);
    if (hasArt) {
        const float aspect=float(backdrop.width)/float(backdrop.height);
        const float zoom=1.f+.080f*eased;
        const float halfX=.5f*std::min(1.f,(w/h)/aspect)/zoom;
        const float halfY=.5f*std::min(1.f,aspect/(w/h))/zoom;
        const float cx=std::clamp(.51f+.085f*(1.f-2.f*halfX)+.009f*eased,halfX,1.f-halfX);
        const float cy=std::clamp(.5f+.009f*eased,halfY,1.f-halfY);
        const float fade=.88f+.12f*eased;
        const rf::Color tone{1,1,1,fade};
        p.quad({0,0,w,h},tone,tone,{cx-halfX,2.f+cy-halfY},{cx+halfX,2.f+cy+halfY});
    }

    p.gradient({0,h*.59f,w,h*.41f},{.013f,.02f,.034f,0},{.010f,.015f,.024f,.985f});
    // Keep the title and the rail on the overlay, independent of the picture crop.
    const float reveal=std::clamp(t*2.15f,0.f,1.f);
    const float titleReveal=reveal*(2.f-reveal);
    const float titleX=margin-32.f*scale*(1.f-titleReveal);
    const float titleY=h*.30f;
    const float titleSize=std::min(5.45f*scale,w*.425f/
        (float(std::max(std::size_t{1},p.title.size()))*detail::glyphAdvance));
    const rf::Color titleColor{text.r,text.g,text.b,titleReveal};
    p.text({titleX,titleY},p.title,titleSize,titleColor);
    const float stripeY=titleY+8.9f*titleSize;
    p.line({titleX,stripeY},{titleX+76.f*scale*titleReveal,stripeY},amber,2.3f*scale);
    p.line({titleX+83.f*scale,stripeY},{titleX+95.f*scale,stripeY},hot,2.3f*scale*titleReveal);
    if (t>0.f && t<1.f) {
        const float sweep=w*(1.36f*eased-.36f);
        const float glint=.25f*std::sin(rf::pi*t);
        p.line({sweep,h*.726f},{sweep+w*.30f,h*.694f},{amber.r,amber.g,amber.b,glint},1.7f*scale);
        p.line({sweep-w*.15f,h*.753f},{sweep+w*.13f,h*.727f},{hot.r,hot.g,hot.b,glint*.50f},scale);
        if (hasArt) {
            // Embers lift away from the lead car into the pit-lane spray.
            for (unsigned i=0;i<24u;++i) {
                const float seed=float((i*37u)%101u)*.01f;
                const float travel=std::fmod(t*(.72f+seed*.8f)+float(i)*.27f,1.f);
                const float x=w*(.73f+seed*.155f+travel*.125f);
                const float y=h*(.708f-seed*.068f-travel*(.016f+seed*.052f));
                const float alpha=glint*std::sin(rf::pi*travel)*(.28f+.72f*seed);
                p.line({x,y},{x-9.f*scale*(.4f+seed),y+2.f*scale},
                    {hot.r,hot.g,hot.b,alpha},scale*(.55f+seed));
            }
        }
    }
    if (t>=1.f) {
        p.text({margin,rail-23.f*scale},phase,phaseScale,text);
        p.text({margin+width-valueWidth,rail-23.f*scale},value,textSize,hot);
        const float filled=width*float(progress)*.01f,thickness=3.2f*scale;
        const rf::Color track{.24f,.28f,.33f,.92f};
        p.gradient({margin,rail,width,thickness},track,track);
        p.gradient({margin,rail,filled,thickness},hot,amber);
        if (progress>0) {
            const rf::Color glow{1.f,.48f,.19f,.27f};
            p.gradient({margin,rail+thickness,filled,3.f*scale},glow,{glow.r,glow.g,glow.b,0.f});
        }
    }
    p.flush(w,h,hasArt?&backdrop:nullptr,capture);
}

void Window::presentFilm(const StartupFrame& frame,std::string_view hint) {
    auto& p=*impl;
    if (p.platform.width<=0 || p.platform.height<=0) return;
    if (frame.width<=0 || frame.height<=0 || frame.width>4096 || frame.height>4096 ||
        frame.rgba.size()!=std::size_t(frame.width)*frame.height*4u)
        throw std::invalid_argument("Invalid cinematic frame");
    const float w=float(p.platform.width),h=float(p.platform.height);
    const float scale=std::min(w/float(frame.width),h/float(frame.height));
    const float filmWidth=float(frame.width)*scale,filmHeight=float(frame.height)*scale;
    p.vertices.clear();
    p.gradient({0,0,w,h},{0,0,0,1},{0,0,0,1});
    p.quad({(w-filmWidth)*.5f,(h-filmHeight)*.5f,filmWidth,filmHeight},
        {1,1,1,1},{1,1,1,1},{0,2},{1,3});
    if (!hint.empty()) {
        const float unit=std::clamp(std::min(w/960.f,h/540.f),.55f,2.4f);
        const float width=float(hint.size())*detail::glyphAdvance*unit;
        const float x=w-width-21.f*unit,y=h-22.f*unit;
        p.gradient({x-8.f*unit,y-6.f*unit,width+15.f*unit,17.f*unit},
            {.017f,.022f,.028f,.74f},{.017f,.022f,.028f,.74f});
        p.text({x,y},hint,unit,{.91f,.93f,.96f,.9f});
    }
    p.flush(w,h,&frame);
}

void Window::finishStartup(float durationSeconds) {
    auto& p=*impl;
    if (!p.scene || !std::isfinite(durationSeconds)) return;
    const auto duration=std::chrono::duration<float>(durationSeconds);
    while (!p.skipOpening && Clock::now()-p.began<duration) {
        showStartup("Ready to drive","Press Enter to skip",false,1.f);
        if (!p.skipOpening) SDL_Delay(12);
    }
}

rf::gfx::RendererStartup Window::rendererStartup(bool cacheShaders) {
    return {cacheShaders,{},[this](const auto& progress){showShaderProgress(progress);}};
}

Input Window::pollInput() {
    auto& platform=impl->platform;
    platform.dimensions();
    Input input;
    input.pointer={-1,-1};
    if (!platform.window)
        return input;

    int x=0, y=0, width=0, height=0;
    SDL_GetWindowSize(platform.window,&width,&height);
    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
        if (closeEvent(event)) input.quit=true;
        if (event.type==sdl::keyDown && !event.key.repeat) {
            const auto key=event.key.keysym.scancode;
            input.select|=key==sdl::key::enter || key==keypadEnter;
            input.up|=key==sdl::key::up;
            input.down|=key==sdl::key::down;
            input.back|=key==sdl::key::esc;
        }
        if (event.type==sdl::mouseDown && event.button.button==sdl::buttonLeft) {
            input.click=true;
            x=event.button.x;
            y=event.button.y;
        }
    }
    if (!input.click)
        SDL_GetMouseState(&x,&y);
    if ((input.click || (SDL_GetWindowFlags(platform.window)&mouseFocus)) && width>0 && height>0)
        input.pointer={float(x)*float(platform.width)/float(width),float(y)*float(platform.height)/float(height)};
    return input;
}

std::optional<std::size_t> Window::present(Menu& menu, const Page& page, const Input& input, const Theme& theme) {
    auto& p=*impl;
    p.platform.dimensions();
    if (p.platform.width<=0 || p.platform.height<=0)
        return {};
    const float scale=std::clamp(std::min(p.platform.width/1280.f,p.platform.height/720.f),.65f,3.f);
    const float w=p.platform.width/scale, h=p.platform.height/scale;
    auto logical=input;
    logical.pointer={input.pointer.x/scale,input.pointer.y/scale};
    p.vertices.clear();
    auto selected=menu.draw(p,w,h,page,logical,theme);
    p.flush(w,h);
    return selected;
}

} // namespace jsd::shell
