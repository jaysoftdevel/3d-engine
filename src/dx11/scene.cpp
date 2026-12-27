#include "scene.hpp"
#include "../render_graph.hpp"
#include "../shadow_work.hpp"
#include <optional>
#include <frontier/detail/camera_depth.hpp>
#include "frontier/detail/sun_shadow_grid.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <tuple>

namespace rf::gfx {
namespace dx11 {
namespace {
ComPtr<ID3D11VertexShader> vertexShader(Device& gpu,const char* name) {
    auto code=shaderCode(name,"vs_5_0");
    ComPtr<ID3D11VertexShader> shader;
    require(gpu.gpu().CreateVertexShader(code.data(),code.size(),nullptr,
        shader.GetAddressOf()),name);
    return shader;
}
ComPtr<ID3D11PixelShader> pixelShader(Device& gpu,const char* name) {
    auto code=shaderCode(name,"ps_5_0");
    ComPtr<ID3D11PixelShader> shader;
    require(gpu.gpu().CreatePixelShader(code.data(),code.size(),nullptr,
        shader.GetAddressOf()),name);
    return shader;
}
ComPtr<ID3D11DepthStencilState> depthState(Device& gpu,bool enabled,bool write,D3D11_COMPARISON_FUNC compare) {
    D3D11_DEPTH_STENCIL_DESC desc{};
    desc.DepthEnable=enabled;
    desc.DepthWriteMask=write?D3D11_DEPTH_WRITE_MASK_ALL:D3D11_DEPTH_WRITE_MASK_ZERO;
    desc.DepthFunc=compare;
    ComPtr<ID3D11DepthStencilState> state;
    require(gpu.gpu().CreateDepthStencilState(&desc,state.GetAddressOf()),"Create Direct3D 11 depth state");
    return state;
}
ComPtr<ID3D11RasterizerState> rasterState(Device& gpu,D3D11_FILL_MODE fill,D3D11_CULL_MODE cull,bool shadow) {
    D3D11_RASTERIZER_DESC desc{};
    desc.FillMode=fill;
    desc.CullMode=cull;
    desc.FrontCounterClockwise=TRUE;
    desc.DepthClipEnable=TRUE;
    desc.DepthBias=shadow?10:0;
    desc.SlopeScaledDepthBias=shadow?1.3f:0.f;
    desc.DepthBiasClamp=shadow?.0014f:0.f;
    ComPtr<ID3D11RasterizerState> result;
    require(gpu.gpu().CreateRasterizerState(&desc,result.GetAddressOf()),"Create Direct3D 11 raster state");
    return result;
}
ComPtr<ID3D11BlendState> blendState(Device& gpu,D3D11_BLEND destination) {
    D3D11_BLEND_DESC desc{};
    auto& target=desc.RenderTarget[0];
    target.BlendEnable=TRUE;
    target.SrcBlend=D3D11_BLEND_SRC_ALPHA;
    target.DestBlend=destination;
    target.BlendOp=D3D11_BLEND_OP_ADD;
    target.SrcBlendAlpha=D3D11_BLEND_ONE;
    target.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
    target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    target.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D11BlendState> result;
    require(gpu.gpu().CreateBlendState(&desc,result.GetAddressOf()),"Create Direct3D 11 blend state");
    return result;
}
Float4 rgba(Color c) { return {c.r,c.g,c.b,c.a}; }
Float4 rgba(Color c,float a) { return {c.r,c.g,c.b,a}; }
Float4 vector(V3 p,float w) { return {p.x,p.y,p.z,w}; }
}

void Target::ensure(Device& gpu,unsigned w,unsigned h,DXGI_FORMAT format,bool sampled) {
    if (texture && w==width && h==height) return;
    const bool depthFormat=format==DXGI_FORMAT_R32_TYPELESS;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w;
    desc.Height=h;
    desc.MipLevels=desc.ArraySize=1u;
    desc.SampleDesc.Count=1;
    desc.Format=format;
    desc.BindFlags=depthFormat?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_RENDER_TARGET;
    if (sampled) desc.BindFlags|=D3D11_BIND_SHADER_RESOURCE;
    require(gpu.gpu().CreateTexture2D(&desc,nullptr,texture.ReleaseAndGetAddressOf()),"Create Direct3D 11 scene surface");
    if (depthFormat) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
        dsv.Format=DXGI_FORMAT_D32_FLOAT;
        dsv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        require(gpu.gpu().CreateDepthStencilView(texture.Get(),&dsv,depth.ReleaseAndGetAddressOf()),"Create scene depth view");
    } else {
        require(gpu.gpu().CreateRenderTargetView(texture.Get(),nullptr,color.ReleaseAndGetAddressOf()),"Create HDR render target");
    }
    if (sampled) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=depthFormat?DXGI_FORMAT_R32_FLOAT:format;
        srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=1u;
        require(gpu.gpu().CreateShaderResourceView(texture.Get(),&srv,view.ReleaseAndGetAddressOf()),"Create scene shader view");
    }
    width=w;
    height=h;
}

void StructuredUpload::update(Device& gpu,const void* source,unsigned count,unsigned stride) {
    if (!count) return;
    if (count>capacity) {
        capacity=std::max(count,capacity*2u);
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=capacity*stride;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride=stride;
        require(gpu.gpu().CreateBuffer(&desc,nullptr,buffer.ReleaseAndGetAddressOf()),"Allocate tiled light data");
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_UNKNOWN;
        srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        srv.Buffer.NumElements=capacity;
        require(gpu.gpu().CreateShaderResourceView(buffer.Get(),&srv,view.ReleaseAndGetAddressOf()),"Create tiled light view");
    }
    const D3D11_BOX region{0,0,0,count*stride,1,1};
    gpu.context().UpdateSubresource(buffer.Get(),0,&region,source,0,0);
}

Scene::Scene(Device& device):gpu(device) {
    static_assert(sizeof(Frame)%16==0 && sizeof(Instance)%16==0 && sizeof(Lamp)==64);
    vertex=vertexShader(gpu,"sceneVs");
    shadowVertex=vertexShader(gpu,"shadowVs");
    fullscreen=vertexShader(gpu,"screenVs");
    resolveVertex=vertexShader(gpu,"resolveVs");
    surface=pixelShader(gpu,"scenePs");
    maskShadow=pixelShader(gpu,"shadowPs");
    sky=pixelShader(gpu,"skyPs");
    resolve=pixelShader(gpu,"resolvePs");
    const auto code=shaderCode("sceneVs","vs_5_0");
    const D3D11_INPUT_ELEMENT_DESC elements[]{
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,UINT(offsetof(Vertex,p)),D3D11_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,UINT(offsetof(Vertex,n)),D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,UINT(offsetof(Vertex,c)),D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,UINT(offsetof(Vertex,u)),D3D11_INPUT_PER_VERTEX_DATA,0}
    };
    require(gpu.gpu().CreateInputLayout(elements,UINT(std::size(elements)),code.data(),
        code.size(),layout.GetAddressOf()),"Create Direct3D 11 mesh layout");
    frame=gpu.buffer(sizeof(Frame),D3D11_BIND_CONSTANT_BUFFER,D3D11_USAGE_DEFAULT);
    object=gpu.buffer(sizeof(Instance),D3D11_BIND_CONSTANT_BUFFER,D3D11_USAGE_DEFAULT);
    presentation=gpu.buffer(112,D3D11_BIND_CONSTANT_BUFFER,D3D11_USAGE_DEFAULT);
    damage=gpu.buffer(sizeof(std::array<DamageMark,8>),D3D11_BIND_CONSTANT_BUFFER,D3D11_USAGE_DEFAULT);
    raster=rasterState(gpu,D3D11_FILL_SOLID,D3D11_CULL_NONE,false);
    cull=rasterState(gpu,D3D11_FILL_SOLID,D3D11_CULL_BACK,false);
    wire=rasterState(gpu,D3D11_FILL_WIREFRAME,D3D11_CULL_NONE,false);
    shadowRaster=rasterState(gpu,D3D11_FILL_SOLID,D3D11_CULL_NONE,true);
    write=depthState(gpu,true,true,D3D11_COMPARISON_GREATER_EQUAL);
    read=depthState(gpu,true,false,D3D11_COMPARISON_GREATER_EQUAL);
    shadowWrite=depthState(gpu,true,true,D3D11_COMPARISON_LESS_EQUAL);
    off=depthState(gpu,false,false,D3D11_COMPARISON_ALWAYS);
    blend=blendState(gpu,D3D11_BLEND_INV_SRC_ALPHA);
    add=blendState(gpu,D3D11_BLEND_ONE);
    D3D11_SAMPLER_DESC desc{};
    desc.AddressU=desc.AddressV=desc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    desc.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
    desc.MaxLOD=D3D11_FLOAT32_MAX;
    require(gpu.gpu().CreateSamplerState(&desc,clamp.GetAddressOf()),"Create Direct3D 11 resolve sampler");
    desc.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    desc.ComparisonFunc=D3D11_COMPARISON_LESS_EQUAL;
    require(gpu.gpu().CreateSamplerState(&desc,compare.GetAddressOf()),"Create Direct3D 11 shadow sampler");
}

ID3D11SamplerState* Scene::filtering(int anisotropy) {
    const auto index=std::size_t(std::clamp(anisotropy,1,16));
    auto& state=sampler[index];
    if (!state) {
        D3D11_SAMPLER_DESC desc{};
        desc.AddressU=desc.AddressV=desc.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        desc.Filter=index>1u?D3D11_FILTER_ANISOTROPIC:D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        desc.MaxAnisotropy=UINT(index);
        desc.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
        desc.MaxLOD=D3D11_FLOAT32_MAX;
        require(gpu.gpu().CreateSamplerState(&desc,state.GetAddressOf()),"Create Direct3D 11 material sampler");
    }
    return state.Get();
}

void Scene::lights(Frame& constants,std::span<const Light> sources,const Mat4& view,const Mat4& projection,
                   unsigned width,unsigned height,Statistics& stats) {
    lamps.clear();
    projected.clear();
    for (const auto& source:sources) {
        if (source.intensity<=0.f) continue;
        const auto direction=normalized(source.direction);
        const auto p=transformPoint(view,source.position);
        const auto box=source.type==LightType::Spot?
            detail::spotlightBounds(p,transformVector(view,direction),source.radius,source.outerCone):
            VisibilityBounds{p,{source.radius,source.radius,source.radius}};
        const auto screen=detail::projectLightVolume(unsigned(lamps.size()),box,projection,constants.depthRange[0],
            constants.depthRange[1],p,source.radius);
        if (!screen) continue;
        const unsigned shape=source.type!=LightType::Spot?0u:1u | (unsigned(source.spotPattern)<<2u);
        lamps.push_back({vector(source.position,source.radius),rgba(source.color,source.intensity),
            vector(direction,std::cos(source.outerCone)),{std::cos(source.innerCone),float(shape),
            source.falloff==LightFalloff::InverseSquare?1.f:0.f,std::max(.08f,source.sourceRadiusMetres)}});
        projected.push_back(*screen);
    }
    if (lamps.empty()) return;
    const auto grid=detail::buildLightGrid(projected,width,height,5u,10u,true,1u<<17u,tileRanges,tileIndices,&projection);
    constants.grid={grid.columns,grid.rows,1u<<grid.shift,grid.slices};
    lightUpload.update(gpu,lamps.data(),unsigned(lamps.size()),sizeof(Lamp));
    rangeUpload.update(gpu,tileRanges.data(),unsigned(tileRanges.size()),sizeof(tileRanges.front()));
    indexUpload.update(gpu,tileIndices.data(),unsigned(tileIndices.size()),sizeof(unsigned));
    stats.localLights=unsigned(lamps.size());
    stats.lightClusters=unsigned(tileRanges.size());
    stats.lightTileReferences=unsigned(grid.references);
    stats.lightClusterDepthSlices=grid.slices;
    stats.maxLightsPerCluster=grid.peakLights;
}

void Scene::beginTiming(std::uint64_t id) {
    auto& sample=timing_[std::size_t(id)%timing_.size()];
    if (sample.frame) return;
    if (!sample.disjoint) {
        const D3D11_QUERY_DESC disjoint{D3D11_QUERY_TIMESTAMP_DISJOINT,0},timestamp{D3D11_QUERY_TIMESTAMP,0};
        require(gpu.gpu().CreateQuery(&disjoint,sample.disjoint.GetAddressOf()),"Create GPU timestamp range");
        for (auto& point:sample.points)
            require(gpu.gpu().CreateQuery(&timestamp,point.GetAddressOf()),"Create GPU timestamp");
    }
    active_=&sample;
    sample.frame=id;
    gpu.context().Begin(sample.disjoint.Get());
    stamp(0);
}
void Scene::stamp(unsigned slot) { if (active_) gpu.context().End(active_->points[slot].Get()); }
void Scene::endTiming() {
    if (!active_) return;
    gpu.context().End(active_->disjoint.Get());
    active_=nullptr;
}
void Scene::statistics(Statistics& stats) {
    for (auto& sample:timing_) {
        if (!sample.frame || &sample==active_) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
        constexpr auto noFlush=D3D11_ASYNC_GETDATA_DONOTFLUSH;
        if (gpu.context().GetData(sample.disjoint.Get(),&disjoint,sizeof(disjoint),noFlush)!=S_OK) continue;
        if (!disjoint.Disjoint && disjoint.Frequency && sample.frame>latestFrame_) {
            std::array<UINT64,6> values{};
            bool ready=true;
            for (std::size_t n=0;n<values.size();++n)
                ready&=gpu.context().GetData(sample.points[n].Get(),&values[n],sizeof(UINT64),noFlush)==S_OK;
            if (!ready) continue;
            const double toMs=1000./double(disjoint.Frequency);
            for (std::size_t n=1;n<values.size();++n) latest_[n]=double(values[n]-values[n-1u])*toMs;
            latest_[0]=double(values.back()-values.front())*toMs;
            latestFrame_=sample.frame;
        }
        sample.frame=0;
    }
    stats.gpuTimingFrameId=latestFrame_;
    stats.gpuMilliseconds=latest_[0];
    stats.gpuUploadMilliseconds=latest_[1];
    stats.shadowMilliseconds=latest_[2];
    stats.geometryMilliseconds=latest_[3];
    stats.transparentMilliseconds=latest_[4];
    stats.postMilliseconds=latest_[5];
}
}

namespace {
using namespace dx11;
Mat4 transform(const Draw& draw) {
    if (draw.modelMatrix) return *draw.modelMatrix;
    const auto& t=draw.transform;
    const auto axis=[](V3 v,float angle) {
        const float s=std::sin(angle*.5f);
        return Quat{v.x*s,v.y*s,v.z*s,std::cos(angle*.5f)};
    };
    if (t.yaw==0.f && t.roll==0.f && t.pitch==0.f) return compose(t.position,{},t.scale);
    return compose(t.position,axis({0,0,1},t.roll))*compose({},axis({1,0,0},t.pitch))*
        compose({},axis({0,1,0},t.yaw),t.scale);
}
V3 row(const Mat4& matrix,unsigned index) {
    return {matrix.m[index],matrix.m[index+4u],matrix.m[index+8u]};
}
Mat4 normalMatrix(const Mat4& model) {
    const V3 a{model.m[0],model.m[1],model.m[2]},b{model.m[4],model.m[5],model.m[6]},c{model.m[8],model.m[9],model.m[10]};
    const auto x=cross(b,c),y=cross(c,a),z=cross(a,b);
    const auto det=dot(a,x);
    if (std::abs(det)<1.e-10f) return Mat4::identity();
    return {{x.x/det,x.y/det,x.z/det,0,y.x/det,y.y/det,y.z/det,0,z.x/det,z.y/det,z.z/det,0,0,0,0,1}};
}
VisibilityBounds bounds(const Mesh& mesh,const Mat4& model) {
    const auto radius=[&](unsigned index) {
        const auto v=row(model,index);
        return dot({std::abs(v.x),std::abs(v.y),std::abs(v.z)},mesh.half);
    };
    return {transformPoint(model,mesh.center),{radius(0),radius(1),radius(2)}};
}
Mat4 sunMatrix(V3 sun,const Camera& camera,float range,unsigned edge) {
    const float step=range*2.f/float(edge);
    const auto center=camera.position+camera.direction*range*.24f;
    const float lightDepth=range+detail::sunCasterReach(range);
    const auto view=detail::SunShadowGrid(sun).snapped(center,step,lightDepth,camera.position);
    return orthographic(-range,range,-range,range,.1f,lightDepth+range)*view;
}
Mat4 zeroToOne() {
    auto result=Mat4::identity();
    result.m[10]=.5f;
    result.m[14]=.5f;
    return result;
}
}

void Renderer::Impl::drawScene(std::span<const Draw> submitted,const Camera& cam,const Environment& env,
                               ID3D11RenderTargetView* target,int outputWidth,int outputHeight,int x,int y,bool preview) {
    auto& pass=*scene;
    auto& ctx=gpu.context();
    auto& hdr=preview?pass.previewHdr:pass.hdr;
    auto& depth=preview?pass.previewDepth:pass.depth;
    const auto& settings=report.effective;
    ID3D11ShaderResourceView* empty[11]{};
    ctx.PSSetShaderResources(0,UINT(std::size(empty)),empty);
    ctx.OMSetRenderTargets(0,nullptr,nullptr);
    const float scale=preview?1.f:settings.renderScale;
    const auto width=std::max(1u,unsigned(float(outputWidth)*scale+.5f));
    const auto height=std::max(1u,unsigned(float(outputHeight)*scale+.5f));
    hdr.ensure(gpu,width,height,DXGI_FORMAT_R16G16B16A16_FLOAT,true);
    depth.ensure(gpu,width,height,DXGI_FORMAT_R32_TYPELESS,!preview);
    const auto cameraFar=cam.farPlane>0?cam.farPlane:settings.viewDistance;
    const auto rasterFar=cameraRasterFar(cam.nearPlane,cameraFar);
    const float aspect=float(outputWidth)/float(outputHeight);
    const auto view=lookAt(cam.position,cam.position+cam.direction);
    const auto projection=perspective(cam.fovDegrees*pi/180.f,aspect,cam.nearPlane,rasterFar);
    auto reverse=projection;
    reverse.m[10]=cam.nearPlane/(rasterFar-cam.nearPlane);
    reverse.m[14]=cam.nearPlane*rasterFar/(rasterFar-cam.nearPlane);
    const auto sun=normalized(env.sunDirection);
    const float shadowRange=std::min(env.shadowDistance>0?env.shadowDistance:48.f,
        settings.shadows==Quality::Low?94.f:settings.shadows==Quality::Medium?144.f:184.f);
    const unsigned shadowEdge=preview || env.sunIntensity<=.005f || sun.y<.015f || settings.shadows==Quality::Off?
        0u:settings.shadows==Quality::Low?1024u:1536u;
    if (!preview && settings.shadows==Quality::Off && pass.shadow.texture) pass.shadow={};
    const auto lightMatrix=shadowEdge?sunMatrix(sun,cam,shadowRange,shadowEdge):
        Mat4::identity();
    Frame constants{};
    constants.viewProjection=reverse*view;
    constants.inverseViewProjection=inverse(constants.viewProjection);
    constants.sunProjection=zeroToOne()*lightMatrix;
    constants.eye=vector(cam.position,env.atmosphere.time);
    constants.sun=vector(sun,std::max(0.f,env.sunIntensity));
    constants.sunColor=rgba(env.sunColor);
    constants.sky=rgba(env.skyColor,env.ambientIntensity*1.12f);
    constants.ground=rgba(env.groundColor);
    constants.horizonLight=rgba(env.horizonGlow,std::clamp(env.rainIntensity,0.f,1.f));
    const auto& grade=env.daylightGrade;
    constants.daylightGrade={grade.strength,grade.wetness,grade.lowSun,grade.finish};
    constants.horizonDirection=vector(env.horizonGlowDirection,0.f);
    const auto& air=env.atmosphere;
    const float twilight=air.enabled?std::clamp((sun.y+.14f)/.22f,0.f,1.f):0.f;
    const float starVisibility=1.f-twilight*twilight*(3.f-2.f*twilight);
    constants.atmosphere={air.enabled?1.f:0.f,env.storm,air.clouds!=Quality::Off?air.cloudCoverage:0.f,
        env.stars.enabled?std::clamp(env.stars.intensity,0.f,20.f)*starVisibility:0.f};
    constants.cloudLayer={air.cloudBase,air.cloudThickness,air.wind.x,air.wind.z};
    const V3 moon=normalized(env.moon.direction);
    constants.moonDirectionRadius=vector(moon,std::clamp(env.moon.angularRadius,.00025f,.2f));
    constants.celestialOptions={moon.y>0.f?std::clamp(env.moon.intensity,0.f,20.f):0.f,
        env.explicitSunDisc?1.f:0.f,float(env.stars.seed&0xffffffu),air.cloudDensity};
    const auto& basis=env.stars.orientation.m;
    constants.starBasisX={basis[0],basis[4],basis[8],air.turbidity};
    constants.starBasisY={basis[1],basis[5],basis[9],float(air.clouds)};
    constants.starBasisZ={basis[2],basis[6],basis[10],std::max(.00025f,env.sunAngularRadius)};
    const float density=env.aerial.extinctionPerMetre>0.f?env.aerial.extinctionPerMetre:
        env.fogDensity*settings.fogDensity*.09f;
    const Color scattered{env.aerial.albedo.r*env.skyColor.r*.87f,env.aerial.albedo.g*env.skyColor.g*.87f,
        env.aerial.albedo.b*env.skyColor.b*.87f,1.f};
    constants.fog=rgba(env.aerial.extinctionPerMetre>0.f?scattered:env.skyColor,density);
    constants.viewport={float(width),float(height),1.f/float(width),
        std::max(1.f,float(height)/float(outputHeight))};
    constants.depthRange={cam.nearPlane,cameraFar,shadowEdge?2.f*shadowRange/float(shadowEdge):0.f,
        settings.fogHeightFalloff*.14f};
    ID3D11ShaderResourceView* irradiance=nullptr;
    const auto& volume=env.diffuseIrradiance;
    if (volume.active()) {
        if (const auto found=textures.find(volume.image.value);found!=textures.end()) {
            irradiance=found->second.view.Get();
            constants.irradianceOrigin=vector(volume.origin,volume.strength);
            constants.irradianceInvSpacing={1.f/volume.spacing.x,1.f/volume.spacing.y,1.f/volume.spacing.z,volume.packedWidth()};
            constants.irradianceCells={volume.cells[0],volume.cells[1],volume.cells[2],0u};
        }
    }
    const auto cameraMatrix=projection*view;
    const CullingFrustum frustum(cameraMatrix,cam.position,cam.direction,cameraFar),shadowFrustum(lightMatrix);
    std::optional<detail::SunReceiverHull> receivers;
    if (shadowEdge && width>=16u && height>=16u)
        receivers.emplace(cameraMatrix,sun,2.f*shadowRange/float(shadowEdge));
    pass.opaque.clear();
    pass.transparent.clear();
    pass.casters.clear();
    pass.occluders.clear();
    const auto layer=env.inspectionStage;
    const bool lit=layer>=InspectionStage::Lighting;
    constants.irradianceCells[3]=static_cast<unsigned>(layer);
    const bool considerDepth=lit && !preview && !settings.wireframe &&
        settings.textureQuality!=TextureQuality::Lowest && submitted.size()>=16;
    detail::CameraDepthCost depthCost{projection.m[0]*projection.m[5]};
    for (const auto& draw:submitted) {
        const auto found=meshes.find(draw.mesh.value);
        if (found==meshes.end() || !found->second.vertices) continue;
        const auto& mesh=found->second;
        const auto basis=transform(draw);
        auto box=bounds(mesh,basis);
        if (draw.surfaceDamage.marks.value) box.halfExtent+=V3{.5f,.5f,.5f};
        const auto d=dot(box.center-cam.position,cam.direction);
        const auto range=draw.viewDistanceOverride>0.f?draw.viewDistanceOverride:settings.viewDistance;
        const Candidate candidate{&draw,&mesh,basis,draw.fragmentMode()==4u?std::numeric_limits<float>::max():d};
        const bool solid=draw.material.alphaMode<AlphaMode::Blend;
        const bool inCamera=draw.drawInCamera && box.distanceSquared(cam.position)<=range*range && frustum.intersects(box);
        if (inCamera) {
            (solid?pass.opaque:pass.transparent).push_back(candidate);
            if (considerDepth && draw.material.alphaMode==AlphaMode::Opaque &&
                depthCost.add(box.halfExtent,d,mesh.count)>=.025f)
                pass.occluders.push_back(candidate);
        } else if (!preview) ++stats.culledDraws;
        if (shadowEdge && solid && draw.material.castShadow && !draw.shadowLightId &&
            shadowFrustum.intersects(box) && (inCamera || !receivers || receivers->contributes(box)))
            pass.casters.push_back(candidate);
    }
    std::ranges::sort(pass.opaque,std::less{},[](const Candidate& item) {
        const auto& m=item.draw->material;
        return std::tuple{m.albedoTexture.value,m.normalTexture.value,m.ormTexture.value,m.emissiveTexture.value,
            m.doubleSided,item.depth};
    });
    std::ranges::stable_sort(pass.transparent,[](const Candidate& a,const Candidate& b) { return a.depth>b.depth; });
    const bool shadowed=!pass.casters.empty();
    if (!shadowed) constants.depthRange[2]=0.f;
    if (!preview && lit) pass.lights(constants,lights,view,projection,width,height,stats);
    ctx.UpdateSubresource(pass.frame.Get(),0,nullptr,&constants,0,0);
    ctx.VSSetConstantBuffers(0,1,pass.frame.GetAddressOf());
    ctx.PSSetConstantBuffers(0,1,pass.frame.GetAddressOf());
    ctx.PSSetShaderResources(11,1,&irradiance);
    ctx.VSSetConstantBuffers(1,1,pass.object.GetAddressOf());
    ctx.PSSetConstantBuffers(1,1,pass.object.GetAddressOf());
    ctx.VSSetConstantBuffers(3,1,pass.damage.GetAddressOf());
    ctx.PSSetConstantBuffers(3,1,pass.damage.GetAddressOf());
    auto* material=pass.filtering(settings.anisotropy);
    ctx.PSSetSamplers(0,1,&material);
    ctx.PSSetSamplers(1,1,pass.clamp.GetAddressOf());
    ctx.PSSetSamplers(2,1,pass.compare.GetAddressOf());
    ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const auto place=[&](float left,float top,unsigned w,unsigned h) {
        const D3D11_VIEWPORT viewport{left,top,float(w),float(h),0.f,1.f};
        ctx.RSSetViewports(1,&viewport);
    };
    const auto map=[&](TextureId id,TextureId fallback)->const Texture& {
        const auto found=textures.find(id.value);
        return found==textures.end()?textures.at(fallback.value):found->second;
    };
    std::array<TextureId,4> boundMaps{};
    const Texture* boundNormal=nullptr;
    ID3D11RasterizerState* boundRaster=nullptr;
    const Mesh* boundMesh=nullptr;
    std::optional<TextureId> boundCutout;
    std::optional<bool> boundShadowMode;
    const auto draw=[&](const Candidate& item,bool casting,bool cameraDepth=false) {
        const auto& model=item.model;
        const auto& m=item.draw->material;
        const bool cutout=casting && m.alphaMode==AlphaMode::Mask;
        if (casting) {
            if (boundShadowMode!=cutout) {
                ctx.PSSetShader(cutout?pass.maskShadow.Get():nullptr,nullptr,0);
                boundShadowMode=cutout;
            }
            if (cutout && boundCutout!=m.albedoTexture) {
                ctx.PSSetShaderResources(0,1,map(m.albedoTexture,white).view.GetAddressOf());
                boundCutout=m.albedoTexture;
            }
        } else {
            const std::array maps{m.albedoTexture,m.normalTexture,m.ormTexture,m.emissiveTexture};
            if (layer>=InspectionStage::Surface && !cameraDepth && (!boundNormal || maps!=boundMaps)) {
                boundNormal=&map(m.normalTexture,flatNormal);
                ID3D11ShaderResourceView* views[]{map(m.albedoTexture,white).view.Get(),boundNormal->view.Get(),
                    map(m.ormTexture,white).view.Get(),map(m.emissiveTexture,white).view.Get()};
                ctx.PSSetShaderResources(0,4,views);
                boundMaps=maps;
            }
            auto* raster=settings.wireframe && !preview?pass.wire.Get():
                m.doubleSided?pass.raster.Get():pass.cull.Get();
            if (raster!=boundRaster) {
                ctx.RSSetState(raster);
                boundRaster=raster;
            }
        }
        const auto& shape=item.draw->surfaceDamage;
        std::size_t markCount=0;
        if (shape.marks.value) {
            std::array<DamageMark,8> marks{};
            const auto& source=damage.at(shape.marks.value-1u);
            markCount=std::min(source.size(),marks.size());
            for (std::size_t k=0;k<markCount;++k) {
                const auto& mark=source[k];
                marks[k]={vector(mark.center,mark.radius),vector(mark.offset,mark.abrasion),
                    vector(normalized(mark.travel),mark.crumple)};
            }
            ctx.UpdateSubresource(pass.damage.Get(),0,nullptr,marks.data(),0,0);
        }
        const auto id=item.draw->mesh;
        const float sprite=id==particlesMesh?1.f:id==glowsMesh?2.f:0.f;
        const auto normals=(layer>=InspectionStage::Vertex && !casting && !cameraDepth) || (cutout && m.projection==TextureProjection::Triplanar)?
            normalMatrix(model):Mat4{};
        const Instance instance{model,normals,rgba(m.albedo),rgba(m.emissive,!m.emissiveTexture.value?-1.f:m.filterDistantEmission?1.f:0.f),
            {m.roughness,m.metallic,m.wetness,m.diffuseWrap},
            {float(item.draw->fragmentMode()),m.receiveShadow?1.f:0.f,m.alphaCutoff,!casting && !cameraDepth && boundNormal && boundNormal->normalXY?1.f:0.f},
            {m.textureScale,m.depthBias,m.normalTexture.value?m.normalScale:0.f,float(m.projection)},
            {float(markCount),sprite,item.draw->tireContact.radius,item.draw->tireContact.compression},
            {m.windStrength,m.windWeightFromAlpha?1.f:0.f,float(m.waterMotion),m.waveStrength},
            {m.clearcoat,m.clearcoatRoughness,m.wetnessVariation,m.grazingOpacity},
            // The compatibility path can shade detailed water even without SSR.
            {m.surfaceWaterFilm?(report.requested.reflections==Quality::Ultra?2.f:1.f):0.f,
                m.alphaMode==AlphaMode::Opaque && m.ormTexture.value?m.glassReflectance:0.f,m.celShaded?1.f:0.f,m.subsurfaceRadius},
            rgba(m.subsurfaceColor,report.requested.textureQuality==TextureQuality::Lowest?0.f:
                std::max(m.thinTransmission,report.requested.subsurfaceScattering==Quality::Off?0.f:m.subsurface))};
        ctx.UpdateSubresource(pass.object.Get(),0,nullptr,&instance,0,0);
        if (boundMesh!=item.mesh) {
            constexpr UINT stride=sizeof(Vertex),offset=0;
            ctx.IASetVertexBuffers(0,1,item.mesh->vertices.GetAddressOf(),&stride,&offset);
            if (item.mesh->indices) ctx.IASetIndexBuffer(item.mesh->indices.Get(),DXGI_FORMAT_R32_UINT,0);
            boundMesh=item.mesh;
        }
        if (item.mesh->indices) ctx.DrawIndexed(item.mesh->count,0,0);
        else ctx.Draw(item.mesh->count,0);
        if (!preview) {
            ++stats.drawCalls;
            if (!casting && !cameraDepth) {
                ++stats.sceneDraws;
                stats.triangles+=item.mesh->count/3u;
            }
        }
    };
    ctx.OMSetBlendState(nullptr,nullptr,~0u);
    ctx.IASetInputLayout(pass.layout.Get());
    // Attachment versions share the same HDR/depth pair. Only a
    // change from attachment to sampler needs an explicit unbind in D3D11.
    using I=graph::Image;
    graph::Plan plan;
    if (shadowed) plan.pass(I::Shadow,{});
    else plan.import(I::Shadow);
    plan.pass(I::Occluders,{I::Shadow});
    plan.pass(I::Opaque,{I::Occluders,I::Shadow});
    if (lit) plan.pass(I::Sky,{I::Opaque});
    const bool bloom=!preview && settings.bloom!=Quality::Off && env.bloomScale>0.f;
    const bool blendPass=!pass.transparent.empty();
    if (blendPass) plan.pass(I::Transparent,{I::Sky});
    const auto sceneOutput=blendPass?I::Transparent:lit?I::Sky:I::Opaque;
    plan.pass(I::Display,{sceneOutput});
    plan.compile(I::Display);
    if (!preview) stats.graphPasses+=plan.size();
    plan.execute([&](I image,graph::Use use) {
        if (use==graph::Use::Sample && (image==sceneOutput || image==I::Shadow)) {
            ctx.OMSetRenderTargets(0,nullptr,nullptr);
            if (!preview) ++stats.graphTransitions;
        }
    },[&](I stage) {
        switch (stage) {
        case I::Shadow: {
            pass.shadow.ensure(gpu,shadowEdge,shadowEdge,DXGI_FORMAT_R32_TYPELESS,true);
            ctx.OMSetRenderTargets(0,nullptr,pass.shadow.depth.Get());
            ctx.ClearDepthStencilView(pass.shadow.depth.Get(),D3D11_CLEAR_DEPTH,1.f,0);
            ctx.OMSetDepthStencilState(pass.shadowWrite.Get(),0);
            ctx.RSSetState(pass.shadowRaster.Get());
            ctx.VSSetShader(pass.shadowVertex.Get(),nullptr,0);
            place(0,0,shadowEdge,shadowEdge);
            for (const auto& item:pass.casters) draw(item,true);
            stats.shadowCascades=1;
            stats.shadowResolution=shadowEdge;
            break;
        }
        case I::Occluders: {
            if (!preview) pass.stamp(2);
            ctx.ClearDepthStencilView(depth.depth.Get(),D3D11_CLEAR_DEPTH,0.f,0);
            place(0,0,width,height);
            ctx.VSSetShader(pass.vertex.Get(),nullptr,0);
            ctx.OMSetDepthStencilState(pass.write.Get(),0);
            if (pass.occluders.size()>=8 && depthCost.worthwhile(width,height)) {
                // Bounded front-to-back subset on the immediate context. Reuse
                // camera vertex displacement, culling and reversed-Z exactly.
                // Cutouts and small objects still resolve depth in the color pass.
                const auto count=std::min<std::size_t>(96,pass.occluders.size());
                std::partial_sort(pass.occluders.begin(),pass.occluders.begin()+count,pass.occluders.end(),
                    [](const Candidate& a,const Candidate& b){return a.depth<b.depth;});
                ctx.OMSetRenderTargets(0,nullptr,depth.depth.Get());
                ctx.PSSetShader(nullptr,nullptr,0);
                for (std::size_t i=0;i<count;++i) draw(pass.occluders[i],false,true);
                stats.opaqueDepthPrepass=true;
            }
            break;
        }
        case I::Opaque: {
            if (!lit) {
                constexpr float black[4]{0.f,0.f,0.f,1.f};
                ctx.ClearRenderTargetView(hdr.color.Get(),black);
            }
            ctx.OMSetRenderTargets(1,hdr.color.GetAddressOf(),depth.depth.Get());
            ctx.PSSetShader(pass.surface.Get(),nullptr,0);
            if (shadowed) ctx.PSSetShaderResources(4,1,pass.shadow.view.GetAddressOf());
            if (constants.grid[0]) {
                ID3D11ShaderResourceView* lightsViews[]{pass.lightUpload.view.Get(),pass.rangeUpload.view.Get(),pass.indexUpload.view.Get()};
                ctx.PSSetShaderResources(8,3,lightsViews);
            }
            for (const auto& item:pass.opaque) draw(item,false);
            if (!lit) {
                ctx.RSSetState(pass.raster.Get());
                ctx.IASetInputLayout(nullptr);
                if (!preview) pass.stamp(3);
            }
            break;
        }
        case I::Sky: {
            // screenVs emits reversed depth zero. Shade only uncovered pixels,
            // before compositing glass, glows and rain against the finished sky.
            ctx.OMSetDepthStencilState(pass.read.Get(),0);
            ctx.RSSetState(pass.raster.Get());
            boundRaster=pass.raster.Get();
            ctx.IASetInputLayout(nullptr);
            ctx.VSSetShader(pass.fullscreen.Get(),nullptr,0);
            ctx.PSSetShader(pass.sky.Get(),nullptr,0);
            ctx.Draw(3,0);
            if (!preview) pass.stamp(3);
            break;
        }
        case I::Transparent: {
            ctx.IASetInputLayout(pass.layout.Get());
            ctx.VSSetShader(pass.vertex.Get(),nullptr,0);
            ctx.PSSetShader(pass.surface.Get(),nullptr,0);
            ID3D11BlendState* currentBlend=nullptr;
            for (const auto& item:pass.transparent) {
                auto* desired=item.draw->material.alphaMode==AlphaMode::Additive?pass.add.Get():pass.blend.Get();
                if (desired!=currentBlend) {
                    currentBlend=desired;
                    ctx.OMSetBlendState(currentBlend,nullptr,~0u);
                }
                draw(item,false);
            }
            ctx.OMSetBlendState(nullptr,nullptr,~0u);
            ctx.IASetInputLayout(nullptr);
            if (boundRaster!=pass.raster.Get()) ctx.RSSetState(pass.raster.Get());
            break;
        }
        case I::Display: {
            if (!preview) pass.stamp(4);
            ctx.OMSetRenderTargets(1,&target,nullptr);
            ctx.OMSetDepthStencilState(pass.off.Get(),0);
            place(float(x),float(y),unsigned(outputWidth),unsigned(outputHeight));
            const auto& subject=env.speedEffects.subject;
            const float defocus=cam.optics?cam.optics->defocusScale:1.f;
            const bool lens=!preview && !settings.wireframe && settings.depthOfField!=Quality::Off &&
                settings.maximumBlur*defocus>.58f && (cam.optics || settings.aperture>0.f);
            float focus=settings.focusDistance,scalePixels=settings.maximumBlur*settings.aperture;
            if (lens && cam.optics) {
                const auto& optics=*cam.optics;
                const float f=optics.focalLengthMetres;
                focus=std::max(f+.001f,optics.focusDistanceMetres.value_or(focus));
                scalePixels=.5f*f*f*float(height)/(optics.fNumber*(focus-f)*optics.sensorHeightMetres);
            }
            const std::array<Float4,7> resolveOptions{{
                {1.f/float(width),1.f/float(height),float(width),float(height)},
                {std::exp2(settings.exposureCompensation+env.exposureBiasEV),float(settings.toneMapper),settings.bloomThreshold,
                    bloom?env.bloomScale*settings.bloomStrength:0.f},
                {settings.saturation,settings.contrast,settings.antiAliasing==AntiAliasing::FXAA?1.f:0.f,settings.vignette},
                {env.speedEffects.radialBlur,env.speedEffects.vignette,settings.temperature,float(settings.bloom)},
                {subject[0],1.f-subject[1],subject[2],subject[3]},
                {focus,scalePixels*defocus,lens?settings.maximumBlur*scale*defocus:0.f,
                    cam.optics?cam.optics->distanceBlurPixels*defocus*float(height)/1080.f:0.f},
                {reverse.m[10],reverse.m[14],0.f,0.f}
            }};
            ctx.UpdateSubresource(pass.presentation.Get(),0,nullptr,resolveOptions.data(),0,0);
            ctx.PSSetConstantBuffers(2,1,pass.presentation.GetAddressOf());
            ctx.PSSetShaderResources(7,1,hdr.view.GetAddressOf());
            // The scene DSV is detached. Reuse its view, with no copy or extra pass.
            if (lens) ctx.PSSetShaderResources(4,1,depth.view.GetAddressOf());
            // Solar visibility is still evaluated only at the fullscreen vertices.
            const bool solar=bloom && settings.bloomStrength>0.f && env.explicitSunDisc &&
                env.sunIntensity>0.f && sun.y>0.f && dot(sun,cam.direction)>0.f;
            if (solar) {
                ID3D11ShaderResourceView* inputs[]{depth.view.Get(),nullptr,nullptr,hdr.view.Get()};
                ctx.VSSetShaderResources(4,4,inputs);
            }
            ctx.VSSetShader(solar?pass.resolveVertex.Get():pass.fullscreen.Get(),nullptr,0);
            ctx.PSSetShader(pass.resolve.Get(),nullptr,0);
            ctx.Draw(3,0);
            if (solar) ctx.VSSetShaderResources(4,4,empty);
            ctx.PSSetShaderResources(0,UINT(std::size(empty)),empty);
            break;
        }
        default: throw std::logic_error("Invalid DX11 scene pass");
        }
    });
    if (!preview) {
        pass.stamp(5);
        stats.renderWidth=width;
        stats.renderHeight=height;
        stats.postPasses=layer>=InspectionStage::Grade || settings.antiAliasing==AntiAliasing::FXAA?1u:0u;
        stats.bloomPasses=bloom?1u:0u;
        stats.speedEffectsApplied=env.speedEffects.radialBlur>.001f || env.speedEffects.vignette>.001f;
        stats.sceneColorAttachments=1u;
        stats.lightweightRendering=true;
    }
}

TextureId Renderer::createMeshPreviews(int tileWidth,int tileHeight,V3 from,std::span<const MeshPreview> previews) {
    if (tileWidth<16 || tileHeight<16 || tileWidth>512 || tileHeight>512 || previews.empty() || previews.size()>4u ||
        !(length(from)>.001f))
        throw std::invalid_argument("Invalid Direct3D 11 preview atlas");
    const int width=tileWidth*2,height=tileHeight*((int(previews.size())+1)/2);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=UINT(width);
    desc.Height=UINT(height);
    desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=dx11::outputFormat;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    auto& i=*impl;
    dx11::ComPtr<ID3D11Texture2D> texture;
    dx11::require(i.gpu.gpu().CreateTexture2D(&desc,nullptr,texture.GetAddressOf()),"Create preview atlas");
    dx11::ComPtr<ID3D11RenderTargetView> target;
    dx11::require(i.gpu.gpu().CreateRenderTargetView(texture.Get(),nullptr,target.GetAddressOf()),"Create preview target");
    constexpr float clear[]{.038f,.062f,.095f,1.f};
    i.gpu.context().ClearRenderTargetView(target.Get(),clear);
    V3 low{1.e9f,1.e9f,1.e9f},high=low*-1.f;
    for (const auto& preview:previews) for (const auto& draw:preview.parts) {
        const auto box=bounds(i.meshes.at(draw.mesh.value),transform(draw));
        const auto a=box.center-box.halfExtent,b=box.center+box.halfExtent;
        low={std::min(low.x,a.x),std::min(low.y,a.y),std::min(low.z,a.z)};
        high={std::max(high.x,b.x),std::max(high.y,b.y),std::max(high.z,b.z)};
    }
    const auto view=normalized(from);
    const float radius=std::max(.05f,length(high-low)*.5f);
    const auto center=(low+high)*.5f;
    const float fit=std::min(1.f,float(tileWidth)/float(tileHeight));
    const float distance=radius*3.1f/fit;
    const Camera camera{center+view*distance,view*-1.f,42.f,.025f,std::nullopt,distance+radius*2.5f};
    Environment studio;
    studio.skyColor={.10f,.13f,.19f,1};
    studio.groundColor={.19f,.20f,.22f,1};
    studio.sunDirection=normalized(view+V3{-.42f,.6f,.2f});
    studio.sunIntensity=2.7f;
    studio.ambientIntensity=.8f;
    studio.fogDensity=0.f;
    for (unsigned tile=0;tile<previews.size();++tile)
        i.drawScene(previews[tile].parts,camera,studio,target.Get(),tileWidth,tileHeight,
            int(tile%2u)*tileWidth,int(tile/2u)*tileHeight,true);
    i.gpu.context().OMSetRenderTargets(0,nullptr,nullptr);
    return i.addTexture(std::move(texture),width,height,dx11::outputFormat);
}
}
