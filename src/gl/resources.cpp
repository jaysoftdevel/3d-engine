#include "../internal.hpp"
#include "../texture_filter.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace rf::gfx {

using namespace vl;

void Renderer::Impl::describeVertexArray(unsigned vao, unsigned vbo, unsigned ibo, std::size_t vertexOffset, bool compact) {
    using Packed=detail::CompactVertex;
    constexpr GLuint vertexBinding=0, instanceBinding=1;
    gl.VertexArrayVertexBuffer(vao,vertexBinding,vbo,GLintptr(vertexOffset),GLsizei(compact?sizeof(Packed):sizeof(Vertex)));
    gl.VertexArrayVertexBuffer(vao,instanceBinding,instanceBuffer,0,GLsizei(sizeof(GpuInstance)));
    gl.VertexArrayBindingDivisor(vao,instanceBinding,1);
    gl.VertexArrayElementBuffer(vao,ibo);

    const auto attribute=[&](GLuint index, GLint width, std::size_t offset, GLuint binding) {
        gl.VertexArrayAttribFormat(vao,index,width,GL_FLOAT,0,GLuint(offset));
        gl.VertexArrayAttribBinding(vao,index,binding);
        gl.EnableVertexArrayAttrib(vao,index);
    };
    attribute(0,3,offsetof(Vertex,p),vertexBinding);
    if (compact) {
        constexpr GLenum signedShort=0x1402, unsignedShort=0x1403;
        gl.VertexArrayAttribFormat(vao,1,3,signedShort,1,offsetof(Packed,nx));
        gl.VertexArrayAttribFormat(vao,2,4,unsignedShort,1,offsetof(Packed,r));
        for (GLuint i:{1u,2u}) {
            gl.VertexArrayAttribBinding(vao,i,vertexBinding);
            gl.EnableVertexArrayAttrib(vao,i);
        }
        attribute(3,2,offsetof(Packed,u),vertexBinding);
    } else {
        attribute(1,3,offsetof(Vertex,n),vertexBinding);
        attribute(2,4,offsetof(Vertex,c),vertexBinding);
        attribute(3,2,offsetof(Vertex,u),vertexBinding);
    }
    constexpr std::size_t columnBytes=4u*sizeof(float);
    for (GLuint col=0;col<4;++col) {
        attribute(4u+col,4,offsetof(GpuInstance,model)+col*columnBytes,instanceBinding);
        attribute(8u+col,4,offsetof(GpuInstance,previous)+col*columnBytes,instanceBinding);
    }
    attribute(12,4,offsetof(GpuInstance,color),instanceBinding);
    for (GLuint col=0;col<3;++col)
        attribute(13u+col,4,offsetof(GpuInstance,normal)+col*columnBytes,instanceBinding);
}
void Renderer::Impl::bindMesh(const GpuMesh &m) {
    auto& binding=meshBindings[m.vbo%meshBindings.size()];
    if (!binding.vao) {
        gl.CreateVertexArrays(1,&binding.vao);
    }
    if (!binding.vbo || binding.compact!=m.compactVertices) {
        describeVertexArray(binding.vao,m.vbo,m.ibo,m.vertexOffset(),m.compactVertices);
        binding.compact=m.compactVertices;
    } else if (binding.vbo!=m.vbo) {
        // A collision only replaces the two storage bindings. The common
        // vertex format and the shared instance binding remain intact.
        gl.VertexArrayVertexBuffer(binding.vao,0,m.vbo,GLintptr(m.vertexOffset()),GLsizei(m.vertexStride()));
        gl.VertexArrayElementBuffer(binding.vao,m.ibo);
    }
    binding.vbo=m.vbo;
    gl.BindVertexArray(binding.vao);
}
void Renderer::Impl::releaseMeshBuffers(GpuMesh &m) {
    auto& binding=meshBindings[m.vbo%meshBindings.size()];
    if (m.vbo && binding.vbo==m.vbo) {
        // Drop the VAO's references before GL can recycle the buffer name.
        gl.DeleteVertexArrays(1,&binding.vao);
        binding={};
    }
    if (m.ibo && m.ibo!=m.vbo) gl.DeleteBuffers(1,&m.ibo);
    if (m.vbo) gl.DeleteBuffers(1,&m.vbo);
    m.vbo=m.ibo=0;
    m.compactVertices=false;
}
IndexedTriangles packGlTriangles(std::span<const Vertex> v) {
    // Exact vertex identity keeps normal, colour and UV seams. A flat table
    // stores only indices so staging does not allocate a node per vertex.
    if (v.empty()) return {};
    using Key=std::array<unsigned,12>;
    static_assert(sizeof(Vertex)==sizeof(Key));
    IndexedTriangles result;
    result.vertices.reserve(v.size());
    result.indices.reserve(v.size());
    std::vector<unsigned> slots(std::bit_ceil(2u*v.size()),~0u);
    const auto mask=slots.size()-1u;
    for (const auto& vertex:v) {
        const auto key=std::bit_cast<Key>(vertex);
        std::uint64_t hash=1469598103934665603ull;
        for (auto value:key) hash=(hash^value)*1099511628211ull;
        auto slot=std::size_t(hash^(hash>>32u))&mask;
        while (slots[slot]!=~0u && std::bit_cast<Key>(result.vertices[slots[slot]])!=key)
            slot=(slot+1u)&mask;
        if (slots[slot]==~0u) {
            slots[slot]=unsigned(result.vertices.size());
            result.vertices.push_back(vertex);
        }
        result.indices.push_back(slots[slot]);
    }
    if (result.vertices.size()*sizeof(Vertex)+result.indices.size()*sizeof(unsigned)>=v.size_bytes())
        return {};
    return result;
}

GpuMesh Renderer::Impl::upload(std::span<const Vertex> v) {
    const auto packed=packGlTriangles(v);
    return packed.indices.empty()?upload(v,{}):upload(packed.vertices,packed.indices);
}

GpuMesh Renderer::Impl::upload(std::span<const Vertex> v, std::span<const unsigned> indices) {
    if (v.empty()) return {};
    GpuMesh m;
    m.count=GLsizei(indices.empty()?v.size():indices.size());
    m.uniqueVertices=unsigned(v.size());
    using Packed=detail::CompactVertex;
    // Unbounded HDR data and custom formats stay in the original layout.
    m.compactVertices=settings().textureQuality==TextureQuality::Lowest && !customMaterialShader &&
        std::ranges::all_of(v,Packed::fits);
    const auto bytes=v.size()*m.vertexStride()+indices.size_bytes();
    if (m.compactVertices || (!indices.empty() && bytes<=(128u<<10))) {
        // Both direct and indirect draws read uint32 indices at offset zero.
        // One immutable store per batch avoids a second allocation on the
        // streaming path. Reuse bounded staging memory across frames.
        static_assert(alignof(Packed)<=alignof(unsigned));
        std::vector<std::byte> large;
        auto& packed=bytes<=(3u<<20)?meshUploadScratch:large;
        packed.resize(bytes);
        if (!indices.empty()) std::memcpy(packed.data(),indices.data(),indices.size_bytes());
        auto* vertices=packed.data()+indices.size_bytes();
        if (m.compactVertices) {
            for (const auto& x:v) {
                const auto data=Packed::pack(x);
                std::memcpy(vertices,&data,sizeof(data));
                vertices+=sizeof(data);
            }
        } else std::memcpy(vertices,v.data(),v.size_bytes());
        gl.CreateBuffers(1,&m.vbo);
        gl.NamedBufferStorage(m.vbo,GLsizeiptr(bytes),packed.data(),0);
        if (!indices.empty()) m.ibo=m.vbo;
    } else {
        gl.CreateBuffers(1,&m.vbo);
        gl.NamedBufferStorage(m.vbo,GLsizeiptr(v.size_bytes()),v.data(),0);
        if (!indices.empty()) {
            gl.CreateBuffers(1,&m.ibo);
            gl.NamedBufferStorage(m.ibo,GLsizeiptr(indices.size_bytes()),indices.data(),0);
        }
    }
    V3 lo = v[0].p, hi = lo;
    for (auto &p : v) {
        lo = {std::min(lo.x, p.p.x), std::min(lo.y, p.p.y), std::min(lo.z, p.p.z)};
        hi = {std::max(hi.x, p.p.x), std::max(hi.y, p.p.y), std::max(hi.z, p.p.z)};
    }
    m.center = (lo + hi) * .5f;
    m.halfExtent = (hi - lo) * .5f;
    for (auto &p : v) {
        m.radius = std::max(m.radius, distance(p.p, m.center));
        m.maxAbsV = std::max(m.maxAbsV, std::abs(p.v));
    }
    return m;
}
void Renderer::Impl::destroyMeshlets(GpuMesh &m) {
    if (m.meshletVao)
        gl.DeleteVertexArrays(1, &m.meshletVao);
    if (m.meshletBuffer)
        gl.DeleteBuffers(1, &m.meshletBuffer);
    if (m.meshletIbo)
        gl.DeleteBuffers(1, &m.meshletIbo);
    m.meshletVao=m.meshletIbo=m.meshletBuffer=m.meshletCount=0;
}
void Renderer::Impl::destroy(GpuMesh &m) {
    for(auto &lod:m.lods)destroy(lod);
    destroyMeshlets(m);
    releaseMeshBuffers(m);
    m = {};
}
void Renderer::Impl::destroy(Tile &t) {
    destroy(t.mesh);
    if (t.heightMap)
        gl.DeleteTextures(1, &t.heightMap);
    t = {};
}
unsigned Renderer::Impl::texture(int w, int h, unsigned internal, unsigned format, unsigned type,
                                 const void *data) {
    unsigned tex = 0;
    gl.GenTextures(1, &tex);
    gl.BindTexture(GL_TEXTURE_2D, tex);
    gl.TexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, data);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}
void Renderer::Impl::upload(GpuTexture &t) {
    if (!t.mips.empty()) {
        refreshStreamTexture(t);
        return;
    }
    if (t.screenImage && t.object && t.pixels.empty()) return; // GPU-rendered UI atlas.
    int cap =
        std::min(caps.maxTextureSize, t.screenImage?std::max(2048,textureEdgeLimit(settings().textureQuality)):textureEdgeLimit(settings().textureQuality));
    float scale = std::min(1.f, float(cap) / std::max(t.width, t.height));
    int w = std::max(1, int(t.width * scale)), h = std::max(1, int(t.height * scale));
    if(settings().textureQuality==TextureQuality::Lowest&&!t.averageReady&&t.width<=64&&t.height<=64){std::array<double,4>sum{};for(size_t n=0;n<size_t(t.width)*t.height;n++)for(int c=0;c<4;c++)sum[c]+=t.pixels[n*4+c];for(int c=0;c<4;c++)t.average[c]=float(sum[c]/(double(t.width)*t.height*255));t.averageReady=true;}
    if (t.object && t.uploadedWidth == w && t.uploadedHeight == h) {
        gl.BindTexture(GL_TEXTURE_2D, t.object);
        if (caps.anisotropicFiltering)
            gl.TexParameterf(GL_TEXTURE_2D, 0x84FE, settings().anisotropy);
        return;
    }
    std::vector<unsigned char> resized;
    const unsigned char *pixels = t.pixels.data();
    if (w != t.width || h != t.height) {
        resized=detail::resizeRgba(t.pixels,t.width,t.height,w,h,t.srgb);
        pixels=resized.data();
    }
    if(settings().textureQuality==TextureQuality::Lowest&&!t.averageReady){std::array<double,4>sum{};for(size_t n=0;n<size_t(w)*h;n++)for(int c=0;c<4;c++)sum[c]+=pixels[n*4+c];for(int c=0;c<4;c++)t.average[c]=float(sum[c]/(double(w)*h*255));t.averageReady=true;}
    if (!t.object)
        gl.GenTextures(1, &t.object);
    gl.BindTexture(GL_TEXTURE_2D, t.object);
    gl.TexImage2D(GL_TEXTURE_2D, 0, t.srgb ? 0x8C43 : GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                  pixels);
    gl.GenerateMipmap(GL_TEXTURE_2D);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2703);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x2901);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x2901);
    if (caps.anisotropicFiltering)
        gl.TexParameterf(GL_TEXTURE_2D, 0x84FE, settings().anisotropy);
    t.uploadedWidth = w;
    t.uploadedHeight = h;
}

namespace {
void validateMeshVertices(std::span<const Vertex> v) {
    for (auto &p : v)
        for (float f : {p.p.x, p.p.y, p.p.z, p.n.x, p.n.y, p.n.z, p.c.r, p.c.g, p.c.b, p.c.a, p.u, p.v})
            if (!std::isfinite(f))
                throw std::invalid_argument("Mesh contains nonfinite vertices");
    for (auto &p : v)
        if (dot(p.n, p.n) < 1e-12f)
            throw std::invalid_argument("Mesh contains a zero-length normal");
}
}

void validateMesh(std::span<const Vertex> v) {
    if (v.empty() || v.size()%3 || v.size()>3000000)
        throw std::invalid_argument("Mesh must contain a bounded triangle list");
    validateMeshVertices(v);
}
MeshId Renderer::createMesh(std::span<const Vertex> v) {
    validateMesh(v);
    unsigned id = impl->nextMesh++;
    impl->meshes.emplace(id, impl->upload(v));
    if(impl->observer)impl->observer->meshCreated({id},v);
    return {id};
}
void validateIndexedMesh(std::span<const Vertex> vertices,std::span<const unsigned> triangles) {
    if (vertices.empty() || vertices.size()>1000000 || triangles.empty() ||
        triangles.size()%3 || triangles.size()>3000000 ||
        std::any_of(triangles.begin(),triangles.end(),[&](unsigned index){return index>=vertices.size();}))
        throw std::invalid_argument("Mesh must contain bounded triangle indices");
    validateMeshVertices(vertices);
}
void observeIndexedMesh(SceneObserver& observer,MeshId id,std::span<const Vertex> vertices,
                        std::span<const unsigned> triangles) {
    std::vector<Vertex> expanded;
    expanded.reserve(triangles.size());
    for (auto index:triangles) expanded.push_back(vertices[index]);
    observer.meshCreated(id,expanded);
}
MeshId Renderer::createIndexedMesh(std::span<const Vertex> vertices, std::span<const unsigned> triangles) {
    validateIndexedMesh(vertices,triangles);
    const MeshId id{impl->nextMesh++};
    impl->meshes.emplace(id.value,impl->upload(vertices,triangles));
    if (impl->observer) observeIndexedMesh(*impl->observer,id,vertices,triangles);
    return id;
}
void Renderer::observe(SceneObserver *observer){impl->observer=observer;if(observer){observer->meshCreated(impl->primitives[0],makeBox());observer->meshCreated(impl->primitives[1],makeRock());observer->meshCreated(impl->primitives[2],makeCylinder());}}
void Renderer::destroyMesh(MeshId id) {
    for (auto primitive : impl->primitives)
        if (primitive == id)
            throw std::invalid_argument("Built-in primitive meshes are engine-owned");
    auto it = impl->meshes.find(id.value);
    if (const auto staged=impl->stagedMeshes.find(id.value); staged!=impl->stagedMeshes.end()) {
        auto& mesh=staged->second;
        if (mesh.residency.cursor) {
            impl->residentStreamedMeshes.remove(mesh.residency,mesh.residentBytes);
            impl->streamedMeshBytes-=mesh.residentBytes;
        }
        impl->stagedMeshes.erase(staged);
    }
    if (it != impl->meshes.end()) {
        impl->destroy(it->second);
        impl->meshes.erase(it);
    }
}
TextureId Renderer::createTexture(int w, int h, std::span<const unsigned char> bytes, bool srgb) {
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || size_t(w) * h * 4 != bytes.size() ||
        bytes.size() > 256 * 1024 * 1024)
        throw std::invalid_argument("Invalid bounded RGBA texture");
    GpuTexture t;
    t.width = w;
    t.height = h;
    t.srgb = srgb;
    t.pixels.assign(bytes.begin(), bytes.end());
    impl->upload(t);
    unsigned id = impl->nextTexture++;
    impl->textures.emplace(id, std::move(t));
    if(impl->observer)impl->observer->textureCreated({id},w,h,bytes,srgb);
    return {id};
}
TextureId Renderer::createUiAtlas(int width,int height) {
    auto& i=*impl;
    const int limit=std::min(i.caps.maxTextureSize,4096);
    if (width<=0 || height<=0 || width>limit || height>limit)
        throw std::invalid_argument("Invalid UI atlas dimensions");
    GpuTexture atlas;
    atlas.width=atlas.uploadedWidth=width;
    atlas.height=atlas.uploadedHeight=height;
    atlas.srgb=false;
    atlas.screenImage=atlas.uiAtlas=true;
    atlas.object=i.texture(width,height,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    const TextureId id{i.nextTexture++};
    i.textures.emplace(id.value,std::move(atlas));
    return id;
}
void Renderer::uploadUiRegion(TextureId id,int x,int y,int width,int height,std::span<const unsigned char> rgba) {
    auto& i=*impl;
    const auto found=i.textures.find(id.value);
    if (found==i.textures.end() || !found->second.uiAtlas)
        throw std::invalid_argument("Invalid UI atlas");
    const auto& atlas=found->second;
    if (x<0 || y<0 || width<=0 || height<=0 || width>atlas.width-x || height>atlas.height-y ||
        rgba.size()!=std::size_t(width)*std::size_t(height)*4u)
        throw std::invalid_argument("Invalid UI atlas region");
    i.gl.BindTexture(GL_TEXTURE_2D,atlas.object);
    i.gl.TexSubImage2D(GL_TEXTURE_2D,0,x,y,width,height,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
}
void Renderer::destroyTexture(TextureId id) {
    auto it = impl->textures.find(id.value);
    if (it != impl->textures.end()) {
        impl->preparedTextures.remove(id.value);
        impl->sunShadowsValid = false;
        impl->releaseBindless(it->second);
        impl->gl.DeleteTextures(1, &it->second.object);
        impl->textures.erase(it);
    }
}
std::pair<int, int> Renderer::textureDimensions(TextureId id) const {
    auto it = impl->textures.find(id.value);
    if (it == impl->textures.end())
        return {};
    return {it->second.uploadedWidth, it->second.uploadedHeight};
}

} // namespace rf::gfx
