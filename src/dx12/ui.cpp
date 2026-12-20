#include "renderer_internal.hpp"
#include "overlay.hpp"
#include "dx12_shaders.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace rf::gfx::dx12 {
namespace {

D3D12_SHADER_BYTECODE bytecode(const auto& program) {
    return {program.data(),program.size()};
}

D3D12_VERTEX_BUFFER_VIEW vertexView(Device& gpu,const void* bytes,std::size_t count,unsigned stride) {
    if (!count) return {};
    if (count>std::numeric_limits<UINT>::max()/stride)
        throw std::length_error("Direct3D 12 overlay vertex buffer is too large");
    const auto size=static_cast<UINT>(count*stride);
    auto memory=gpu.allocateUpload(size,16);
    std::memcpy(memory.cpu,bytes,size);
    return {memory.gpu,size,stride};
}

}

Overlay::Overlay(Device& gpu):gpu_(gpu) {
    const D3D12_DESCRIPTOR_RANGE1 ranges[]{
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,D3D12_DESCRIPTOR_RANGE_FLAG_NONE,0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,1,0,D3D12_DESCRIPTOR_RANGE_FLAG_NONE,0},
    };
    D3D12_ROOT_PARAMETER1 parameters[3]{};
    parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants={0,0,4};
    parameters[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
    for (unsigned i=1;i<3;++i) {
        parameters[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[i].DescriptorTable={1,&ranges[i-1]};
        parameters[i].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
    }

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter=D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy=1;
    sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD=D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC signature{};
    signature.Version=D3D_ROOT_SIGNATURE_VERSION_1_1;
    signature.Desc_1_1={3,parameters,1,&sampler,
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
        D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
        D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
        D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS};
    ComPtr<ID3DBlob> serialized;
    require(D3D12SerializeVersionedRootSignature(&signature,&serialized,nullptr),"Serialize Direct3D 12 overlay root signature");
    require(gpu_.device()->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),
        IID_PPV_ARGS(&root_)),"Create Direct3D 12 overlay root signature");

    const D3D12_INPUT_ELEMENT_DESC vertexLayout[]{
        {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
    };
    const D3D12_INPUT_ELEMENT_DESC imageLayout[]{
        {"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,1},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,1},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,32,D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,1},
    };
    static_assert(sizeof(OverlayVertex)==32 && sizeof(OverlayImage)==48);

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline{};
    pipeline.pRootSignature=root_.Get();
    pipeline.PS=bytecode(uiPs);
    pipeline.InputLayout={vertexLayout,3};
    pipeline.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
    pipeline.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    pipeline.RasterizerState.DepthClipEnable=TRUE;
    pipeline.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
    pipeline.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    constexpr D3D12_DEPTH_STENCILOP_DESC stencil{
        D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
    pipeline.DepthStencilState.FrontFace=pipeline.DepthStencilState.BackFace=stencil;
    pipeline.SampleMask=~0u;
    pipeline.SampleDesc.Count=1;
    pipeline.NumRenderTargets=1;
    pipeline.RTVFormats[0]=gpu_.hdr10()?DXGI_FORMAT_R10G10B10A2_UNORM:outputFormat;

    auto& blend=pipeline.BlendState.RenderTarget[0];
    blend.BlendEnable=TRUE;
    blend.SrcBlend=D3D12_BLEND_SRC_ALPHA;
    blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp=D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha=D3D12_BLEND_ONE;
    blend.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
    blend.LogicOp=D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
    pipeline.VS=bytecode(uiVs);
    require(gpu_.device()->CreateGraphicsPipelineState(&pipeline,IID_PPV_ARGS(&vertexPipeline_)),
        "Create Direct3D 12 overlay pipeline");
    pipeline.VS=bytecode(uiImageVs);
    pipeline.InputLayout={imageLayout,3};
    require(gpu_.device()->CreateGraphicsPipelineState(&pipeline,IID_PPV_ARGS(&imagePipeline_)),
        "Create Direct3D 12 instanced UI pipeline");

    empty_=gpu_.allocateSrv();
    D3D12_SHADER_RESOURCE_VIEW_DESC emptyView{};
    emptyView.Format=outputFormat;
    emptyView.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    emptyView.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    emptyView.Texture2D.MipLevels=1;
    gpu_.device()->CreateShaderResourceView(nullptr,&emptyView,empty_.cpu);
}

Overlay::~Overlay() {
    try {
        gpu_.waitIdle();
        gpu_.retire({},empty_);
    } catch (...) {
        // The device owns the heap if teardown follows device removal.
    }
}

void Overlay::begin(float logicalWidth,float logicalHeight,bool shell) {
    logicalWidth_=logicalWidth;
    logicalHeight_=logicalHeight;
    shell_=shell;
}

ID3D12GraphicsCommandList* Overlay::bind(ID3D12PipelineState* pipeline,Descriptor source,Descriptor splash) {
    auto* commands=gpu_.commands();
    const auto rtv=gpu_.outputView();
    const auto [width,height]=gpu_.outputSize();
    const D3D12_VIEWPORT viewport{0,0,float(width),float(height),0,1};
    const D3D12_RECT scissor{0,0,width,height};
    commands->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
    commands->RSSetViewports(1,&viewport);
    commands->RSSetScissorRects(1,&scissor);
    commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    commands->SetPipelineState(pipeline);
    auto* heap=gpu_.srvHeap();
    commands->SetDescriptorHeaps(1,&heap);
    commands->SetGraphicsRootSignature(root_.Get());
    const std::uint32_t constants[]{std::bit_cast<std::uint32_t>(logicalWidth_),
        std::bit_cast<std::uint32_t>(logicalHeight_),std::uint32_t(shell_),std::uint32_t(gpu_.hdr10())};
    commands->SetGraphicsRoot32BitConstants(0,4,constants,0);
    commands->SetGraphicsRootDescriptorTable(1,(source?source:empty_).gpu);
    commands->SetGraphicsRootDescriptorTable(2,(splash?splash:empty_).gpu);
    return commands;
}

D3D12_VERTEX_BUFFER_VIEW Overlay::uploadVertices(std::span<const OverlayVertex> vertices) {
    return vertexView(gpu_,vertices.data(),vertices.size(),sizeof(OverlayVertex));
}

void Overlay::vertices(const D3D12_VERTEX_BUFFER_VIEW& buffer,unsigned first,unsigned count,
                       Descriptor source,Descriptor splash) {
    if (!count) return;
    auto* commands=bind(vertexPipeline_.Get(),source,splash);
    commands->IASetVertexBuffers(0,1,&buffer);
    commands->DrawInstanced(count,1,first,0);
}

void Overlay::images(std::span<const OverlayImage> batch,Descriptor source) {
    if (batch.empty()) return;
    const auto buffer=vertexView(gpu_,batch.data(),batch.size(),sizeof(OverlayImage));
    auto* commands=bind(imagePipeline_.Get(),source,{});
    commands->IASetVertexBuffers(0,1,&buffer);
    commands->DrawInstanced(6,static_cast<UINT>(batch.size()),0,0);
}

OverlayBitmap::~OverlayBitmap() {
    if (!view_) return;
    try {
        gpu_.retire(std::move(texture_),view_);
    } catch (...) {
        // The device owns the heap if teardown follows device removal.
    }
}

void OverlayBitmap::update(int width,int height,DXGI_FORMAT format,std::span<const unsigned char> pixels) {
    const unsigned channels=format==DXGI_FORMAT_R8_UNORM?1u:4u;
    if (width<=0 || height<=0 || width>4096 || height>4096 ||
        (format!=DXGI_FORMAT_R8_UNORM && format!=outputFormat) ||
        pixels.size()!=std::size_t(width)*std::size_t(height)*channels)
        throw std::invalid_argument("Invalid Direct3D 12 overlay bitmap");

    const auto stride=static_cast<unsigned>(width)*channels;
    const unsigned pitch=(stride+D3D12_TEXTURE_DATA_PITCH_ALIGNMENT-1)&~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT-1);
    const auto upload=gpu_.allocateUpload(std::size_t(pitch)*height,D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    for (int row=0;row<height;++row)
        std::memcpy(upload.cpu+std::size_t(row)*pitch,pixels.data()+std::size_t(row)*stride,stride);

    if (!texture_ || width!=width_ || height!=height_ || format!=format_) {
        D3D12_RESOURCE_DESC description{};
        description.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width=static_cast<UINT64>(width);
        description.Height=static_cast<UINT>(height);
        description.DepthOrArraySize=1;
        description.MipLevels=1;
        description.Format=format;
        description.SampleDesc.Count=1;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        ComPtr<ID3D12Resource> replacement;
        require(gpu_.device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&description,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&replacement)),"Create Direct3D 12 overlay bitmap");
        const auto view=gpu_.allocateSrv();
        gpu_.device()->CreateShaderResourceView(replacement.Get(),nullptr,view.cpu);
        if (view_) gpu_.retire(std::move(texture_),view_);
        texture_=std::move(replacement);
        view_=view;
        width_=width;
        height_=height;
        format_=format;
    } else {
        gpu_.transition(texture_.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
    }

    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource=upload.resource;
    source.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint={upload.offset,{format,static_cast<UINT>(width),static_cast<UINT>(height),1,pitch}};
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource=texture_.Get();
    target.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    gpu_.commands()->CopyTextureRegion(&target,0,0,0,&source,nullptr);
    gpu_.transition(texture_.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

struct UiState {
    explicit UiState(Device& gpu):overlay(gpu) {}
    Overlay overlay;
    std::vector<OverlayVertex> vertices;
    std::vector<OverlayImage> images;
};

} // namespace rf::gfx::dx12

namespace rf::gfx {
using dx12::UiVertex;

void Renderer::Impl::drawUi() {
    std::size_t vertex=presentedUiVertices,image=presentedUiImages;
    if (vertex==ui.size() && image==uiImages.size()) return;
    if (!uiState) uiState=std::make_shared<dx12::UiState>(gpu);
    auto& state=*uiState;
    auto& drawing=state.overlay;
    drawing.begin(1280.f,720.f);

    state.vertices.clear();
    const auto base=vertex;
    state.vertices.reserve(ui.size()-base);
    for (std::size_t n=base;n<ui.size();++n) {
        const auto& shape=ui[n];
        state.vertices.push_back({shape.x,shape.y,-1,-1,shape.color});
    }
    const auto buffer=drawing.uploadVertices(state.vertices);
    const auto shapes=[&](std::size_t end) {
        if (vertex>=end) return;
        drawing.vertices(buffer,static_cast<unsigned>(vertex-base),static_cast<unsigned>(end-vertex));
        vertex=end;
        ++stats.drawCalls;
    };
    // Image runs are instanced only when doing so preserves painter's order.
    while (image<uiImages.size()) {
        const auto& first=uiImages[image];
        shapes(first.vertexOffset);
        auto end=image+1;
        while (end<uiImages.size() && uiImages[end].vertexOffset==first.vertexOffset &&
            uiImages[end].texture==first.texture)
            ++end;
        if (const auto texture=textures.find(first.texture.value);texture!=textures.end()) {
            state.images.clear();
            for (auto k=image;k<end;++k) {
                const auto& entry=uiImages[k];
                state.images.push_back({{entry.x,entry.y,entry.width,entry.height},entry.region,entry.tint});
            }
            drawing.images(state.images,texture->second.uiSrv());
            ++stats.drawCalls;
        }
        image=end;
    }
    shapes(ui.size());
    presentedUiVertices=vertex;
    presentedUiImages=image;
}

#include "../ui_shapes.inc"

void Renderer::image(TextureId texture,float x,float y,float width,float height,Color tint) {
    imageRegion(texture,x,y,width,height,{},tint);
}

void Renderer::imageRegion(TextureId texture,float x,float y,float width,float height,ImageRegion region,Color tint) {
    if (!impl->textures.contains(texture.value) || !std::isfinite(x+y+width+height) ||
        width<=0 || height<=0 || !(region.u0>=0 && region.v0>=0 && region.u1<=1 && region.v1<=1 &&
        region.u0<region.u1 && region.v0<region.v1))
        throw std::invalid_argument("Invalid UI image");
    impl->uiImages.push_back({texture,x,y,width,height,region,tint,impl->ui.size()});
}

void Renderer::end() {
    if (impl->observer && impl->observer->recordOnly) return;
    render();
    impl->drawUi();
}

FramePixels Renderer::captureRgba() {
    if (!impl->rendered) throw std::logic_error("Render a frame before capturing it");
    return impl->gpu.capture();
}

void Renderer::screenshot(const std::string& path) {
    screenshot(std::filesystem::path(path));
}

void Renderer::screenshot(const std::filesystem::path& path) {
    std::ofstream output(path,std::ios::binary);
    if (!output) throw std::runtime_error("Cannot write capture");
    screenshot(output);
}

void Renderer::screenshot(std::ostream& output) {
    const auto frame=captureRgba();
    const auto width=std::size_t(frame.width);
    std::vector<char> row(width*3u);
    output<<"P6\n"<<frame.width<<' '<<frame.height<<"\n255\n";
    for (int y=0;y<frame.height;++y) {
        const auto* source=frame.rgba.data()+std::size_t(y)*width*4u;
        for (std::size_t x=0;x<width;++x)
            std::memcpy(row.data()+3*x,source+4*x,3);
        output.write(row.data(),std::streamsize(row.size()));
    }
    if (!output) throw std::runtime_error("Capture write failed");
}

void Renderer::captureBuffers(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    screenshot(directory/"scene.ppm");
    std::ofstream pipeline(directory/"pipeline.txt");
    pipeline<<"Native Direct3D 12 forward renderer. scene.ppm contains the resolved display output.\n";
    if (!pipeline) throw std::runtime_error("Cannot write Direct3D 12 pipeline description");
}

void Renderer::validateFrame() {
    const auto frame=captureRgba();
    if (frame.width<=0 || frame.height<=0 || frame.rgba.size()!=std::size_t(frame.width)*frame.height*4u)
        throw std::runtime_error("Invalid Direct3D 12 frame readback");
    impl->gpu.check();
}

} // namespace rf::gfx
