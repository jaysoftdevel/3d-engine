#pragma once
#include "frontier/jobs.hpp"
#include "../mesh_archive.hpp"
#include "../mip_backing.hpp"

#include "overlay.hpp"
#include "stream_demand.hpp"
#include "../mip_reveal.hpp"
#include "../texture_stream_order.hpp"

#include <array>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rf::gfx::dx11 {
struct Mesh {
    ComPtr<ID3D11Buffer> vertices,indices;
    std::vector<Vertex> source;
    std::vector<unsigned> sourceIndices;
    detail::MeshArchive::Ref backing{};
    V3 center{},half{};
    unsigned count{};
    std::size_t bytes{};
    std::size_t dynamicCapacity{};
    StreamDemand demand;
    unsigned lastUse{},drawFrame{};
};
struct Texture {
    ComPtr<ID3D11Texture2D> data;
    ComPtr<ID3D11ShaderResourceView> view,uiView;
    PreparedMipChain mips;
    std::vector<detail::MipBacking> backing;
    std::span<const unsigned char> source(std::size_t level) const noexcept {
        if (level<backing.size()) return backing[level].view(mips[level]);
        return mips[level];
    }
    DXGI_FORMAT format=outputFormat;
    int width{},height{},resident{},coarse{};
    std::size_t bytes{};
    bool normalXY{},atlas{};
    detail::TextureDemand demand;
    unsigned lastUse{},promotedAt{};
    detail::MipReveal reveal;
};
struct UiVertex { float x,y; Color color; };
struct UiImage { TextureId texture; std::size_t first; float x,y,w,h; ImageRegion region; Color tint; };
class Scene;
}

namespace rf::gfx {
struct Renderer::Impl {
    Impl(Platform&,GraphicsSettings,const RendererStartup&);
    ~Impl();
    Platform& platform;
    dx11::Device& gpu;
    Jobs jobs;
    Capabilities caps;
    SettingsReport report;
    ShaderCacheStatistics shader;
    Statistics stats;
    SceneObserver* observer{};
    std::unique_ptr<dx11::Scene> scene;
    std::unique_ptr<dx11::Overlay> overlay;
    Camera camera;
    Environment environment;
    std::vector<Draw> draws;
    std::vector<Light> lights;
    std::optional<Terrain> ground;
    std::vector<ParticleSprite> sprites;
    std::vector<Vertex> extraGeometry,tireVertices,mistVertices,glowVertices;
    std::vector<TireDecal> tireMarks;
    std::vector<std::vector<SurfaceMark>> damage;
    std::vector<dx11::UiVertex> ui;
    std::vector<dx11::UiImage> images;
    std::vector<dx11::OverlayVertex> overlayVertices;
    std::unordered_map<unsigned,dx11::Mesh> meshes;
    std::unordered_map<unsigned,dx11::Texture> textures;
    std::vector<unsigned> meshRequests,textureRequests;
    detail::TextureQueues textureRequestQueues;
    std::unordered_set<unsigned> residentMeshes;
    std::vector<std::pair<float,unsigned>> meshRequestPriorities;
    std::array<MeshId,3> primitives{};
    MeshId terrainMesh{},extras{},particlesMesh{},glowsMesh{},decalsMesh{};
    int terrainX{},terrainZ{};
    unsigned terrainRevision{},terrainSeed{};
    TextureId white{},flatNormal{};
    unsigned nextMesh=1,nextTexture=1,nextEnvironment=1,streamFrame=1;
    unsigned presentedVertices{},presentedImages{};
    std::uint64_t frameId{};
    detail::MeshArchive meshArchive;
    detail::MipCache mipCache;
    std::size_t stagedMeshBytes{},stagedTextureBytes{};
    bool uiOnly{},rendered{};
    Color background{};

    void stream(bool preload,bool paced=false);
    void upload(unsigned id,dx11::Mesh&);
    void upload(dx11::Texture&,int firstMip);
    TextureId addTexture(dx11::ComPtr<ID3D11Texture2D>,int,int,DXGI_FORMAT);
    void drawScene(std::span<const Draw>,const Camera&,const Environment&,ID3D11RenderTargetView* target,
                   int width,int height,int x=0,int y=0,bool preview=false);
    void drawUi();
};
}
