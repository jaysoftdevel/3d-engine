#pragma once
#include "runtime.hpp"
namespace jsd {
struct Image {
    int width = 0, height = 0, channels = 4;
    std::vector<unsigned char> rgba;
};
struct HdrImage {
    int width = 0, height = 0;
    std::vector<float> rgb;
};
Image loadImage(const std::filesystem::path &);
Image decodeImage(std::span<const unsigned char>);
HdrImage loadHdr(const std::filesystem::path &);
struct SkinWeight {
    std::array<unsigned, 4> joints{};
    std::array<float, 4> weights{1, 0, 0, 0};
};
struct AssetMaterial {
    gfx::Material material;
    int albedo = -1, normal = -1, orm = -1, emissive = -1;
    std::string name;
};
struct MeshAsset {
    std::vector<gfx::Vertex> vertices;
    std::vector<SkinWeight> weights;
    int material = -1;
    std::vector<unsigned> indices;
};
struct AssetNode {
    int parent = -1, skin = -1;
    std::vector<int> meshes;
    V3 translation{}, scale{1, 1, 1};
    Quat rotation{};
    Mat4 local = Mat4::identity();
    bool matrixTransform = false;
    std::string name;
};
struct AssetSkin {
    std::vector<int> joints;
    std::vector<Mat4> inverseBind;
};
enum class TrackProperty { Translation, Rotation, Scale };
enum class Interpolation { Linear, Step, Cubic };
struct AnimationTrack {
    int node = -1;
    TrackProperty property;
    Interpolation interpolation;
    std::vector<float> times;
    std::vector<std::array<float, 4>> values;
};
struct AnimationClip {
    std::string name;
    float duration = 0;
    std::vector<AnimationTrack> tracks;
};
// One entry per active node, including shared definitions. Local -Z is forward.
struct AssetLight {
    size_t node{};
    gfx::Light light;
    std::string name, extras;
};
struct SceneAsset {
    std::vector<MeshAsset> meshes;
    std::vector<Image> images;
    std::vector<AssetMaterial> materials;
    std::vector<AssetNode> nodes;
    std::vector<AssetSkin> skins;
    std::vector<AnimationClip> animations;
    std::vector<AssetLight> lights;
};
SceneAsset loadGltf(const std::filesystem::path &, const std::filesystem::path &allowedRoot = {});
enum class MeshStorage { Expanded, Indexed };
enum class GltfBudget { Standard, LargeIndexedGlb };
SceneAsset loadGltf(const std::filesystem::path &, const std::filesystem::path &allowedRoot, MeshStorage, GltfBudget);
SceneAsset loadGltf(const std::filesystem::path &, const std::filesystem::path &allowedRoot, MeshStorage);
std::vector<Mat4> sampleAnimation(const SceneAsset &, int clip, float seconds, bool loop = true);
std::vector<gfx::Vertex> skinMesh(const MeshAsset &, std::span<const Mat4> palette);

struct RigidModelPart {
    std::string nodeName, materialName;
    gfx::MeshId mesh;
    gfx::Material material;
    Mat4 transform;
    // Subsequent upload batches of the same original primitive are
    // contiguous and share its transform, material and motion history.
    bool continuation = false;
};
enum class RigidTextureStorage { Rgba, Compressed };

// Uploads a rigid glTF scene once. Callers may pose named parts and submit the
// same GPU geometry for any number of instances. Keep the renderer alive.
class GpuRigidModel {
    gfx::Renderer &renderer;
    std::vector<gfx::MeshId> meshes;
    std::vector<gfx::TextureId> textures;
    std::vector<RigidModelPart> parts_;
    std::vector<gfx::Light> lights_;
    void release();

  public:
    GpuRigidModel(gfx::Renderer &, const std::filesystem::path &, const std::filesystem::path &allowedRoot = {});
    // Defer primitives used exclusively by nodes with this prefix. Request these
    // meshes before submission and keep a complete resident detail level available.
    GpuRigidModel(gfx::Renderer &, const std::filesystem::path &, const std::filesystem::path &allowedRoot,
                  std::string_view deferredNodePrefix);
    // Upload a rigid scene after the caller has made any asset-specific edits.
    GpuRigidModel(gfx::Renderer &, SceneAsset, std::string_view deferredNodePrefix = {},
                  RigidTextureStorage = RigidTextureStorage::Rgba);
    ~GpuRigidModel();
    GpuRigidModel(const GpuRigidModel &) = delete;
    GpuRigidModel &operator=(const GpuRigidModel &) = delete;
    std::span<const gfx::Light> lights() const { return lights_; }
    void drawLights(const Mat4& root=Mat4::identity(), uint64_t idBase=0) const;
    std::span<const RigidModelPart> parts() const { return parts_; }
    void requestTextures(int edgePixels,float distanceMetres);
};

class GpuScene {
    SceneAsset asset;
    std::vector<gfx::MeshId> meshes;
    std::vector<gfx::TextureId> textures;
    std::vector<gfx::Material> materials;
    gfx::Renderer *renderer = nullptr;
    struct Record {
        int node, mesh;
        gfx::MeshId gpu;
    };
    std::vector<Record> records;

  public:
    GpuScene(gfx::Renderer &, SceneAsset);
    ~GpuScene();
    GpuScene(const GpuScene &) = delete;
    GpuScene &operator=(const GpuScene &) = delete;
    void draw(float seconds = 0, int animation = -1, const Mat4 &root = Mat4::identity(),
              uint64_t idBase = 10000);
    const SceneAsset &source() const { return asset; }
};
} // namespace jsd
