#pragma once
#include "frontier/jobs.hpp"

#include "device.hpp"
#include "geometry_pages.hpp"
#include <array>
#include <unordered_map>

namespace rf::gfx::dx12 {
using MeshPages=GeometryPages<ComPtr<ID3D12Resource>>;
struct Mesh {
    MeshPages::Slot slot;
    ComPtr<ID3D12Resource> geometry;
    D3D12_VERTEX_BUFFER_VIEW vb{};
    D3D12_INDEX_BUFFER_VIEW ib{};
    unsigned count{};
    V3 center{},halfExtent{};
    float radius{};
    std::size_t bytes{};
    std::vector<Mesh> lods;
    float lodError{},lodPixelError=1.5f;
};
struct DamageGroup {
    std::array<SurfaceMark,8> marks{};
    unsigned count{};
    float padding{};
};
struct Texture {
    ComPtr<ID3D12Resource> resource;
    Descriptor srv;
    int width{},height{};
    Descriptor rawSrv;
    std::size_t bytes{};
    bool normalXY{},uiAtlas{};
    Descriptor uiSrv() const { return rawSrv?rawSrv:srv; }
};
struct BakedReflections {
    TextureId image{};
    float originX{},originZ{},spacing{},heightBase{},heightRange{};
    unsigned columns{},rows{};
};
struct UiVertex { float x,y; Color color; };
struct UiImage { TextureId texture; float x,y,width,height; ImageRegion region; Color tint; std::size_t vertexOffset; };
struct SceneState;
struct UiState;
struct ResourceState;
}

namespace rf::gfx {
struct Renderer::Impl {
    Impl(Platform&,GraphicsSettings,RendererStartup);
    ~Impl();
    Platform& platform;
    dx12::Device& gpu;
    Jobs jobs;
    Capabilities caps;
    SettingsReport report;
    Statistics stats;
    ShaderCacheStatistics shader;
    SceneObserver* observer{};
    Camera camera;
    Environment environment;
    std::optional<Terrain> ground;
    MeshId terrainMesh{},hairMesh{},lineMesh{};
    int terrainX{},terrainZ{},terrainDivisions{};
    unsigned terrainRevision{},terrainSeed{};
    std::vector<Draw> draws;
    std::vector<Light> lights;
    std::vector<FogVolume> fogRegions;
    std::vector<LineSegment> worldLines;
    std::vector<Vertex> hairVertices;
    std::vector<ParticleSprite> sprites;
    std::vector<dx12::DamageGroup> damageMarks;
    std::vector<TireDecal> projectedTires;
    dx12::MeshPages geometryPages;
    std::unordered_map<unsigned,dx12::Mesh> meshes;
    std::unordered_map<unsigned,dx12::Texture> textures;
    std::unordered_map<unsigned,TextureId> environments;
    dx12::BakedReflections localReflections;
    std::array<MeshId,3> primitives{};
    TextureId white{},flatNormal{};
    unsigned nextMesh=1,nextTexture=1,nextEnvironment=1;
    std::vector<dx12::UiVertex> ui;
    std::vector<dx12::UiImage> uiImages;
    std::size_t presentedUiVertices{},presentedUiImages{};
    std::shared_ptr<dx12::ResourceState> resourceState;
    std::shared_ptr<dx12::SceneState> sceneState;
    std::shared_ptr<dx12::UiState> uiState;
    bool uiOnly{},rendered{};
    Color clearColor{};

    void drawScene();
    void drawUi();
    void streamResources(bool preloadMeshes=false,bool preloadView=false,bool paced=false);
    void ensureOutput();
    TextureId addRenderTexture(dx12::ComPtr<ID3D12Resource>,int width,int height,
                               DXGI_FORMAT format=dx12::outputFormat);
};
}
