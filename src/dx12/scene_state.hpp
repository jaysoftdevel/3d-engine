#pragma once

#include "scene_frame.hpp"
#include "dxr_city.hpp"
#include "dlss.hpp"
#include "fsr2.hpp"
#include "scene_order.hpp"
#include "draw_submission.hpp"
#include "pipeline_cache.hpp"

#include <frontier/culling.hpp>
#include <frontier/detail/light_clusters.hpp>

namespace rf::gfx::dx12 {

struct SceneTargets {
    unsigned width{},height{};
    ComPtr<ID3D12Resource> hdr,depth;
    ComPtr<ID3D12DescriptorHeap> rtv,dsv,readDsv;
    Descriptor srv,depthSrv;
    D3D12_CPU_DESCRIPTOR_HANDLE colorView() const { return rtv->GetCPUDescriptorHandleForHeapStart(); }
    D3D12_CPU_DESCRIPTOR_HANDLE depthViewHandle() const { return dsv->GetCPUDescriptorHandleForHeapStart(); }
    D3D12_CPU_DESCRIPTOR_HANDLE depthReadViewHandle() const { return readDsv->GetCPUDescriptorHandleForHeapStart(); }
    void ensure(Device& gpu,unsigned w,unsigned h);
    void release(Device& gpu);
};

struct SunTarget {
    unsigned edge{};
    ComPtr<ID3D12Resource> depth;
    ComPtr<ID3D12DescriptorHeap> dsv;
    Descriptor srv;
    D3D12_CPU_DESCRIPTOR_HANDLE view() const { return dsv->GetCPUDescriptorHandleForHeapStart(); }
    void ensure(Device& gpu,unsigned size);
    void release(Device& gpu);
};

struct ColorTarget {
    unsigned width{},height{};
    ComPtr<ID3D12Resource> color;
    ComPtr<ID3D12DescriptorHeap> rtv;
    Descriptor srv,uav;
    D3D12_CPU_DESCRIPTOR_HANDLE view() const { return rtv->GetCPUDescriptorHandleForHeapStart(); }
    void ensure(Device& gpu,unsigned w,unsigned h,DXGI_FORMAT format=hdrFormat,bool writable=false);
    void release(Device& gpu);
};

struct FroxelTarget {
    unsigned width{},height{},slices{};
    ComPtr<ID3D12Resource> volume;
    Descriptor srv,uav;
    void ensure(Device& gpu,unsigned w,unsigned h,unsigned depth);
    void release(Device& gpu);
};

struct Candidate {
    const Draw* draw;
    const Mesh* mesh;
    Mat4 model;
    float viewDepth,nearDepth;
    unsigned pipeline;
    bool inCamera,castsShadow,castsFarShadow,blended;
};
struct VisibilityDecision {
    V3 halfExtent{};
    unsigned trianglesSaved{},depthElements{};
    bool culled{},nearby{},lod{},moving{};
};
struct Batch { const Mesh* mesh; unsigned first,count,pipeline; float nearDepth; };
enum class ScenePass {
    Color, Shadow, Depth, MotionDepth, ColorWithDepth, ReflectiveOpaque, ReflectiveOpaqueWithDepth,
    OpaqueWithMotion, ReflectiveOpaqueWithMotion
};
struct RenderQueue {
    std::vector<Instance> instances;
    std::vector<SceneLight> lights;
    std::vector<std::array<unsigned,2>> tileRanges;
    std::vector<unsigned> tileLights;
    std::vector<Mark> damage;
    std::vector<Batch> opaque,transparent,shadows,farShadows;
    std::vector<Sprite> sprites;
    std::vector<FogRegion> fogRegions;
    unsigned lightSpriteStart{};
    bool nearbyReceiver{},contactLight{},earlyDepth{},depthSprites{};
    void reset() {
        // prepare() resizes and overwrites all instance slots after selection.
        // Retaining the size avoids clearing the full stream on every frame.
        lights.clear();
        tileRanges.clear();
        tileLights.clear();
        damage.clear();
        opaque.clear();
        transparent.clear();
        shadows.clear();
        farShadows.clear();
        sprites.clear();
        fogRegions.clear();
        lightSpriteStart=0;
        nearbyReceiver=contactLight=earlyDepth=depthSprites=false;
    }
};
struct FrameScratch {
    RenderQueue queue;
    std::vector<Candidate> candidates;
    std::vector<VisibilityDecision> decisions;
    std::vector<unsigned> movingCandidates;
    SceneOrder order;
    OpaqueBatchOrder<Batch> opaqueOrder;
    std::vector<std::array<Float4,3>> packedDecals;
    std::vector<Uint4> damage;
    std::vector<detail::ProjectedLight> projectedLights;
    std::vector<detail::LightSliceClip> lightClips;
    std::vector<std::pair<float,Sprite>> transparentSprites;
    std::vector<Sprite> additiveSprites;
};

struct TemporalState {
    ColorTarget motion;
    std::array<ColorTarget,2> history;
    std::unordered_map<uint64_t,Mat4> models;
    Mat4 previousViewProjection;
    Camera previousCamera,jitterAnchor;
    unsigned slot{},sequence{},stationaryFrames{};
    bool valid{};
};

struct ReflectionHistory {
    std::array<ColorTarget,2> traces;
    Float4 reprojection;
    unsigned slot{};
    bool valid{};
};
struct OcclusionHistory {
    std::array<ColorTarget,2> targets;
    Float4 jitter;
    unsigned slot{};
    bool valid{};
};

struct SceneState {
    Device& gpu;
    PipelineCache cache;
    std::uint64_t rootKey{};
    SceneTargets scene,preview;
    DxrCity dxrCity;
    Dlss dlss;
    Fsr2 fsr2;
    bool fsrFrame{},preferFsr{};
    ColorTarget dlssMotionTarget;
    bool dlssFrame{},dxrSurface{},dxrBlocked{},dlssBlocked{};
    ComPtr<ID3D12PipelineState> dlssVelocity,dlssPublish,dxrTrace;
    std::array<ComPtr<ID3D12PipelineState>,8> dxrSurfacePipelines;
    std::array<ComPtr<ID3D12PipelineState>,4> dxrMesh,dxrRead,dxrOpaqueMotion,dxrReflectiveMotion;
    bool prepareRays(bool shadow,bool reflection,bool prepass,bool motion,bool reflective);
    bool prepareDlssPipelines();
    bool waveDepthChecked{};
    ComPtr<ID3D12PipelineState> waveDepth;
    bool prepareWaveDepth();
    SunTarget sun,sunFar;
    ColorTarget bloomPrefilterTarget,bloomTarget,motionFiltered;
    ColorTarget exposureTiles;
    std::array<ColorTarget,2> exposureMeters;
    unsigned exposureSlot{};
    bool exposureValid{};
    OcclusionHistory occlusion;
    ColorTarget particleAxes,shadowBounds;
    ComPtr<ID3D12PipelineState> computeOcclusion,computeParticles,computeShadowBounds;
    ColorTarget reflectionSurface,reflectionDepthFine,reflectionDepthCoarse;
    ReflectionHistory reflections;
    FroxelTarget froxels;
    ComPtr<ID3D12RootSignature> root;
    std::array<ComPtr<ID3D12PipelineState>,16> meshPipelines;
    std::array<ComPtr<ID3D12PipelineState>,8> cameraDepthPipelines,readDepthPipelines;
    std::array<ComPtr<ID3D12PipelineState>,8> reflectionSurfacePipelines;
    std::array<ComPtr<ID3D12PipelineState>,4> shadowPipelines;
    std::array<ComPtr<ID3D12PipelineState>,2> particlePipelines;
    ComPtr<ID3D12PipelineState> sky,bloomPrefilter,bloom,resolve,resolveHdr10,integrateFog;
    FrameScratch scratch;
    DrawSubmission submission;
    TemporalState temporal;
    ComPtr<ID3D12PipelineState> temporalResolve,motionResolve;
    ComPtr<ID3D12PipelineState> traceReflection,compositeReflection,reduceReflectionDepth;
    ComPtr<ID3D12PipelineState> luminancePipeline,meterPipeline,traceOcclusion,compositeOcclusion;
    std::array<ComPtr<ID3D12PipelineState>,8> motionPipelines;
    std::array<ComPtr<ID3D12PipelineState>,8> opaqueMotionPipelines;
    std::array<ComPtr<ID3D12PipelineState>,4> reflectiveMotionPipelines;
    bool deferredWarmup{};
    ID3D12PipelineState* motionPipeline(unsigned index);
    ID3D12PipelineState* opaqueMotionPipeline(unsigned index,bool reflective);
    SceneState(Device&,const GraphicsSettings&,const RendererStartup&,ShaderCacheStatistics&);
    ~SceneState();
    void warmupDeferredPipelines(ShaderCacheStatistics& stats,const std::function<void(const ShaderBuildProgress&)>& progress);
    void prepareConfiguredPipelines(const GraphicsSettings& settings);
    ID3D12PipelineState* pipeline(unsigned index,bool depthReadOnly=false);
    ID3D12PipelineState* reflectionPipeline(unsigned index,bool depthReadOnly);
    ID3D12PipelineState* cameraDepthPipeline(unsigned index);
    ID3D12PipelineState* shadowPipeline(unsigned index);
    ID3D12PipelineState* particlePipeline(unsigned index);
};

ComPtr<ID3D12DescriptorHeap> viewHeap(Device& gpu,D3D12_DESCRIPTOR_HEAP_TYPE type);
ComPtr<ID3D12Resource> target(Device& gpu,unsigned width,unsigned height,DXGI_FORMAT resourceFormat,
    DXGI_FORMAT clearFormat,D3D12_RESOURCE_FLAGS flags,D3D12_RESOURCE_STATES state,std::array<float,4> value);
void tileLights(FrameScratch& scratch,Frame& frame,std::span<const Light> lights,const Mat4& view,
    const Mat4& projection,float nearPlane,float farPlane,const SceneTargets& targets,Statistics* stats);
void addSprites(FrameScratch& scratch,std::span<const ParticleSprite> sprites,const Camera& camera,
    const CullingFrustum& frustum,float inverseProjectionHeight,Statistics& stats);
void prepareFroxelFog(Frame& frame,FrameScratch& scratch,std::span<const FogVolume> regions,
    const CullingFrustum& frustum,const GraphicsSettings& settings,const SceneTargets& targets,
    float farPlane);
Mat4 shadowMatrix(const Camera& camera,const Environment& env,float range,unsigned edge,
    Float4& filter);
void renderScene(SceneState& state,SceneTargets& targets,const Frame& frame,const RenderQueue& queue,
    D3D12_CPU_DESCRIPTOR_HANDLE destination,int x,int y,int width,int height,bool shadeSkyCoarsely,Statistics* stats);

} // namespace rf::gfx::dx12
