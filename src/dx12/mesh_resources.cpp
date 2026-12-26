#include "resource_state.hpp"
#include "../surface_damage.hpp"

#include <frontier/detail/mesh_topology.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

namespace rf::gfx {

namespace dx12 {
namespace {
void validateMesh(std::span<const Vertex> vertices,std::span<const unsigned> indices={},MeshBounds* staged=nullptr) {
    if (vertices.empty() || (indices.empty() && (vertices.size()%3 || vertices.size()>3000000)) ||
        (!indices.empty() && (indices.size()%3 || indices.size()>3000000 || vertices.size()>1000000 ||
         std::ranges::any_of(indices,[&](unsigned index){return index>=vertices.size();}))))
        throw std::invalid_argument("Mesh must contain bounded triangle data");
    auto low=vertices.front().p,high=low;
    for (const auto& vertex:vertices) {
        for (auto v:{vertex.p.x,vertex.p.y,vertex.p.z,vertex.n.x,vertex.n.y,vertex.n.z,
                     vertex.c.r,vertex.c.g,vertex.c.b,vertex.c.a,vertex.u,vertex.v})
            if (!std::isfinite(v)) throw std::invalid_argument("Mesh contains nonfinite vertices");
        if (dot(vertex.n,vertex.n)<1e-12f) throw std::invalid_argument("Mesh contains a zero-length normal");
        if (staged) {
            low={std::min(low.x,vertex.p.x),std::min(low.y,vertex.p.y),std::min(low.z,vertex.p.z)};
            high={std::max(high.x,vertex.p.x),std::max(high.y,vertex.p.y),std::max(high.z,vertex.p.z)};
        }
    }
    // Staged meshes use the exact box for culling and have no generated
    // LOD chain. A conservative sphere avoids a second pass during upload.
    if (staged) {
        const auto half=(high-low)*.5f;
        *staged={(high+low)*.5f,half,length(half)};
    }
}
void observeMesh(SceneObserver* observer,MeshId id,std::span<const Vertex> vertices,std::span<const unsigned> indices={}) {
    if (!observer) return;
    if (indices.empty()) observer->meshCreated(id,vertices);
    else {
        std::vector<Vertex> expanded;
        expanded.reserve(indices.size());
        for (auto index:indices) expanded.push_back(vertices[index]);
        observer->meshCreated(id,expanded);
    }
}
MeshBounds findBounds(std::span<const Vertex> vertices) {
    auto low=vertices.front().p,high=low;
    for (const auto& vertex:vertices) {
        low={std::min(low.x,vertex.p.x),std::min(low.y,vertex.p.y),std::min(low.z,vertex.p.z)};
        high={std::max(high.x,vertex.p.x),std::max(high.y,vertex.p.y),std::max(high.z,vertex.p.z)};
    }
    const auto center=(low+high)*.5f;
    float radiusSquared=0.f;
    for (const auto& vertex:vertices) {
        const auto relative=vertex.p-center;
        radiusSquared=std::max(radiusSquared,dot(relative,relative));
    }
    return {center,(high-low)*.5f,std::sqrt(radiusSquared)};
}
void setBounds(Mesh& mesh,const MeshBounds& bounds) {
    mesh.center=bounds.center;
    mesh.halfExtent=bounds.halfExtent;
    mesh.radius=bounds.radius;
}

std::vector<Vertex> clusterMesh(std::span<const Vertex> vertices,float cell) {
    struct Bin { V3 position{},normal{}; Color color{0,0,0,0}; float u{},v{}; unsigned count{}; };
    using Key=std::array<int,3>;
    std::map<Key,unsigned> bins;
    std::vector<Bin> data;
    std::vector<unsigned> indices;
    indices.reserve(vertices.size());
    const V3 origin=vertices.front().p;
    for (const auto& vertex:vertices) {
        const V3 p=(vertex.p-origin)*(1.f/cell);
        Key key{int(std::floor(p.x)),int(std::floor(p.y)),int(std::floor(p.z))};
        const auto [it,added]=bins.emplace(key,static_cast<unsigned>(data.size()));
        if (added) data.emplace_back();
        auto& bin=data[it->second];
        bin.position=bin.position+vertex.p;
        bin.normal=bin.normal+vertex.n;
        bin.color.r+=vertex.c.r; bin.color.g+=vertex.c.g; bin.color.b+=vertex.c.b; bin.color.a+=vertex.c.a;
        bin.u+=vertex.u; bin.v+=vertex.v; ++bin.count;
        indices.push_back(it->second);
    }
    std::vector<Vertex> points;
    points.reserve(data.size());
    for (const auto& bin:data) {
        const float k=1.f/float(bin.count);
        if (dot(bin.normal,bin.normal)<1e-12f) return {};
        points.push_back({bin.position*k,normalized(bin.normal),
            {bin.color.r*k,bin.color.g*k,bin.color.b*k,bin.color.a*k},bin.u*k,bin.v*k});
    }
    std::vector<Vertex> result;
    result.reserve(vertices.size());
    for (std::size_t n=0;n<indices.size();n+=3) {
        const auto a=indices[n],b=indices[n+1],c=indices[n+2];
        if (a==b || b==c || c==a) continue;
        const auto& x=points[a]; const auto& y=points[b]; const auto& z=points[c];
        const auto normal=cross(y.p-x.p,z.p-x.p);
        if (dot(normal,normal)<1e-20f) continue;
        if (dot(normal,cross(vertices[n+1].p-vertices[n].p,vertices[n+2].p-vertices[n].p))<=0.f) return {};
        result.insert(result.end(),{x,y,z});
    }
    return result;
}
Mesh uploadGeometry(Device& gpu,MeshPages& pages,std::span<const Vertex> vertices,
                    std::span<const unsigned> indices,std::size_t capacity,bool streamed) {
    Mesh mesh;
    static_assert(sizeof(Vertex)%sizeof(unsigned)==0);
    constexpr auto vertexRead=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    auto state=indices.empty()?vertexRead:vertexRead | D3D12_RESOURCE_STATE_INDEX_BUFFER;
    const auto size=vertices.size_bytes()+indices.size_bytes();
    if (!capacity && size<=MeshPages::limit) {
        const auto upload=gpu.allocateUpload(size,16);
        std::memcpy(upload.cpu,vertices.data(),vertices.size_bytes());
        if (!indices.empty()) std::memcpy(upload.cpu+vertices.size_bytes(),indices.data(),indices.size_bytes());
        auto part=pages.acquire(size,streamed,[&](unsigned bytes){return gpu.geometryPage(bytes);});
        mesh.geometry=std::move(part.resource);
        mesh.slot=part.slot;
        gpu.copyGeometry(mesh.geometry.Get(),mesh.slot.offset,upload,size,part.fresh);
    } else {
        mesh.geometry=gpu.uploadBuffer(std::as_bytes(vertices),state,capacity,std::as_bytes(indices));
    }
    const auto address=mesh.geometry->GetGPUVirtualAddress()+mesh.slot.offset;
    mesh.vb={address,static_cast<UINT>(vertices.size_bytes()),sizeof(Vertex)};
    if (!indices.empty())
        mesh.ib={address+vertices.size_bytes(),static_cast<UINT>(indices.size_bytes()),DXGI_FORMAT_R32_UINT};
    mesh.count=static_cast<unsigned>(indices.empty()?vertices.size():indices.size());
    mesh.bytes=vertices.size_bytes()+indices.size_bytes();
    return mesh;
}
}

Mesh uploadMesh(Device& gpu,MeshPages& pages,std::span<const Vertex> vertices,std::span<const unsigned> indices,std::size_t capacity) {
    auto mesh=uploadGeometry(gpu,pages,vertices,indices,capacity,false);
    setBounds(mesh,findBounds(vertices));
    return mesh;
}
Mesh uploadMesh(Device& gpu,MeshPages& pages,MeshSource& source,detail::MeshArchive& archive) {
    const auto data=archive.read(source.backing,source.vertices,source.indices);
    auto mesh=uploadGeometry(gpu,pages,data.vertices,data.indices,0,true);
    setBounds(mesh,source.bounds);
    return mesh;
}
void retireMesh(Device& gpu,MeshPages& pages,Mesh& mesh) {
    for (auto& level:mesh.lods) retireMesh(gpu,pages,level);
    if (mesh.geometry && (!mesh.slot.page || pages.release(mesh.slot))) gpu.retire(std::move(mesh.geometry));
    mesh.geometry.Reset();
    mesh.slot={};
}

} // namespace dx12

using namespace dx12;

MeshId Renderer::createMesh(std::span<const Vertex> vertices) {
    validateMesh(vertices);
    const MeshId id{impl->nextMesh++};
    const auto indexed=indexTriangleSoup(vertices);
    if (indexed.vertices.size()*sizeof(Vertex)+indexed.indices.size()*sizeof(unsigned)<vertices.size_bytes())
        impl->meshes.emplace(id.value,uploadMesh(impl->gpu,impl->geometryPages,indexed.vertices,indexed.indices));
    else impl->meshes.emplace(id.value,uploadMesh(impl->gpu,impl->geometryPages,vertices));
    observeMesh(impl->observer,id,vertices);
    return id;
}
MeshId Renderer::createIndexedMesh(std::span<const Vertex> vertices,std::span<const unsigned> indices) {
    if (indices.empty()) throw std::invalid_argument("Indexed mesh requires triangle indices");
    validateMesh(vertices,indices);
    const MeshId id{impl->nextMesh++};
    impl->meshes.emplace(id.value,uploadMesh(impl->gpu,impl->geometryPages,vertices,indices));
    observeMesh(impl->observer,id,vertices,indices);
    return id;
}
MeshStagingScope Renderer::tryBackgroundMeshStaging() {
    return assets(*impl).meshArchive.tryBackground();
}
MeshId Renderer::stageMesh(std::vector<Vertex> vertices) {
    MeshBounds bounds{};
    validateMesh(vertices,{},&bounds);
    if (vertices.size()*sizeof(Vertex)>stagedMeshMaximum) throw std::invalid_argument("Divide staged meshes into batches of at most 3 MiB");
    const MeshId id{impl->nextMesh++};
    observeMesh(impl->observer,id,vertices);
    if (vertices.capacity()>vertices.size()+vertices.size()/8u) vertices.shrink_to_fit();
    MeshSource source{std::move(vertices),{}};
    source.bounds=bounds;
    source.backing=assets(*impl).meshArchive.stage(source.vertices,source.indices);
    assets(*impl).meshes.emplace(id.value,std::move(source));
    return id;
}
MeshId Renderer::stageIndexedMesh(std::vector<Vertex> vertices,std::vector<unsigned> indices) {
    if (indices.empty()) throw std::invalid_argument("Indexed mesh requires triangle indices");
    MeshSource source{std::move(vertices),std::move(indices)};
    validateMesh(source.vertices,source.indices,&source.bounds);
    if (source.bytes()>stagedMeshMaximum) throw std::invalid_argument("Divide staged indexed meshes into batches of at most 3 MiB");
    const MeshId id{impl->nextMesh++};
    observeMesh(impl->observer,id,source.vertices,source.indices);
    if (source.vertices.capacity()>source.vertices.size()+source.vertices.size()/8u) source.vertices.shrink_to_fit();
    if (source.indices.capacity()>source.indices.size()+source.indices.size()/8u) source.indices.shrink_to_fit();
    source.backing=assets(*impl).meshArchive.stage(source.vertices,source.indices);
    assets(*impl).meshes.emplace(id.value,std::move(source));
    return id;
}
bool Renderer::requestMesh(MeshId id,float distanceMetres) {
    auto& a=assets(*impl);
    if (auto it=a.meshes.find(id.value);it!=a.meshes.end()) {
        if (!std::isfinite(distanceMetres) || distanceMetres<0.f)
            throw std::invalid_argument("Invalid mesh streaming distance");
        auto& source=it->second;
        if (source.requestedFrame!=a.frame) {
            source.requestedFrame=a.frame;
            source.distance=distanceMetres;
            if (source.residency.id) a.residentMeshes.use(source.residency,id.value,a.frame,source.bytes());
            else a.meshRequests.push_back(id.value);
        } else source.distance=std::min(source.distance,distanceMetres);
        return source.residency.id!=0;
    }
    return impl->meshes.contains(id.value);
}
bool Renderer::meshResident(MeshId id) const {
    return impl->meshes.contains(id.value);
}

ResourceFootprint Renderer::meshFootprint(MeshId id) const {
    if (const auto found=impl->meshes.find(id.value);found!=impl->meshes.end()) {
        std::size_t bytes=found->second.bytes;
        for (const auto& lod:found->second.lods) bytes+=lod.bytes;
        return {bytes,bytes};
    }
    if (impl->resourceState) {
        const auto& staged=impl->resourceState->meshes;
        if (const auto found=staged.find(id.value);found!=staged.end()) return {0u,found->second.bytes()};
    }
    return {};
}

void Renderer::preloadMeshes(std::span<const MeshId> meshes) {
    auto& i=*impl;
    if (i.observer && i.observer->recordOnly) return;
    bool ready=true;
    for (const auto mesh:meshes) ready=requestMesh(mesh,0.f) && ready;
    if (!ready) i.streamResources(true);
}
void Renderer::updateMesh(MeshId id,std::span<const Vertex> vertices) {
    const auto found=impl->meshes.find(id.value);
    if (found==impl->meshes.end()) throw std::invalid_argument("Unknown mesh handle");
    validateMesh(vertices);
    auto& mesh=found->second;
    if (mesh.geometry && !mesh.slot.page && !mesh.ib.BufferLocation && mesh.lods.empty() &&
        mesh.geometry->GetDesc().Width>=vertices.size_bytes()) {
        auto& gpu=impl->gpu;
        const auto upload=gpu.allocateUpload(vertices.size_bytes(),16);
        std::memcpy(upload.cpu,vertices.data(),vertices.size_bytes());
        gpu.transition(mesh.geometry.Get(),D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,D3D12_RESOURCE_STATE_COPY_DEST);
        gpu.commands()->CopyBufferRegion(mesh.geometry.Get(),0,upload.resource,upload.offset,vertices.size_bytes());
        gpu.transition(mesh.geometry.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        mesh.vb.SizeInBytes=static_cast<UINT>(vertices.size_bytes());
        mesh.count=static_cast<unsigned>(vertices.size());
        mesh.bytes=vertices.size_bytes();
        setBounds(mesh,findBounds(vertices));
    } else {
        const auto previous=mesh.geometry && !mesh.slot.page && !mesh.ib.BufferLocation?
            static_cast<std::size_t>(mesh.geometry->GetDesc().Width):std::size_t(mesh.vb.SizeInBytes);
        const auto bytes=std::max(vertices.size_bytes(),previous+previous/2u);
        constexpr std::size_t page=D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        const auto capacity=(bytes+page-1u)&~(page-1u);
        auto next=uploadMesh(impl->gpu,impl->geometryPages,vertices,{},capacity);
        retireMesh(impl->gpu,impl->geometryPages,mesh);
        mesh=std::move(next);
    }
    auto& a=assets(*impl);
    a.forgetMesh(id.value); // Mutable geometry stays resident under its existing handle.
}
void Renderer::destroyMesh(MeshId id) {
    if (id.value && std::ranges::find(impl->primitives,id)!=impl->primitives.end())
        throw std::invalid_argument("Built-in primitive meshes are engine-owned");
    if (const auto it=impl->meshes.find(id.value);it!=impl->meshes.end()) {
        retireMesh(impl->gpu,impl->geometryPages,it->second);
        impl->meshes.erase(it);
    }
    auto& a=assets(*impl);
    a.forgetMesh(id.value);
}
MeshId Renderer::createLodMesh(std::span<const Vertex> vertices,float error) {
    if (!std::isfinite(error) || error<.25f || error>8.f) throw std::invalid_argument("Invalid mesh screen error");
    const auto id=createMesh(vertices);
    auto& mesh=impl->meshes.at(id.value);
    mesh.lodPixelError=error;
    if (vertices.size()<3000 || mesh.radius<.001f || !std::isfinite(mesh.radius)) return id;
    const bool preserveClosure=detail::closedSurface(vertices);
    std::size_t previous=vertices.size();
    for (float divisor:{48.f,24.f,12.f}) {
        const float cell=mesh.radius/divisor;
        auto level=clusterMesh(vertices,cell);
        if (level.size()<12 || double(level.size())>=double(previous)*.85 ||
            (preserveClosure && !detail::closedSurface(level))) continue;
        const auto indexed=indexTriangleSoup(level);
        auto lod=uploadMesh(impl->gpu,impl->geometryPages,indexed.vertices,indexed.indices);
        lod.lodError=cell*1.733f;
        mesh.lods.push_back(std::move(lod));
        previous=level.size();
    }
    return id;
}

SurfaceDamageId Renderer::surfaceDamage(std::span<const SurfaceMark> marks) {
    if (inspection_.stage<InspectionStage::Vertex) return {};
    if (marks.empty()) return {};
    if (marks.size()>8 || impl->damageMarks.size()>=2048 || impl->rendered)
        throw std::invalid_argument("Invalid surface damage registration for this frame");
    const auto bounds=detail::surfaceMarkBounds(marks);
    auto& group=impl->damageMarks.emplace_back();
    std::ranges::copy(marks,group.marks.begin());
    group.count=static_cast<unsigned>(marks.size());
    group.padding=bounds.padding;
    return {static_cast<unsigned>(impl->damageMarks.size())};
}

} // namespace rf::gfx
