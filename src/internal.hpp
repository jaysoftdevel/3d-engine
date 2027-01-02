#pragma once
#include "mesh_archive.hpp"
#include "gl/compact_vertex.hpp"
#include "gl/compact_frame.hpp"
#include "mesh_residency.hpp"
#include "particle_sample.hpp"
#include "mip_backing.hpp"
#include "frontier/jobs.hpp"
#include "frontier/renderer.hpp"
#include "frontier/culling.hpp"
#include "frontier/detail/light_clusters.hpp"
#include "gl.hpp"
#include "mip_reveal.hpp"
#include "texture_stream_order.hpp"
#include "texture_cpu_cache.hpp"
#include "shader_cache.hpp"
#include "frontier/detail/sample_budget.hpp"
#include <future>
#include <limits>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace rf::gfx {
// The program is linked on the context thread when its pass is first used.
class ShaderProgram {
    vl::GL* gl{};
    mutable std::function<unsigned()> link;
    mutable unsigned handle{};

public:
    ShaderProgram() = default;
    ShaderProgram(const ShaderProgram&) = delete;
    ShaderProgram& operator=(const ShaderProgram&) = delete;
    ~ShaderProgram() { if (handle) gl->DeleteProgram(handle); }
    void prepare(vl::GL& api, std::function<unsigned()> build) { gl=&api; link=std::move(build); }
    unsigned linked() const { return handle; }
    void replace(unsigned next) {
        if (handle) gl->DeleteProgram(handle);
        link={};
        handle=next;
    }
    operator unsigned() const {
        if (link) {
            handle=link();
            link={};
        }
        return handle;
    }
    // Program identity checks in material setup must not link unused passes.
    friend bool operator==(unsigned id,const ShaderProgram& program) { return id!=0 && id==program.handle; }
};
IndexedTriangles packGlTriangles(std::span<const Vertex>);
struct GpuMesh {
    unsigned vbo = 0, ibo = 0;
    // Combined indexed meshes keep indices at byte zero, followed by vertices.
    std::size_t vertexOffset() const noexcept {
        return ibo && ibo==vbo?std::size_t(count)*sizeof(unsigned):0u;
    }
    int count = 0;
    unsigned uniqueVertices = 0;
    unsigned revision = 0;
    bool mutableVertices = false;
    V3 center, halfExtent;
    float radius = 0, maxAbsV = 0;
    std::vector<GpuMesh> lods;
    float lodError = 0, lodPixelError = 1.5f;
    // Meshlet-ordered copy of the index buffer with one bounding sphere and normal cone per cluster of triangles.
    unsigned meshletVao = 0, meshletIbo = 0, meshletBuffer = 0, meshletCount = 0;
    bool compactVertices=false;
    std::size_t vertexStride() const noexcept {
        return compactVertices?sizeof(detail::CompactVertex):sizeof(Vertex);
    }
    std::size_t payloadBytes() const noexcept {
        return std::size_t(uniqueVertices)*vertexStride()+(ibo?std::size_t(count)*sizeof(unsigned):0u);
    }
};
using DrawBounds=VisibilityBounds;
inline bool outsideFrustum(const DrawBounds &bounds, const FrustumPlanes &planes) {
    for (const auto &plane : planes) {
        const V3 normal{plane[0], plane[1], plane[2]};
        const V3 absolute{std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
        if (dot(normal, bounds.center) + plane[3] < -dot(absolute, bounds.halfExtent))
            return true;
    }
    return false;
}
struct GpuTexture {
    struct Mip {
        int width, height;
        std::vector<unsigned char> bytes;
        std::shared_ptr<const std::vector<unsigned char>> softwareBlocks{};
        detail::MipBacking backing{};
        std::span<const unsigned char> view() const noexcept {
            return backing.view(softwareBlocks?*softwareBlocks:bytes);
        }
    };
    unsigned object = 0;
    int width = 0, height = 0, uploadedWidth = 0, uploadedHeight = 0;
    bool srgb = true, screenImage = false, averageReady = false, uiAtlas = false;
    std::array<float,4> average{1,1,1,1};
    std::vector<unsigned char> pixels;
    std::vector<Mip> mips;
    unsigned compression=0, lastRequested=0;
    bool softwareBc7=false;
    int residentMip=-1, coarseEdge=32;
    int pendingMip=-1, uploadedRows=0;
    detail::TextureDemand demand;
    std::size_t residentBytes=0;
    detail::MipReveal mipReveal;
    // Bindless snapshot: an independent mip-mapped copy whose parameters never change once its handle exists.
    unsigned bindlessObject=0;
    unsigned long long bindlessHandle=0;
    int bindlessWidth=0, bindlessHeight=0;
    bool bindlessSrgb=true;
};
struct GpuInstance {
    Mat4 model = Mat4::identity(), previous = Mat4::identity();
    Color color;
    // The xyz columns carry the inverse transpose. The w components carry tire
    // contact or a negative surface-mark buffer offset and its surface type.
    std::array<float, 12> normal{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    GpuInstance() = default;
    GpuInstance(const Mat4 &m, const Mat4 &old, Color c, TireContact tire = {}, float oldCompression = 0)
        : model(m), previous(old), color(c) {
        V3 x{m.m[0], m.m[1], m.m[2]}, y{m.m[4], m.m[5], m.m[6]}, z{m.m[8], m.m[9], m.m[10]};
        V3 a = cross(y, z), b = cross(z, x), d = cross(x, y);
        float determinant = dot(x, a);
        if (std::isfinite(determinant) && std::abs(determinant) > std::numeric_limits<float>::min()) {
            a = a / determinant;
            b = b / determinant;
            d = d / determinant;
            normal = {a.x, a.y, a.z, 0, b.x, b.y, b.z, 0, d.x, d.y, d.z, 0};
        }
        normal[3] = tire.radius;
        normal[7] = tire.compression;
        normal[11] = oldCompression;
    }
};
struct UiVertex {
    float x, y;
    Color c;
};
struct TargetBuffer {
    unsigned fbo = 0, texture = 0;
};
struct TileData {
    std::vector<Vertex> vertices;
    std::vector<float> heights;
    int divisions = 8;
};
struct Tile {
    GpuMesh mesh;
    unsigned heightMap = 0;
    int divisions = 8;
};
using TileKey = std::pair<int, int>;
struct PendingTile {
    std::future<TileData> future;
    int divisions = 8;
};

struct Renderer::Impl {
    Context context;
    SceneObserver *observer=nullptr;
    unsigned outputFramebuffer() const { return context.outputFramebuffer ? context.outputFramebuffer() : 0; }
    vl::GL gl;
    Jobs jobs;
    Capabilities caps;
    SettingsReport report;
    Statistics stats;
    std::map<unsigned, GpuMesh> meshes;
    std::vector<std::byte> meshUploadScratch;
    // Cache a bounded
    // set of recently used array bindings, keyed by each mesh's unique VBO.
    struct VertexBinding { unsigned vao{},vbo{}; bool compact{}; };
    std::array<VertexBinding,4096> meshBindings{};
    std::map<unsigned, GpuTexture> textures;
    unsigned nextMesh = 1, nextTexture = 1;
    std::array<MeshId, 3> primitives{};
    ShaderProgram minimalProgram, minimalOpaqueProgram, sceneProgram, virtualSceneProgram, shadowProgram, tessProgram, tessShadowProgram;
    // Bindless materials: the four material maps arrive as 64-bit handles instead of bound texture units.
    ShaderProgram bindlessSceneProgram;
    // Rows: regular meshes, tessellated terrain, scatter. Columns: flat,
    // deformed normals, unlit material. Linked only on an inspection draw.
    ShaderProgram inspectionPrograms[3][3];
    unsigned inspectionProgram(unsigned geometry=0);
    std::array<unsigned, 4> bindlessFallback{};
    std::array<unsigned long long, 4> bindlessFallbackHandle{};
    bool bindlessActive() const {
        return settings().bindlessTextures && caps.bindlessTextures && !customMaterialShader && !compactScene;
    }
    unsigned long long bindlessHandleFor(GpuTexture &);
    void releaseBindless(GpuTexture &);
    bool bindlessEligible(const Material &);
    void initializeBindless();
    void releaseBindlessTable();
    bool compactScene = false;
    ShaderProgram aoProgram, aoBlurProgram, lightingProgram, dofProgram, tonemapProgram, fxaaProgram, uiProgram;
    ShaderProgram previewProgram;
    unsigned previewFramebuffer{},previewDepth{};
    int previewWidth{},previewHeight{};
    ShaderProgram smaaEdgeProgram, smaaWeightProgram, smaaBlendProgram;
    unsigned smaaArea = 0, smaaSearch = 0;
    unsigned instanceBuffer = 0, fullscreenVao = 0, uiVao = 0, uiVbo = 0, shadowSampler = 0;
    std::size_t instanceCapacity = 0, instanceOffset = 0;
    unsigned sceneFbo = 0, sceneColor = 0, sceneNormal = 0, sceneSurface = 0, sceneAlbedo = 0, sceneDirect = 0, sceneDepth = 0, msaaFbo = 0;
    // ReSTIR direct lighting: the sceneFbo writes light-reservoir records to the seventh target and a copy of last
    // frame's records stays readable for reuse. Both exist only while the setting and its prerequisites hold.
    unsigned sceneReservoir = 0;
    TargetBuffer reservoirHistory;
    struct ReservoirLight {
        std::uint64_t id;
        std::array<float,3> position;
        LightType type;
        auto operator<=>(const ReservoirLight&) const = default;
    };
    std::vector<ReservoirLight> reservoirLights;
    unsigned previousReservoirLightCount=0;
    int sceneColorCount() const { return compactScene ? 1 : sceneDirect ? (sceneReservoir ? 7 : 6) : 5; }
    bool restirActive() const {
        return sceneReservoir && reservoirHistory.fbo && !customMaterialShader && !probeCapture;
    }
    bool samplesDirectLights() const {
        return !compactScene && !customMaterialShader && settings().stochasticLighting &&
            stats.maxLightsPerCluster>unsigned(settings().directLightSamples);
    }
    std::array<unsigned, 7> msaaBuffers{};
    unsigned shadowFbo = 0, shadowDepth = 0;
    int shadowSize = 0;
    TargetBuffer aoRaw, aoA, lit, display, edges, weights;
    unsigned transparentColor{};
    int width = 0, height = 0, allocatedSamples = 0;
    int outputWidth = 0, outputHeight = 0;
    bool buffersDirty = true;
    Camera camera;
    Environment environment;
    Mat4 view, projection, vp, invVp, invProjection, cameraInverseView, lightVP;
    std::array<Mat4,4> shadowMatrices{};
    std::array<float,4> shadowSplits{},shadowBlendStarts{};
    int cascadeCount = 0;
    struct SunShadowCaster {
        unsigned mesh, revision, maskTexture, maskObject;
        int maskMip;
        AlphaMode alphaMode;
        float alphaCutoff, alpha, windStrength, waveStrength;
        WaterMotion waterMotion;
        bool windWeightFromAlpha;
        std::array<float,16> model;
        uint64_t damageStamp{};
        float tireRadius{},tireCompression{};
        unsigned lod{};
        bool operator==(const SunShadowCaster &) const = default;
    };
    struct SunShadowFrame {
        std::vector<SunShadowCaster> casters;
        std::array<std::vector<std::size_t>,4> members;
        std::array<float,4> sampleTimes{};
    };
    SunShadowFrame sunShadowFrame, previousSunShadowFrame;
    bool sunShadowsValid = false;
    // Paged sun shadows: each cascade is a clipmap whose origin moves in whole pages (8 x 8 per cascade), so the depth
    // of a page stays valid until a caster that touches it changes or the clipmap scrolls it out.
    struct PagedCascade {
        bool valid = false;
        V3 sun{}, right{}, up{};
        float extent = 0, axis = 0;
        int ix = 0, iy = 0;
    };
    struct PagedCaster {
        std::uint64_t hash;
        DrawBounds bounds;
        bool animated;
    };
    std::array<PagedCascade, 4> pagedCascades{}, pagedNext{};
    std::vector<PagedCaster> pagedCasters, previousPagedCasters;
    unsigned shadowScratch = 0, shadowScratchFbo = 0;
    bool pagedShadowsActive() const;
    static std::uint64_t pagedCasterHash(const SunShadowCaster &, unsigned lodLevel);
    Mat4 pagedCascadeMatrix(int cascade, float end, float casterReach, V3 sun);
    void renderPagedShadows(int previousCascades);
    void allocatePagedShadows();
    void releasePagedShadows();
    Mat4 previousVP = Mat4::identity(), previousView = Mat4::identity();
    struct DrawMotion { Mat4 model; float tireCompression; };
    std::unordered_map<uint64_t, DrawMotion> previousModels;
    struct StringHash {
        using is_transparent = void;
        size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
    };
    struct UniformState {
        int location = -1;
        unsigned type = 0;
        std::array<unsigned char, 16> bytes{};
        std::unique_ptr<std::array<unsigned char, 64>> matrix;
    };
    std::unordered_map<unsigned, std::unordered_map<std::string, UniformState, StringHash, std::equal_to<>>> uniforms;
    UniformState &uniformState(unsigned, std::string_view);
    bool updateUniform(unsigned, std::string_view, unsigned, const void *, size_t, int &);
    int uniform(unsigned program, std::string_view name);
    std::vector<Light> lights;
    bool physicalLighting = false;
    unsigned sceneMotion = 0, transparentFbo = 0;
    // Weighted blended transparency targets; the scene depth is shared read-only.
    unsigned oitAccum = 0, oitReveal = 0, oitFbo = 0;
    ShaderProgram oitSceneProgram, oitCompositeProgram;
    // Spatial upscaling and frame interpolation share one output-resolution set of targets.
    ShaderProgram spatialUpscaleProgram, compactUpscaleProgram, sharpenProgram, interpolateProgram;
    // Software ray-traced sun visibility against ReflectionBox proxies, sampled by the scene shader on unit 18.
    ShaderProgram rtShadowProgram;
    TargetBuffer rtShadowMask;
    void initializeRtShadows();
    void allocateRtShadows();
    void releaseRtShadows();
    bool rtShadowsActive() const;
    void traceRtShadows();
    // World radiance volume: premultiplied radiance and occupancy per voxel, fed from the lit screen each frame.
    ShaderProgram giInjectProgram, giResolveProgram;
    unsigned giAccum = 0, giAccumFbo = 0, giSliceFbo = 0;
    std::array<unsigned, 2> giVolume{};
    unsigned giCurrent = 0;
    V3 giOrigin{};
    float giVoxel = .5f;
    bool giValid = false;
    void initializeWorldGi();
    void allocateWorldGi();
    void releaseWorldGi();
    bool worldGiActive() const;
    void updateWorldGi();
    // Visibility buffer: opaque instance and triangle identifiers, one RGBA32UI texel per scene pixel.
    ShaderProgram visibilityProgram;
    unsigned visibilityTexture = 0, visibilityFbo = 0;
    struct VisibilityDraw {
        unsigned index;
        std::uint64_t objectId;
        GpuInstance instance;
    };
    struct VisibilityBatch {
        unsigned mesh, level;
        std::vector<VisibilityDraw> draws;
    };
    std::vector<VisibilityBatch> visibilityBatches;
    Mat4 visibilityInvVp = Mat4::identity();
    V3 visibilityEye{};
    bool visibilityValid = false;
    void initializeVisibility();
    void allocateVisibility();
    void releaseVisibility();
    bool visibilityActive() const;
    void drawVisibility();
    std::optional<VisibilityHit> pick(int x, int y);
    unsigned lodLevel(const GpuMesh &, const GpuInstance &) const;
    // Glass refraction samples a mipmapped copy of the lit opaque scene (unit 19), refreshed before each glass batch
    // so panes see the panes behind them.
    ShaderProgram refractionCopyProgram;
    TargetBuffer refraction;
    void initializeRefraction();
    void allocateRefraction();
    void releaseRefraction();
    bool refractionActive() const;
    void snapshotRefraction();
    static bool refractsGlass(const Material &m) {
        return m.glassIOR >= 1.f && m.glassThickness > 0.f && m.alphaMode == AlphaMode::Blend;
    }
    // Hair grooms: points with their position along the strand in w, kept one frame for motion vectors.
    struct HairCommand {
        Mat4 model;
        std::uint64_t objectId = 0;
        unsigned strandCount = 0;
        HairStrands strands;
        std::vector<std::array<float, 4>> points;
    };
    struct HairHistory {
        std::vector<std::array<float, 4>> points;
        Mat4 model;
    };
    std::vector<HairCommand> hairCommands;
    std::unordered_map<std::uint64_t, HairHistory> hairHistory;
    ShaderProgram hairProgram;
    std::array<unsigned, 2> hairBuffers{}, hairTextures{};
    void initializeHair();
    void releaseHair();
    bool hairActive() const;
    void drawHair();
    // Screen-space scattering reads its per-pixel strength and radius from the direct-light alpha channel.
    ShaderProgram subsurfaceProgram;
    TargetBuffer subsurfaceTemp;
    bool subsurfaceActive() const {
        return subsurfaceTemp.fbo && sceneDirect && !compactScene && !customMaterialShader &&
               settings().subsurfaceScattering != Quality::Off;
    }
    void initializeSubsurface();
    void allocateSubsurface();
    void releaseSubsurface();
    void subsurfaceBlur();
    // Variance-guided denoiser state: history is double-buffered and indexed like directHistory.
    ShaderProgram atrousTemporalProgram, atrousFilterProgram;
    TargetBuffer atrousIntegrated;
    std::array<TargetBuffer, 2> atrousHistory, atrousMoments;
    std::array<unsigned, 2> atrousTemporalFbo{}, atrousFirstFbo{};
    unsigned multiTarget(std::initializer_list<unsigned> textures);
    void initializeDenoise();
    void allocateDenoise();
    void releaseDenoise();
    void denoiseDirectLight();
    TargetBuffer upscaleSource, upscaleTarget;
    std::array<TargetBuffer, 2> frameHistory;
    unsigned frameSlot = 0, frameCount = 0;
    std::array<float, 2> frameJitterDelta{};
    bool spatialUpscaling() const;
    std::pair<int,int> postDimensions() const;
    void initializeUpscale();
    void allocateUpscale();
    void releaseUpscale();
    void spatialUpscale(unsigned source);
    void captureFrame();
    bool orderIndependent() const {
        return oitFbo && !compactScene && !customMaterialShader && settings().orderIndependentTransparency;
    }
    ShaderProgram skyProgram, fogProgram, motionProgram, reactiveProgram, taaProgram, bloomProgram,
        bloomBlurProgram, exposureProgram, exposureAdaptProgram, upscaleProgram, iblProgram, brdfProgram;
    unsigned iblFbo = 0;
    struct LightStream {
        std::array<unsigned,3> buffers{},textures{};
        std::array<std::size_t,3> capacity{};
        vl::GLsync fence{};
        bool busy{};
    };
    // Triple-buffer camera data. Probe faces use a separate orphaned scratch set.
    std::array<LightStream,4> lightStreams{};
    unsigned lightDataTexture=0,lightGridTexture=0,lightIndexTexture=0;
    struct DamageRange { unsigned first{}; float padding{}; uint64_t stamp{}; };
    unsigned surfaceDamageBuffer{}, surfaceDamageTexture{};
    std::vector<std::array<float,4>> surfaceDamageTexels;
    int tireDecalOffset=-1;
    std::vector<DamageRange> surfaceDamageRanges;
    int lightGridWidth=0,lightGridHeight=0,lightGridSlices=1,lightGridShift=4;
    int maxLightListTexels=65536;
    static constexpr float lightGridNear=1.f,lightGridDepthScale=1.f;
    std::vector<detail::ProjectedLight> lightRects;
    std::vector<std::array<float, 4>> lightUpload;
    std::vector<std::array<unsigned, 2>> lightRanges;
    std::vector<unsigned> lightIndices;
    struct EnvMap {
        unsigned specular = 0, irradiance = 0, brdf = 0, source = 0;
    };
    std::map<unsigned, EnvMap> environments;
    unsigned nextEnvironment = 1;
    std::array<TargetBuffer, 2> temporal, exposure, directHistory;
    unsigned directIndex=0;
    ShaderProgram directDenoiseProgram;
    bool directHistoryValid=false;
    std::array<TargetBuffer, 2> focus;
    ShaderProgram focusProgram;
    unsigned focusIndex = 0;
    bool focusValid = false;
    TargetBuffer luminance;
    TargetBuffer fogTarget, fogScattering, aerialTarget;
    std::array<TargetBuffer,2> postScratch{};
    ShaderProgram speedEffectsProgram;
    TargetBuffer bloomPrefilter, bloomHalo;
    unsigned temporalIndex = 0, frameIndex = 0, exposureIndex = 0;
    bool exposureValid = false;
    bool historyValid = false;
    std::array<float,2> jitter{}, previousJitter{};
    static constexpr unsigned temporalJitterPeriod = 16;
    Camera jitterAnchor;
    unsigned stationaryFrames = 0;
    unsigned lightSamplePhase = 0;
    V3 lastEye{}, lastDirection{0, 0, 1};
    std::array<unsigned, 3> gpuQueries{};
    std::array<bool, 3> queryActive{};
    std::array<std::uint64_t,3> queryFrameIds{};
    unsigned queryIndex = 0;
    double lastGpuMilliseconds = 0;
    std::uint64_t lastGpuTimingFrameId = 0;
    enum class ProfilePass { Reflection, Indirect, Probe, Geometry, Shadow, BaseLighting, Post, Upload, Fog, Transparency, Count };
    struct PassTiming { std::array<unsigned,2> query{}; bool pending=false; };
    std::array<std::array<PassTiming,unsigned(ProfilePass::Count)>,3> passTimings;
    detail::SampleBudget gpuBudget;
    int effectSamples(int count,int minimum) const { return gpuBudget.samples(count,minimum); }
    bool beginProfile(ProfilePass);
    void finishProfile(ProfilePass,bool started);
    void collectProfiles();
    struct LightingHistory { TargetBuffer raw; std::array<TargetBuffer,2> filtered; };
    LightingHistory reflectionHistory, indirectHistory;
    std::array<TargetBuffer,2> lightingGeometry;
    unsigned lightingHistoryIndex=0;
    ShaderProgram lightingGeometryProgram, lightingResolveProgram, lightingAddProgram;
    void initializeStableLighting();
    void releaseStableLighting();
    void allocateLightingHistory();
    void releaseLightingHistory();
    void resolveLighting();
    unsigned rayGeometryBuffer=0, rayGeometryTexture=0;
    unsigned rayGeometryNodes=0;
    void releaseReflectionGeometry();
    ShaderProgram particleProgram, imageProgram;
    unsigned particleVao = 0, particleVbo = 0, noiseVolume = 0;
    std::size_t particleAttributeStart{};
    unsigned contactDepth = 0, contactDepthFbo = 0, particleColorFbo = 0;
    unsigned imageVao = 0, imageVbo = 0;
    std::vector<SampledSprite> particleCommands;
    std::vector<std::pair<float,std::size_t>> particleOrder;
    using ParticleInstance=std::array<float,16>;
    static_assert(sizeof(ParticleInstance)==64);
    std::vector<ParticleInstance> particleInstances;
    struct ImageInstance {
        std::array<float,4> rectangle;
        ImageRegion uv;
        Color tint;
    };
    struct UiImage {
        TextureId texture;
        ImageInstance instance;
        std::size_t vertexOffset;
    };
    std::vector<UiImage> uiImages;
    std::vector<ImageInstance> imageScratch;
    std::optional<Color> uiBackground;
    void initializeCinematic();
    void releaseCinematic();
    void bindParticleAttributes(std::size_t first);
    void prepareParticles();
    void drawParticles(std::size_t first,std::size_t count);
    unsigned drawTransparency(unsigned source);
    std::vector<Draw> commands;
    using BatchKey = std::array<unsigned, 64>;
    struct PreparedDraw {
        const Draw *source;
        const GpuMesh *mesh;
        GpuInstance instance;
        BatchKey key;
        DrawBounds bounds;
        float distanceSquared, sortDepth;
        uint64_t damageStamp;
        unsigned lodLevel;
        bool cameraVisible;
    };
    std::vector<PreparedDraw> prepared;
    std::vector<std::size_t> instanceOrder;
    std::vector<GpuInstance> preparedInstances;
    std::vector<unsigned> preparedInstanceSlots;
    std::array<std::vector<GpuInstance>, 4> lodInstanceScratch;
    unsigned preparedInstanceSerial = 0;
    void uploadPreparedInstances();
    // GPU-driven path: eligible opaque draws become batches whose instances a compute shader culls per pass.
    struct GpuBatch {
        const PreparedDraw *sample;
        const GpuMesh *mesh;
        BatchKey key;
        unsigned first, count;
        DrawBounds bounds;
        unsigned flags{};
        bool cameraVisible{};
    };
    struct GpuItem {
        float centre[4], extent[4];
        unsigned info[4];
    };
    std::vector<GpuBatch> gpuBatches;
    // Large opaque meshes cut into triangle clusters whose bounds a compute shader tests per instance and pass.
    struct MeshletBatch {
        const PreparedDraw *sample;
        const GpuMesh *mesh;
        BatchKey key;
        unsigned first, count;
        unsigned flags;
        uint64_t shadowLight;
        DrawBounds bounds;
        bool cameraVisible{};
    };
    std::vector<MeshletBatch> meshletBatches;
    ShaderProgram meshletCullProgram;
    std::array<unsigned, 2> meshletBuffers{};
    void initializeMeshlets();
    void releaseMeshlets();
    bool buildMeshlets(GpuMesh &);
    void drawMeshlets(const MeshletBatch &, const std::array<std::array<float, 4>, 6> &planes, bool shadow,
                      unsigned restoreProgram);
    std::vector<GpuItem> gpuItems;
    std::vector<GpuInstance> gpuSource;
    std::vector<size_t> cpuOpaqueOrder,cameraCpuOpaqueOrder;
    std::vector<size_t> indirectPassOrder,meshletPassOrder;
    unsigned gpuItemBuffer = 0, gpuSourceBuffer = 0, gpuCommandBuffer = 0;
    ShaderProgram gpuCullProgram;
    // The culled instances occupy one slot range of instanceBuffer; instanceSerial changes whenever it is reallocated.
    std::size_t gpuRegion = 0, gpuRegionTotal = 0;
    unsigned gpuRegionSerial = ~0u, instanceSerial = 0;
    bool gpuDrivenActive() const {
        return gpuItemBuffer && settings().gpuDrivenRendering && caps.computeShaders && caps.shaderStorage &&
               caps.indirectDraw && caps.instanceStreaming;
    }
    void initializeGpuDriven();
    void releaseGpuDriven();
    void prepareGpuDriven();
    void cullOnGpu(const std::array<std::array<float, 4>, 6> &planes, bool shadow, bool depthOnly,
                   unsigned restoreProgram,bool dispatchInstances);
    std::vector<size_t> opaqueOrder,cameraOpaqueOrder,transparentOrder;
    std::vector<GpuInstance> instanceScratch;
    std::vector<unsigned> lodLevelScratch;
    std::vector<UiVertex> ui;
    std::size_t presentedUiVertices{},presentedUiImages{};
    Terrain terrainSpec;
    bool terrainRequested = false, rendered = false;
    unsigned terrainSeed = ~0u, terrainRevision = ~0u;
    Quality terrainQuality = Quality::Off;
    bool terrainHardware = false;
    int terrainTileSize = 32;
    std::map<TileKey, Tile> tiles;
    std::map<TileKey, PendingTile> pending;
    std::string messages;
    std::unique_ptr<detail::ProgramCache> programCache;
    ShaderWarmup warmup;
    bool deferOptionalWarmup;
    std::vector<ShaderProgram*> startupPrograms, deferredPrograms;
    void schedule(ShaderProgram&,bool active,std::string vertex,std::string fragment,
                  const char* control=nullptr,const char* evaluation=nullptr);
    void scheduleCompute(ShaderProgram&,std::string source);
    unsigned linkCompute(const std::string &source);
    explicit Impl(Context, GraphicsSettings, RendererStartup);
    ~Impl();
    const GraphicsSettings &settings() const { return report.effective; }
    bool minimalFrame()const{if(environment.inspectionStage<InspectionStage::Lighting)return true;const auto&s=settings();return !customMaterialShader&&s.textureQuality==TextureQuality::Lowest&&s.antiAliasing==AntiAliasing::Off&&s.shadows==Quality::Off&&s.ambientOcclusion==Quality::Off&&s.depthOfField==Quality::Off&&s.globalIllumination==GlobalIllumination::Off&&s.reflections==Quality::Off&&s.edgeFusion==Quality::Off&&s.terrainTessellation==Quality::Off&&s.bloom==Quality::Off&&!s.autoExposure&&s.localExposure==0&&s.motionBlur==Quality::Off&&s.volumetricFog==Quality::Off&&
        !s.orderIndependentTransparency&&!s.frameInterpolation&&!s.worldRayShadows&&!s.screenSpaceRefraction&&
        !s.visibilityBuffer&&!s.bindlessTextures&&s.subsurfaceScattering==Quality::Off&&!s.stochasticLighting;}
    unsigned surfaceProgram()const{return compactScene?minimalProgram:sceneProgram;}
    ShaderProgram lineProgram;
    unsigned lineVao{},lineVbo{};
    std::vector<LineSegment> lineCommands,uploadedLines;
    struct GuideBounds { V3 low,high; };
    std::vector<GuideBounds> lineBounds;
    float widestGuide{};
    std::size_t lineAttributeStart{};
    void bindLineAttributes(std::size_t first);
    void initializeLines();void releaseLines();void drawLines();
    void initializePreviews();
    unsigned linkProgram(const std::string &vs,const std::string &fs,const char *tcs,const char *tes);
    unsigned program(const std::string &vs, const std::string &fs, const char *tcs = nullptr,
                     const char *tes = nullptr);
    unsigned texture(int w, int h, unsigned internal, unsigned format, unsigned type,
                     const void *data = nullptr);
    TargetBuffer target(unsigned internal = vl::GL_RGBA16F, unsigned format = vl::GL_RGBA, int w = 0,
                        int h = 0);
    void destroy(TargetBuffer &);
    void destroy(GpuMesh &);
    void destroyMeshlets(GpuMesh &);
    void destroy(Tile &);
    GpuMesh upload(std::span<const Vertex>);
    GpuMesh upload(std::span<const Vertex>, std::span<const unsigned>);
    void describeVertexArray(unsigned vao, unsigned vbo, unsigned ibo, std::size_t offset=0, bool compact=false);
    void bindMesh(const GpuMesh &);
    void releaseMeshBuffers(GpuMesh &);
    void upload(GpuTexture &);
    detail::MeshArchive meshArchive;
    detail::MipCache mipCache;
    struct StreamMesh {
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
        detail::MeshArchive::Ref backing{};
        std::size_t bytes() const { return backing.bytes()+vertices.size()*sizeof(Vertex)+indices.size()*sizeof(unsigned); }
        unsigned requestedFrame=0,drawFrame=~0u;
        float distance=0;
        bool requested=false;
        detail::MeshResidency::Ticket residency{};
        // Only used while resident. The archive retains the full source.
        std::size_t residentBytes{};
    };
    std::unordered_map<unsigned,StreamMesh> stagedMeshes;
    detail::MeshResidency residentStreamedMeshes;
    detail::MeshReadAhead meshReadAhead;
    std::vector<unsigned> meshRequests, textureRequests;
    std::vector<std::pair<float,unsigned>> meshRequestPriorities;
    detail::TextureQueues textureRequestQueues;
    unsigned streamingFrame{};
    detail::PreparedTextureCache<std::vector<unsigned char>> preparedTextures;
    std::size_t streamedMeshBytes=0;
    bool bc1=false, bc1Srgb=false;
    struct VirtualPage {
        unsigned source{}, slot{}, requestedAt{}, importance{};
        int mip{}, x{}, y{};
    };
    struct VirtualSource {
        std::array<PreparedMipChain,3> maps;
        unsigned first{}, pageCount{}, tailSlot{}, createdAt{};
        int edge{}, tailMip{};
    };
    struct VirtualFeedback {
        unsigned image{}, buffer{}, frame{};
        vl::GLsync fence{};
    };
    struct VirtualCache {
        unsigned color{}, data{}, table{}, nextSource=1;
        int columns{}, rows{}, recording=-1;
        std::array<VirtualFeedback,3> feedback;
        std::map<unsigned,VirtualSource> sources;
        std::vector<VirtualPage> pages;
        // Zero denotes a free slot and -1 denotes a reserved mip tail. Other values are page-table indices.
        std::vector<int> slots;
        std::vector<unsigned> readback;
        std::array<std::vector<unsigned char>,3> uploadScratch;
    } vt;
    void initVirtualCache();
    void releaseVirtualCache();
    void setVirtualPage(unsigned entry,unsigned slot);
    void uploadVirtualPage(const VirtualSource&,unsigned slot,const VirtualPage* page);
    void streamVirtualTextures();
    void beginVirtualFeedback();
    void endVirtualFeedback();
    void bindVirtualMaterial(unsigned,const Material&);
    void streamResources(bool preloadMeshes=false,bool preloadView=false,bool paced=false);
    void refreshStreamTexture(GpuTexture&);
    void uploadMip(GpuTexture&,int level,std::span<const unsigned char> decoded={});
    void publishMip(GpuTexture&,int level);
    bool uploadMipPart(GpuTexture&,int level,std::size_t budget,std::span<const unsigned char> decoded={});
    int textureMip(const GpuTexture&,int edge) const;
    void allocate();
    void releaseTargets();
    void sampler(unsigned program, const char *name, unsigned tex, int unit);
    void matrix(unsigned program, const char *name, const Mat4 &);
    void scalar(unsigned program, const char *name, float);
    void integer(unsigned program, const char *name, int);
    void vector(unsigned program, const char *name, V3);
    void common(unsigned program, const Mat4 &matrix);
    void material(unsigned program, const Material &);
    void mesh(const GpuMesh &, std::span<const GpuInstance>, bool patches = false,
              std::span<const unsigned> selectedLods = {});
    void drawInstances(const GpuMesh &, std::span<const GpuInstance>, bool patches,
                       std::optional<unsigned> preloaded = std::nullopt);
    void fullscreen(unsigned program, unsigned fbo,int targetWidth=0,int targetHeight=0);
    void drawCommands(unsigned program, const Mat4 &matrix, bool shadow, bool transparent = false,
                      bool depthOnly = false,std::span<const std::size_t> subset={});
    struct PlanarView {
        float plane{};
        Camera camera;
        Mat4 view,projection,viewProjection,skyViewProjection;
        bool reuse{};
    };
    void prepareCommands(const std::optional<PlanarView>&);
    Mat4 model(const Transform &) const;
    void initializeAdvanced();
    void releaseAdvanced();
    void allocateAdvanced();
    void uploadLights();
    void bindAdvanced(unsigned program);
    void bindSky(unsigned program);
    unsigned shutterBlur(unsigned source,float exposureFraction,const TargetBuffer& output);
    unsigned lensBlur(unsigned current,float farDistance,const TargetBuffer& output);
    void mapDisplay(unsigned current,unsigned bloom,bool direct,bool inlineLens);
    void drawOpaqueScene(float farDistance);
    unsigned lightOpaqueScene();
    void postProcessScene(unsigned source,float farDistance);
    unsigned applyAtmosphere(unsigned source);
    bool hasVolumeFog() const;
    void bindLayerFog(unsigned program);
    void measureExposure(unsigned source);
    unsigned drawBloom(unsigned source);
    unsigned applySpeedEffects(unsigned source,unsigned sharpScene,const TargetBuffer& output);
    struct ProbeCache {
        ReflectionProbe spec;
        unsigned raw=0, specular=0, irradiance=0, pendingSpecular=0,pendingIrradiance=0,fbo=0, depth=0;
        unsigned environment=0, lastFrame=0, lastRequested=0, firstPublish=0, nextFace=0, filterTask=0;
        float sun=0, storm=0, imageWeight=1, imageRotation=0;
        V3 sunDirection{};
        bool ready=false, refreshing=false;
    };
    std::map<uint64_t,ProbeCache> probeCache;
    std::array<std::optional<ReflectionProbe>,2> requestedProbes;
    std::array<ProbeCache*,2> activeProbes{};
    struct ProbeChange { bool content,lighting; };
    ProbeChange probeChange(const ProbeCache&,const ReflectionProbe&,V3 sunDirection) const;
    std::array<std::optional<V3>,2> probeCapturePositions() const;
    void releaseProbe(ProbeCache&);
    bool probeCapture=false, planarCapture=false, contactDepthValid=false;
    struct PlanarReflection {
        TargetBuffer target;
        unsigned depth=0, frame=0;
        int width=0, height=0;
        float plane=0;
        Camera camera;
        Mat4 projection;
        bool ready=false, visible=false;
    } planar;
    ShaderProgram probeSkyProgram, probeFilterProgram, fogCompositeProgram, aerialProgram, distanceHazeProgram;
    std::vector<FogVolume> fogVolumes;
    void initializeLighting();
    void releaseLighting();
    void updateProbe();
    std::optional<PlanarView> planarView(float farDistance) const;
    void updatePlanarReflection(const std::optional<PlanarView>&);
    void bindProbe(unsigned);
    void drawShadows();
    struct LocalShadow {
        uint64_t id=0, sceneStamp=0;
        unsigned revision=0,lastFrame=0,firstReadyFrame=0;
        int light=-1;
        Light spec{};
        Mat4 matrix=Mat4::identity();
        bool ready=false;
    };
    std::array<LocalShadow,4> localShadows{};
    uint64_t localShadowDrawLight=0;
    void updateLocalShadows();
    float localShadowWeight(unsigned slot) const;
    void bindLocalShadows(unsigned);
    struct ScatterCache{unsigned height=0,revision=~0u;V3 center{},extent{};std::vector<float> samples;};
    std::map<uint64_t,ScatterCache> scatterCache;
    std::vector<ProceduralScatter> scatterCommands;
    ShaderProgram scatterProgram, scatterMinimalProgram, scatterShadowProgram;
    void drawScatter(bool shadow,bool depthOnly=false);
    unsigned temporalResolve(unsigned source);
    void presentTemporal(unsigned source);
    void bind(unsigned program, const char *name, unsigned texture, int unit, unsigned target);
    void streamTerrain();
    void drawTerrain(bool shadow, bool depthOnly = false);
    void projectionTerms(unsigned program, bool xy = true);
    void uploadLensFlares(unsigned program);
    bool adaptiveCameraDepth = false, depthPrepassed = false, countDraws = true, customMaterialShader = false;
    void pipeline();
    void drawUi(bool repaint=false);
    void initializeSmaa();
    unsigned antialias(unsigned texture);
};
} // namespace rf::gfx
