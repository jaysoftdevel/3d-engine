#pragma once

#include "renderer_internal.hpp"
#include <frontier/detail/light_clusters.hpp>

namespace rf::gfx::dx11 {
using Float4=std::array<float,4>;
struct Target {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> color;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11ShaderResourceView> view;
    unsigned width{},height{};
    void ensure(Device&,unsigned,unsigned,DXGI_FORMAT format,bool sampled);
};
struct Frame {
    Mat4 viewProjection,inverseViewProjection,sunProjection;
    Float4 eye,sun,sunColor,sky,ground,fog,viewport;
    std::array<unsigned,4> grid{};
    Float4 depthRange;
    Float4 irradianceOrigin,irradianceInvSpacing;
    std::array<unsigned,4> irradianceCells{};
    Float4 horizonLight,horizonDirection;
    Float4 atmosphere,cloudLayer,moonDirectionRadius,celestialOptions;
    Float4 starBasisX,starBasisY,starBasisZ;
    Float4 daylightGrade;
};
struct Instance {
    Mat4 model,normal;
    Float4 albedo,emission,finish,features,options,car,movement;
    Float4 optics,weather,scatterTint,refinish;
};
struct DamageMark { Float4 centerRadius,offsetAbrasion,travelCrumple; };
struct Lamp { Float4 positionRadius,colorIntensity,directionCone,shape,emitter,emitterCross; };
struct Candidate {
    const Draw* draw;
    const Mesh* mesh;
    Mat4 model;
    float depth;
};
struct StructuredUpload {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    unsigned capacity{};
    void update(Device&,const void* data,unsigned count,unsigned stride);
};
class Scene {
public:
    explicit Scene(Device&);
    Device& gpu;
    ComPtr<ID3D11VertexShader> vertex,shadowVertex,fullscreen,resolveVertex;
    ComPtr<ID3D11PixelShader> surface,maskShadow,sky,resolve;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> frame,object,presentation,damage;
    ComPtr<ID3D11RasterizerState> raster,wire,shadowRaster,cull;
    ComPtr<ID3D11DepthStencilState> write,read,shadowWrite,off;
    ComPtr<ID3D11SamplerState> clamp,compare;
    ComPtr<ID3D11BlendState> blend,add;
    std::array<ComPtr<ID3D11SamplerState>,17> sampler;
    Target hdr,depth,shadow,previewHdr,previewDepth;
    std::vector<Lamp> lamps;
    std::vector<detail::ProjectedLight> projected;
    std::vector<std::array<unsigned,2>> tileRanges;
    std::vector<unsigned> tileIndices;
    StructuredUpload lightUpload,rangeUpload,indexUpload;
    std::vector<Candidate> opaque,transparent,casters,occluders;

    void lights(Frame&,std::span<const Light>,const Mat4& view,const Mat4& projection,
                unsigned width,unsigned height,Statistics&);
    void beginTiming(std::uint64_t frameId);
    void stamp(unsigned slot);
    void endTiming();
    void statistics(Statistics&);
    ID3D11SamplerState* filtering(int anisotropy);
private:
    struct TimeSample {
        ComPtr<ID3D11Query> disjoint;
        std::array<ComPtr<ID3D11Query>,6> points;
        std::uint64_t frame{};
    };
    std::array<TimeSample,4> timing_;
    TimeSample* active_{};
    std::array<double,6> latest_{};
    std::uint64_t latestFrame_{};
};
}
