#pragma once
#include "frontier/jobs.hpp"
#include "frontier/renderer.hpp"
#include "gl.hpp"
#include "shader_cache.hpp"
#include "frontier/detail/sample_budget.hpp"
#include <future>
#include <limits>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>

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
struct GpuMesh {
    unsigned vao = 0, vbo = 0, ibo = 0;
    int count = 0;
    unsigned uniqueVertices = 0;
    unsigned revision = 0;
    V3 center, halfExtent;
    float radius = 0, maxAbsV = 0;
    std::vector<GpuMesh> lods;
    float lodError = 0, lodPixelError = 1.5f;
};
struct DrawBounds {
    V3 center, halfExtent;

    float distanceSquared(V3 point) const {
        const V3 offset=point-center;
        const V3 excess{std::max(0.f,std::abs(offset.x)-halfExtent.x),
                        std::max(0.f,std::abs(offset.y)-halfExtent.y),
                        std::max(0.f,std::abs(offset.z)-halfExtent.z)};
        return dot(excess,excess);
    }
};
struct GpuTexture {
    struct Mip {
        int width, height;
        std::vector<unsigned char> bytes;
    };
    unsigned object = 0;
    int width = 0, height = 0, uploadedWidth = 0, uploadedHeight = 0;
    bool srgb = true, screenImage = false, averageReady = false;
    std::array<float,4> average{1,1,1,1};
    std::vector<unsigned char> pixels;
    std::vector<Mip> mips;
    unsigned compression=0, lastRequested=0;
    int residentMip=-1, requestedMip=-1, coarseEdge=32;
    int pendingMip=-1, uploadedRows=0;
    float requestDistance=0;
    std::size_t residentBytes=0;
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
    std::map<unsigned, GpuTexture> textures;
    unsigned nextMesh = 1, nextTexture = 1;
    std::array<MeshId, 3> primitives{};
    ShaderProgram minimalProgram, sceneProgram, virtualSceneProgram, shadowProgram, tessProgram, tessShadowProgram;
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
    std::array<unsigned, 7> msaaBuffers{};
    unsigned shadowFbo = 0, shadowDepth = 0;
    int shadowSize = 0;
    TargetBuffer aoRaw, aoA, aoB, lit, dof, display, edges, weights;
    int width = 0, height = 0, allocatedSamples = 0;
    int outputWidth = 0, outputHeight = 0;
    bool buffersDirty = true;
    Camera camera;
    Environment environment;
    Mat4 view, projection, vp, invProjection, lightVP;
    std::array<Mat4,4> shadowMatrices{};
    std::array<float,4> shadowSplits{},shadowBlendStarts{};
    int cascadeCount = 0;
    struct SunShadowCaster {
        unsigned mesh, revision, maskTexture, maskObject;
        int maskMip;
        AlphaMode alphaMode;
        float alphaCutoff, alpha, windStrength, waveStrength;
        WaterMotion waterMotion;
        std::array<float,16> model;
        uint64_t damageStamp{};
        bool operator==(const SunShadowCaster &) const = default;
    };
    std::vector<SunShadowCaster> sunShadowCasters, previousSunShadowCasters;
    // View-distance culling and mesh LODs also depend on these inputs.
    std::array<float,7> previousSunShadowView{};
    bool sunShadowsValid = false;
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
    ShaderProgram skyProgram, fogProgram, motionProgram, reactiveProgram, taaProgram, bloomProgram,
        bloomBlurProgram, exposureProgram, exposureAdaptProgram, upscaleProgram, iblProgram, brdfProgram;
    unsigned iblFbo = 0;
    unsigned lightDataBuffer = 0, lightGridBuffer = 0, lightIndexBuffer = 0, lightDataTexture = 0,
             lightGridTexture = 0, lightIndexTexture = 0;
    struct DamageRange { unsigned first{}; float padding{}; uint64_t stamp{}; };
    unsigned surfaceDamageBuffer{}, surfaceDamageTexture{};
    std::vector<std::array<float,4>> surfaceDamageTexels;
    std::vector<DamageRange> surfaceDamageRanges;
    int lightGridWidth = 0;
    struct LightRect {
        unsigned light;
        int x0, y0, x1, y1;
    };
    std::vector<LightRect> lightRects;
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
    TargetBuffer fogTarget, fogScattering, aerialTarget, motionTarget;
    std::vector<TargetBuffer> bloomPyramid, bloomScratch;
    unsigned temporalIndex = 0, frameIndex = 0, exposureIndex = 0;
    bool historyValid = false;
    std::array<float,2> jitter{}, previousJitter{};
    V3 lastEye{}, lastDirection{0, 0, 1};
    std::array<unsigned, 3> gpuQueries{};
    std::array<bool, 3> queryActive{};
    unsigned queryIndex = 0;
    double lastGpuMilliseconds = 0;
    enum class ProfilePass { Reflection, Indirect, Probe, Geometry, Shadow, BaseLighting, Post, Count };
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
    unsigned particleDepth = 0, particleDepthFbo = 0;
    unsigned imageVao = 0, imageVbo = 0;
    std::vector<ParticleSprite> particleCommands;
    struct ImageInstance {
        std::array<float,4> rectangle;
        ImageRegion uv;
        Color tint;
    };
    struct UiImage { TextureId texture; ImageInstance instance; };
    std::vector<UiImage> uiImages;
    std::vector<ImageInstance> imageScratch;
    std::optional<Color> uiBackground;
    void initializeCinematic();
    void releaseCinematic();
    void drawParticles();
    void drawImages();
    std::vector<Draw> commands;
    using BatchKey = std::array<unsigned, 45>;
    struct PreparedDraw {
        const Draw *source;
        const GpuMesh *mesh;
        GpuInstance instance;
        BatchKey key;
        DrawBounds bounds;
        float distanceSquared, sortDepth;
        uint64_t damageStamp;
    };
    std::vector<PreparedDraw> prepared;
    std::vector<size_t> opaqueOrder, transparentOrder;
    std::vector<GpuInstance> instanceScratch;
    std::vector<UiVertex> ui;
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
    std::vector<ShaderProgram*> startupPrograms;
    void schedule(ShaderProgram&,bool active,std::string vertex,std::string fragment,
                  const char* control=nullptr,const char* evaluation=nullptr);
    explicit Impl(Context, GraphicsSettings, RendererStartup);
    ~Impl();
    const GraphicsSettings &settings() const { return report.effective; }
    bool minimalFrame()const{const auto&s=settings();return !customMaterialShader&&s.textureQuality==TextureQuality::Lowest&&s.antiAliasing==AntiAliasing::Off&&s.shadows==Quality::Off&&s.ambientOcclusion==Quality::Off&&s.depthOfField==Quality::Off&&s.globalIllumination==GlobalIllumination::Off&&s.reflections==Quality::Off&&s.edgeFusion==Quality::Off&&s.terrainTessellation==Quality::Off&&s.bloom==Quality::Off&&!s.autoExposure&&s.localExposure==0&&s.motionBlur==Quality::Off&&s.volumetricFog==Quality::Off;}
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
    void destroy(Tile &);
    GpuMesh upload(std::span<const Vertex>);
    void upload(GpuTexture &);
    struct StreamMesh {
        std::vector<Vertex> vertices;
        unsigned requestedFrame=0;
        float distance=0;
        bool requested=false;
    };
    std::unordered_map<unsigned,StreamMesh> stagedMeshes;
    std::vector<unsigned> meshRequests, textureRequests;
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
    void streamResources();
    void refreshStreamTexture(GpuTexture&);
    void uploadMip(GpuTexture&,int level);
    void publishMip(GpuTexture&,int level);
    bool uploadMipPart(GpuTexture&,int level,std::size_t budget);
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
    void mesh(const GpuMesh &, std::span<const GpuInstance>, bool patches = false);
    void drawInstances(const GpuMesh &, std::span<const GpuInstance>, bool patches);
    void fullscreen(unsigned program, unsigned fbo,int targetWidth=0,int targetHeight=0);
    void drawCommands(unsigned program, const Mat4 &matrix, bool shadow, bool transparent = false,
                      bool depthOnly = false);
    void prepareCommands();
    bool visible(const GpuMesh &, const Transform &, const Mat4 &, const Mat4 *model = nullptr) const;
    Mat4 model(const Transform &) const;
    void initializeAdvanced();
    void releaseAdvanced();
    void allocateAdvanced();
    void uploadLights();
    void bindAdvanced(unsigned program);
    void bindSky(unsigned program);
    unsigned postAdvanced(unsigned source);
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
    void releaseProbe(ProbeCache&);
    bool probeCapture=false, contactDepthValid=false;
    ShaderProgram probeSkyProgram, probeFilterProgram, fogCompositeProgram, aerialProgram;
    std::vector<FogVolume> fogVolumes;
    void initializeLighting();
    void releaseLighting();
    void updateProbe();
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
    void bindLocalShadows(unsigned);
    struct ScatterCache{unsigned height=0,revision=~0u;V3 center{},extent{};std::vector<float> samples;};
    std::map<uint64_t,ScatterCache> scatterCache;
    std::vector<ProceduralScatter> scatterCommands;
    ShaderProgram scatterProgram, scatterMinimalProgram, scatterShadowProgram;
    void drawScatter(bool shadow,bool depthOnly=false);
    void temporalResolve(unsigned source);
    void bind(unsigned program, const char *name, unsigned texture, int unit, unsigned target);
    void streamTerrain();
    void drawTerrain(bool shadow, bool depthOnly = false);
    void projectionTerms(unsigned program, bool xy = true);
    bool depthPrepassed = false, countDraws = true, customMaterialShader = false;
    void pipeline();
    void drawUi();
    void initializeSmaa();
    unsigned antialias(unsigned texture);
};
} // namespace rf::gfx
