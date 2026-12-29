#include <array>
#include <string>
#include "jsd/project.hpp"
#include "jpeg_encoder.hpp"
#include <fstream>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <utility>
namespace jsd::project {
namespace {
using Bytes=std::vector<unsigned char>;
uint32_t formatSize(std::size_t n) {
    if (!std::in_range<uint32_t>(n))
        throw std::length_error("Image or model exceeds its 32-bit format limit");
    return static_cast<uint32_t>(n);
}
std::string read(const std::filesystem::path &p){if(std::filesystem::file_size(p)>256*1024*1024)throw std::runtime_error("Model exceeds 256 MiB");std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("Cannot open "+p.string());return {std::istreambuf_iterator<char>(f),{}};}
void u32(Bytes&b,uint32_t n){for(int i=0;i<4;i++)b.push_back((n>>(8*i))&255);}uint32_t get32(const unsigned char*p){return p[0]|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
void be(Bytes&b,uint32_t n){for(int i=3;i>=0;i--)b.push_back((n>>(8*i))&255);}
uint32_t crc(std::span<const unsigned char> bytes) {
    static constexpr auto table=[] {
        std::array<uint32_t,256> entries{};
        for (uint32_t i=0;i<256;++i) {
            uint32_t value=i;
            for (int k=0;k<8;++k)
                value=(value&1u)?(value>>1)^0xedb88320u:value>>1;
            entries[i]=value;
        }
        return entries;
    }();
    uint32_t value=~0u;
    for (auto v:bytes) value=table[(value^v)&255u]^(value>>8);
    return ~value;
}
void chunk(Bytes&out,const char *name,std::span<const unsigned char>b){be(out,formatSize(b.size()));size_t start=out.size();out.insert(out.end(),name,name+4);out.insert(out.end(),b.begin(),b.end());be(out,crc(std::span(out).subspan(start)));}
std::string base64(std::span<const unsigned char> b){static const char*abc="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";std::string out;out.reserve((b.size()+2)/3*4);for(size_t i=0;i<b.size();i+=3){uint32_t v=uint32_t(b[i])<<16;if(i+1<b.size())v|=uint32_t(b[i+1])<<8;if(i+2<b.size())v|=b[i+2];out+=abc[(v>>18)&63];out+=abc[(v>>12)&63];out+=i+1<b.size()?abc[(v>>6)&63]:'=';out+=i+2<b.size()?abc[v&63]:'=';}return out;}
std::filesystem::path assetPath(const std::filesystem::path &parent,std::string name){auto p=std::filesystem::weakly_canonical(parent/name),root=std::filesystem::weakly_canonical(parent);auto a=p.begin();for(auto b=root.begin();b!=root.end();++b,++a)if(a==p.end()||*a!=*b)throw std::runtime_error("Model resource escapes its folder");return p;}
void binaryWrite(const std::filesystem::path&p,const Bytes&b){atomicWrite(p,std::string_view(reinterpret_cast<const char*>(b.data()),b.size()));}
Json gltfJson(const std::filesystem::path &path){auto s=read(path);if(s.size()>=4&&get32((const unsigned char*)s.data())==0x46546c67){if(s.size()<20||get32((const unsigned char*)s.data())!=0x46546c67||get32((const unsigned char*)s.data()+4)!=2||get32((const unsigned char*)s.data()+16)!=0x4e4f534a)throw std::runtime_error("Invalid GLB header");uint32_t n=get32((const unsigned char*)s.data()+12);if(n>s.size()-20)throw std::runtime_error("Truncated GLB");return Json::parse(s.substr(20,n));}return Json::parse(s);}
std::vector<Id> selectedIds(const Document&d,std::span<const Id> ids){if(ids.empty()){std::vector<Id>out;for(auto&o:d.objects)if(o.visible){bool visible=true;for(Id p=o.parent;p;p=d.find(p)->parent)visible&=d.find(p)->visible;if(visible)out.push_back(o.id);}return out;}return {ids.begin(),ids.end()};}
}
Bytes png(const Image& im) {
    if (im.width<1 || im.height<1 || im.rgba.size()!=std::size_t(im.width)*im.height*4u)
        throw std::runtime_error("Invalid RGBA image");
    // Write stored DEFLATE blocks directly into IDAT. Even a 4K readback
    // needs just the input pixels and one output buffer.
    constexpr std::size_t block=65535;
    const auto stride=std::size_t(im.width)*4u;
    const auto rawSize=im.rgba.size()+std::size_t(im.height); // filter byte per scanline
    const auto payload=formatSize(2u+rawSize+5u*((rawSize+block-1)/block)+4u);
    Bytes out{137,80,78,71,13,10,26,10},header;
    out.reserve(std::size_t(payload)+57u); // signature, IHDR, IDAT framing and IEND
    be(header,im.width);
    be(header,im.height);
    header.insert(header.end(),{8,6,0,0,0});
    chunk(out,"IHDR",header);
    be(out,payload);
    const auto chunkBegin=out.size();
    out.insert(out.end(),{'I','D','A','T',0x78,0x01});
    uint64_t a=1,b=0;
    for (std::size_t pos=0;pos<rawSize;) {
        const auto size=std::min(block,rawSize-pos);
        out.push_back(pos+size==rawSize?1:0);
        out.push_back(static_cast<unsigned char>(size));
        out.push_back(static_cast<unsigned char>(size>>8));
        out.push_back(static_cast<unsigned char>(~size));
        out.push_back(static_cast<unsigned char>((~size)>>8));
        const auto begin=out.size();
        const auto end=pos+size;
        while (pos<end) {
            const auto row=pos/(stride+1);
            const auto column=pos%(stride+1);
            if (!column) {
                out.push_back(0);
                ++pos;
                continue;
            }
            const auto n=std::min(end-pos,stride+1-column);
            const auto source=im.rgba.data()+row*stride+column-1;
            out.insert(out.end(),source,source+n);
            pos+=n;
        }
        // 64-bit accumulators are safe for one complete 65535-byte block.
        for (std::size_t i=begin;i<out.size();++i) { a+=out[i]; b+=a; }
        a%=65521u;
        b%=65521u;
    }
    be(out,static_cast<uint32_t>((b<<16)|a));
    be(out,crc(std::span(out).subspan(chunkBegin)));
    chunk(out,"IEND",{});
    return out;
}
void writeJpeg(const Image &im,const std::filesystem::path &path,unsigned quality) {
    binaryWrite(path,jpeg_detail::Encoder{}.encode(im,quality));
}
void writePng(const Image &im,const std::filesystem::path &p){binaryWrite(p,png(im));}
ImportResult importModel(Document &document,const std::filesystem::path &input,const std::filesystem::path &cache){
 auto path=std::filesystem::absolute(input);Document d=document;ImportResult result;auto extension=path.extension().string();std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
 if(extension==".obj"){
  std::istringstream file(read(path));std::string line;std::vector<V3>positions,normals;std::vector<UV>uvs;std::map<std::string,unsigned>materials;unsigned active=0;Id current=0;std::map<std::tuple<int,int,int>,unsigned>vertices;
  auto object=[&]()->Object&{if(!current){current=d.add(Kind::Mesh,path.stem().string());result.ids.push_back(current);}return *d.find(current);};
  auto index=[](int i,size_t count){int n=i>0?i-1:int(count)+i;if(i==0||n<0||n>=int(count))throw std::runtime_error("OBJ index out of bounds");return n;};
  while(std::getline(file,line)){std::istringstream s(line);std::string key;s>>key;if(key=="v"){V3 p;s>>p.x>>p.y>>p.z;if(!s)throw std::runtime_error("Malformed OBJ vertex");positions.push_back(p);}else if(key=="vt"){UV uv;s>>uv.x>>uv.y;if(!s)throw std::runtime_error("Malformed OBJ UV");uvs.push_back(uv);}else if(key=="vn"){V3 n;s>>n.x>>n.y>>n.z;normals.push_back(n);}
   else if(key=="o"||key=="g"){std::string name;std::getline(s>>std::ws,name);if(name.empty())name="Mesh";if(current&&d.find(current)->mesh.faces.empty())d.find(current)->name=name;else{current=d.add(Kind::Mesh,name);result.ids.push_back(current);vertices.clear();}}
   else if(key=="s"){std::string v;s>>v;object().mesh.smooth=v!="off"&&v!="0";}
   else if(key=="mtllib"){std::string name;std::getline(s>>std::ws,name);std::istringstream mtl(read(assetPath(path.parent_path(),name)));Surface *mat=nullptr;while(std::getline(mtl,line)){std::istringstream m(line);m>>key;if(key=="newmtl"){std::getline(m>>std::ws,name);materials[name]=formatSize(d.materials.size());Surface next;next.name=name;d.materials.push_back(next);mat=&d.materials.back();}else if(mat){if(key=="Kd")m>>mat->color.r>>mat->color.g>>mat->color.b;else if(key=="Ke")m>>mat->emissive.r>>mat->emissive.g>>mat->emissive.b;else if(key=="d")m>>mat->color.a;else if(key=="Ns"){float n;m>>n;mat->roughness=std::clamp(std::sqrt(2/std::max(2.f,n+2)),.04f,1.f);}else if(key=="Pr")m>>mat->roughness;else if(key=="Pm")m>>mat->metallic;else if(key=="map_Kd"||key=="map_Bump"||key=="bump"){std::getline(m>>std::ws,name);if(!name.empty()&&name[0]!='-'){auto image=assetPath(path.parent_path(),name);(void)loadImage(image);(key=="map_Kd"?mat->albedo:mat->normal)=image.string();}}}}
   }else if(key=="usemtl"){std::string name;std::getline(s>>std::ws,name);auto it=materials.find(name);active=it==materials.end()?0:it->second;}
   else if(key=="f"){auto &o=object();Face face;face.material=active;std::string token;while(s>>token){if(token[0]=='#')break;std::replace(token.begin(),token.end(),'/',' ');std::istringstream ix(token);int a=0,b=0,c=0;ix>>a; // Read original slashes separately to preserve v//n.
     auto slash1=token.find(' '),slash2=slash1==std::string::npos?std::string::npos:token.find(' ',slash1+1);
     if(slash1!=std::string::npos&&slash1+1<token.size()&&token[slash1+1]!=' ')b=std::stoi(token.substr(slash1+1));
     if(slash2!=std::string::npos&&slash2+1<token.size())c=std::stoi(token.substr(slash2+1));
     int pi=index(a,positions.size()),ti=b?index(b,uvs.size()):-1,ni=c?index(c,normals.size()):-1;auto [it,newVertex]=vertices.try_emplace({pi,ti,ni},formatSize(o.mesh.vertices.size()));if(newVertex)o.mesh.vertices.push_back({positions[pi],ti>=0?uvs[ti]:UV{},Color{},ni>=0?normals[ni]:V3{}});if(ni>=0)o.mesh.smooth=true;face.vertices.push_back(it->second);
    }o.mesh.faces.push_back(std::move(face));if(o.mesh.vertices.size()>1000000)throw std::runtime_error("OBJ vertex limit exceeded");}
  }
  std::erase_if(d.objects,[&](auto &o){return std::find(result.ids.begin(),result.ids.end(),o.id)!=result.ids.end()&&o.mesh.faces.empty();});std::erase_if(result.ids,[&](Id id){return !d.find(id);});
 }else if(extension==".gltf"||extension==".glb"){
  auto asset=loadGltf(path);auto source=gltfJson(path);const auto materialBase=formatSize(d.materials.size());std::vector<std::string>images;
  std::filesystem::create_directories(cache);for(size_t i=0;i<asset.images.size();i++){auto bytes=png(asset.images[i]);uint64_t hash=1469598103934665603ull;for(auto b:bytes)hash=(hash^b)*1099511628211ull;auto file=std::filesystem::absolute(cache)/(std::to_string(hash)+".png");binaryWrite(file,bytes);images.push_back(file.string());}
  for(size_t i=0;i<asset.materials.size();i++){auto &a=asset.materials[i];Surface m;m.name=source.contains("materials")&&i<source["materials"].size()?source["materials"][i].value("name","Imported material "+std::to_string(i)):"Imported material";auto &r=a.material;m.color=r.albedo;m.roughness=std::clamp(r.roughness,.04f,1.f);m.metallic=r.metallic;m.emissive=r.emissive;m.doubleSided=r.doubleSided;m.alphaMode=int(r.alphaMode);m.normalScale=r.normalScale;
   auto image=[&](int n){return n>=0?images.at(n):std::string{};};m.albedo=image(a.albedo);m.normal=image(a.normal);m.orm=image(a.orm);m.emissiveMap=image(a.emissive);
   if(source.contains("materials")&&i<source["materials"].size()){
    auto sm=source["materials"][i];auto extensions=sm.value("extensions",Json::object());
    if(extensions.contains("KHR_materials_emissive_strength")){m.emission=extensions["KHR_materials_emissive_strength"].value("emissiveStrength",1.f);auto factor=sm.value("emissiveFactor",std::vector<float>{0,0,0});m.emissive={factor.at(0),factor.at(1),factor.at(2),1};}
    if(extensions.contains("KHR_materials_clearcoat"))m.clearcoat=extensions["KHR_materials_clearcoat"].value("clearcoatFactor",0.f);
    if(sm.contains("occlusionTexture")&&source.contains("textures")){
     unsigned tex=sm["occlusionTexture"]["index"];unsigned imageIndex=source["textures"].at(tex).at("source");auto &occlusion=asset.images.at(imageIndex);
     Image packed=a.orm>=0?asset.images.at(a.orm):Image{occlusion.width,occlusion.height,4,std::vector<unsigned char>(size_t(occlusion.width)*occlusion.height*4,255)};
     for(int y=0;y<packed.height;y++)for(int x=0;x<packed.width;x++)packed.rgba[(size_t(y)*packed.width+x)*4]=occlusion.rgba[(size_t(y*occlusion.height/packed.height)*occlusion.width+x*occlusion.width/packed.width)*4];
     auto packedBytes=png(packed);uint64_t packedHash=1469598103934665603ull;for(auto b:packedBytes)packedHash=(packedHash^b)*1099511628211ull;auto file=std::filesystem::absolute(cache)/(std::to_string(packedHash)+".png");binaryWrite(file,packedBytes);m.orm=file.string();
    }
   }
   d.materials.push_back(m);
  }
  if(d.materials.empty()) d.materials.emplace_back();
  auto bind=sampleAnimation(asset,-1,0,false);std::vector<Id>nodes;for(size_t i=0;i<asset.nodes.size();i++){std::string name=source.contains("nodes")&&i<source["nodes"].size()?source["nodes"][i].value("name","Node "+std::to_string(i)):"Node "+std::to_string(i);Id id=d.add(asset.nodes[i].meshes.empty()?Kind::Empty:Kind::Mesh,name);nodes.push_back(id);result.ids.push_back(id);}
  bool rigged=false;
  for(size_t i=0;i<asset.nodes.size();i++){auto &n=asset.nodes[i];auto *o=d.find(nodes[i]);o->parent=n.parent>=0?nodes.at(n.parent):0;o->transform=decompose(n.local);if(!n.matrixTransform){o->transform={n.translation,euler(n.rotation),n.scale,n.rotation};}o->mesh.smooth=true;
   for(int mesh:n.meshes){const auto &m=asset.meshes.at(mesh);std::vector<gfx::Vertex>vertices=m.vertices;if(n.skin>=0&&!m.weights.empty()){rigged=true;const auto &skin=asset.skins.at(n.skin);std::vector<Mat4>palette;for(size_t k=0;k<skin.joints.size();k++)palette.push_back(rf::inverse(bind[i])*bind.at(skin.joints[k])*skin.inverseBind[k]);vertices=skinMesh(m,palette);}
    if(vertices.size()>1000000||o->mesh.vertices.size()>1000000-vertices.size())throw std::runtime_error("Imported mesh vertex limit exceeded");const auto offset=formatSize(o->mesh.vertices.size());for(auto &v:vertices)o->mesh.vertices.push_back({v.p,{v.u,v.v},v.c,v.n});for(unsigned k=0;k+2<vertices.size();k+=3)o->mesh.faces.push_back({{offset+k,offset+k+1,offset+k+2},m.material>=0?materialBase+m.material:0});
   }
   if(source.contains("nodes")&&i<source["nodes"].size()){auto &node=source["nodes"][i];
    if(node.contains("camera")){auto c=source.at("cameras").at(node["camera"].get<unsigned>());o->kind=Kind::Camera;if(c.value("type","perspective")=="perspective")o->cameraFov=c.at("perspective").at("yfov").get<float>()*180/rf::pi;else result.warnings.push_back("Orthographic camera imported as perspective.");}
   }
  }
  for(const auto& instance:asset.lights) {
   const auto& l=instance.light;
   const auto kind=l.type==gfx::LightType::Directional?Kind::DirectionalLight:
                   l.type==gfx::LightType::Spot?Kind::SpotLight:Kind::PointLight;
   const auto parent=nodes.at(instance.node);
   auto* o=d.find(parent);
   if(o->kind!=Kind::Empty) {
    auto id=d.add(kind,instance.name.empty()?"Punctual light":instance.name);
    result.ids.push_back(id);
    o=d.find(id);
    o->parent=parent;
   } else o->kind=kind;
   o->components["khrPunctual"]=true;
   o->components["punctualName"]=instance.name;
   if(!instance.extras.empty()) o->components["punctualExtras"]=Json::parse(instance.extras);
   o->lightColor=l.color;
   o->lumens=l.intensity; // Native photometric units for imported lights.
   o->lightRange=l.radius;
   o->innerCone=l.innerCone;
   o->outerCone=l.outerCone;
  }
  if(rigged)result.warnings.push_back("Skeletal skin baked at bind pose. Bone/skin authoring is not supported; source file is untouched.");
  if(!asset.animations.empty()&&!rigged){auto &clip=asset.animations.front();std::map<int,std::set<float>>times;for(auto &track:clip.tracks)for(auto time:track.times)times[track.node].insert(time);for(auto &[node,keys]:times)for(float time:keys){auto pose=sampleAnimation(asset,0,time,false);auto local=asset.nodes[node].parent>=0?rf::inverse(pose[asset.nodes[node].parent])*pose[node]:pose[node];d.find(nodes[node])->motion.keys.push_back({time,decompose(local),1});}d.duration=std::max(d.duration,clip.duration);if(asset.animations.size()>1)result.warnings.push_back("Imported the first node-animation clip; other clips remain in the source model.");}
 }else throw std::runtime_error("Supported model formats: OBJ, glTF 2.0 and GLB");
 if(result.ids.empty())throw std::runtime_error("Model contains no editable objects");d.validate();d.revision=document.revision+1;document=std::move(d);return result;
}
void exportModel(const Document&d,const std::filesystem::path &path,std::span<const Id> selected,bool modifiers){
 d.validate();auto ids=selectedIds(d,selected);if(ids.empty())throw std::runtime_error("Nothing to export");auto ext=path.extension().string();std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});auto world=d.world();std::set<Id>included(ids.begin(),ids.end());
 if(ext==".obj"){
  std::ostringstream out,mtl;out<<std::setprecision(9)<<"# JSD Studio / metres, Y up\nmtllib "<<path.stem().string()<<".mtl\n";size_t offset=1;
  auto textureDir=path.parent_path()/(path.stem().string()+"_textures");for(size_t i=0;i<d.materials.size();i++){auto &m=d.materials[i];mtl<<"newmtl material_"<<i<<"\nKd "<<m.color.r<<' '<<m.color.g<<' '<<m.color.b<<"\nd "<<m.color.a<<"\nPr "<<m.roughness<<"\nPm "<<m.metallic<<"\nKe "<<m.emissive.r*m.emission<<' '<<m.emissive.g*m.emission<<' '<<m.emissive.b*m.emission<<"\n";for(auto [label,name]:std::array<std::pair<const char*,std::string>,2>{{{"map_Kd",m.albedo},{"map_Bump",m.normal}}})if(!name.empty()){auto file=textureDir/("material_"+std::to_string(i)+(std::string(label)=="map_Kd"?"_base.png":"_normal.png"));writePng(loadImage(name),file);mtl<<label<<' '<<textureDir.filename().string()<<'/'<<file.filename().string()<<'\n';}}
  for(Id id:ids){auto *o=d.find(id);if(!o||o->kind!=Kind::Mesh)continue;auto m=modifiers?evaluated(*o):geometry(*o);auto tris=triangles(m);out<<"o "<<o->name<<'\n';for(auto &[material,verts]:tris){out<<"usemtl material_"<<material<<'\n';auto transform=world.at(id),normal=rf::inverse(transform);for(auto &v:verts){auto p=rf::transformPoint(transform,v.p);out<<"v "<<p.x<<' '<<p.y<<' '<<p.z<<'\n';}for(auto &v:verts)out<<"vt "<<v.u<<' '<<v.v<<'\n';for(auto &v:verts){V3 n=rf::normalized({normal.m[0]*v.n.x+normal.m[1]*v.n.y+normal.m[2]*v.n.z,normal.m[4]*v.n.x+normal.m[5]*v.n.y+normal.m[6]*v.n.z,normal.m[8]*v.n.x+normal.m[9]*v.n.y+normal.m[10]*v.n.z});out<<"vn "<<n.x<<' '<<n.y<<' '<<n.z<<'\n';}for(size_t i=0;i<verts.size();i+=3){out<<"f";for(int k=0;k<3;k++){size_t n=offset+i+k;out<<' '<<n<<'/'<<n<<'/'<<n;}out<<'\n';}offset+=verts.size();}}
  auto materialPath=path;materialPath.replace_extension(".mtl");atomicWrite(materialPath,mtl.str());atomicWrite(path,out.str());return;
 }
 if(ext!=".gltf"&&ext!=".glb")throw std::runtime_error("Export extension must be .obj, .gltf or .glb");bool binary=ext==".glb";Bytes buffer;
 Json j={{"asset",{{"version","2.0"},{"generator","JSD Studio 1.0"}}},{"scene",0},{"scenes",Json::array({{{"nodes",Json::array()}}})},{"nodes",Json::array()},{"meshes",Json::array()},{"materials",Json::array()},{"accessors",Json::array()},{"bufferViews",Json::array()}};
 auto view=[&](const void *p,size_t count,int target=0){while(buffer.size()%4)buffer.push_back(0);const auto index=j["bufferViews"].size();Json v={{"buffer",0},{"byteOffset",buffer.size()},{"byteLength",count}};if(target)v["target"]=target;j["bufferViews"].push_back(v);auto b=(const unsigned char*)p;buffer.insert(buffer.end(),b,b+count);return index;};
 auto accessor=[&](const std::vector<float>&data,int components,const char *type,bool position=false){const auto index=j["accessors"].size();Json a={{"bufferView",view(data.data(),data.size()*sizeof(float),34962)},{"componentType",5126},{"count",data.size()/components},{"type",type}};if(position&&!data.empty()){std::vector<float>lo(components,1e30f),hi(components,-1e30f);for(size_t i=0;i<data.size();i++){lo[i%components]=std::min(lo[i%components],data[i]);hi[i%components]=std::max(hi[i%components],data[i]);}a["min"]=lo;a["max"]=hi;}j["accessors"].push_back(a);return index;};
 auto texture=[&](const std::string &file){auto bytes=png(loadImage(file));const auto image=j.value("images",Json::array()).size();Json im;if(binary){im={{"bufferView",view(bytes.data(),bytes.size())},{"mimeType","image/png"}};}else im={{"uri","data:image/png;base64,"+base64(bytes)}};j["images"].push_back(im);const auto tex=j.value("textures",Json::array()).size();j["textures"].push_back({{"source",image}});return Json{{"index",tex}};};
 for(auto &m:d.materials){Json pbr={{"baseColorFactor",{m.color.r,m.color.g,m.color.b,m.color.a}},{"roughnessFactor",m.roughness},{"metallicFactor",m.metallic}};if(!m.albedo.empty())pbr["baseColorTexture"]=texture(m.albedo);if(!m.orm.empty())pbr["metallicRoughnessTexture"]=texture(m.orm);Json a={{"name",m.name},{"pbrMetallicRoughness",pbr},{"emissiveFactor",{m.emissive.r*m.emission,m.emissive.g*m.emission,m.emissive.b*m.emission}},{"doubleSided",m.doubleSided}};
  float emissionPeak=std::max({1.f,m.emissive.r*m.emission,m.emissive.g*m.emission,m.emissive.b*m.emission});
  if(emissionPeak>1){a["emissiveFactor"]={m.emissive.r*m.emission/emissionPeak,m.emissive.g*m.emission/emissionPeak,m.emissive.b*m.emission/emissionPeak};a["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"]=emissionPeak;if(!j.contains("extensionsUsed"))j["extensionsUsed"]=Json::array();if(std::find(j["extensionsUsed"].begin(),j["extensionsUsed"].end(),"KHR_materials_emissive_strength")==j["extensionsUsed"].end())j["extensionsUsed"].push_back("KHR_materials_emissive_strength");}
  if(m.clearcoat>0){a["extensions"]["KHR_materials_clearcoat"]["clearcoatFactor"]=m.clearcoat;a["extensions"]["KHR_materials_clearcoat"]["clearcoatRoughnessFactor"]=.18f;if(!j.contains("extensionsUsed"))j["extensionsUsed"]=Json::array();if(std::find(j["extensionsUsed"].begin(),j["extensionsUsed"].end(),"KHR_materials_clearcoat")==j["extensionsUsed"].end())j["extensionsUsed"].push_back("KHR_materials_clearcoat");}
  if(!m.orm.empty())a["occlusionTexture"]=a["pbrMetallicRoughness"]["metallicRoughnessTexture"];
  if(!m.normal.empty()){a["normalTexture"]=texture(m.normal);a["normalTexture"]["scale"]=m.normalScale;}if(!m.emissiveMap.empty())a["emissiveTexture"]=texture(m.emissiveMap);if(m.alphaMode==1){a["alphaMode"]="MASK";a["alphaCutoff"]=.5;}else if(m.alphaMode>=2)a["alphaMode"]="BLEND";j["materials"].push_back(a);
 }
 std::map<Id,std::size_t>nodeIndex;for(Id id:ids)if(d.find(id)){nodeIndex[id]=j["nodes"].size();j["nodes"].push_back(Json::object());}
 for(auto [id,index]:nodeIndex){const auto &o=*d.find(id);Json node={{"name",o.name}};bool parentIncluded=included.contains(o.parent);Transform t=parentIncluded?o.transform:decompose(world.at(id));auto q=orientation(t);node["translation"]={t.position.x,t.position.y,t.position.z};node["rotation"]={q.x,q.y,q.z,q.w};node["scale"]={t.scale.x,t.scale.y,t.scale.z};if(parentIncluded)j["nodes"][nodeIndex.at(o.parent)]["children"].push_back(index);else j["scenes"][0]["nodes"].push_back(index);
  if(o.kind==Kind::Mesh){Mesh mesh=modifiers?evaluated(o):geometry(o);Json primitives=Json::array();for(auto &[material,vertices]:triangles(mesh)){std::vector<float>position,normal,uv,color;for(auto &v:vertices){position.insert(position.end(),{v.p.x,v.p.y,v.p.z});normal.insert(normal.end(),{v.n.x,v.n.y,v.n.z});uv.insert(uv.end(),{v.u*d.materials.at(material).textureScale,v.v*d.materials.at(material).textureScale});color.insert(color.end(),{v.c.r,v.c.g,v.c.b,v.c.a});}primitives.push_back({{"attributes",{{"POSITION",accessor(position,3,"VEC3",true)},{"NORMAL",accessor(normal,3,"VEC3")},{"TEXCOORD_0",accessor(uv,2,"VEC2")},{"COLOR_0",accessor(color,4,"VEC4")}}},{"mode",4},{"material",material}});}if(!primitives.empty()){node["mesh"]=j["meshes"].size();j["meshes"].push_back({{"name",o.name},{"primitives",primitives}});}}
  if(o.kind==Kind::PointLight||o.kind==Kind::SpotLight||o.kind==Kind::DirectionalLight){if(!j.contains("extensionsUsed"))j["extensionsUsed"]=Json::array();if(std::find(j["extensionsUsed"].begin(),j["extensionsUsed"].end(),"KHR_lights_punctual")==j["extensionsUsed"].end())j["extensionsUsed"].push_back("KHR_lights_punctual");auto &lights=j["extensions"]["KHR_lights_punctual"]["lights"];const auto li=lights.is_array()?lights.size():0;
   const bool directional=o.kind==Kind::DirectionalLight;
   const bool native=directional||o.components.value("khrPunctual",false)||o.components.value("photometricCandela",false);
   Json light={{"name",o.components.value("punctualName",o.name)},
     {"type",directional?"directional":o.kind==Kind::PointLight?"point":"spot"},
     {"color",{o.lightColor.r,o.lightColor.g,o.lightColor.b}},{"intensity",o.lumens}};
   if(!directional && o.lightRange>0) light["range"]=o.lightRange;
   if(o.kind==Kind::SpotLight) light["spot"]={{"innerConeAngle",o.innerCone},{"outerConeAngle",o.outerCone}};
   if(o.components.contains("punctualExtras")) node["extras"]=o.components["punctualExtras"];
   if(!native) {
    float peak=std::max({o.lightColor.r,o.lightColor.g,o.lightColor.b,.0001f});
    float luma=std::max(.0001f,.2126f*o.lightColor.r+.7152f*o.lightColor.g+.0722f*o.lightColor.b);
    light["color"]={o.lightColor.r/peak,o.lightColor.g/peak,o.lightColor.b/peak};
    light["intensity"]=(o.kind==Kind::PointLight?gfx::pointCandela(o.lumens):
                            gfx::spotCandela(o.lumens,o.innerCone,o.outerCone))*peak/luma;
   }
  lights.push_back(light);node["extensions"]["KHR_lights_punctual"]["light"]=li;}
  if(o.kind==Kind::Camera){const auto ci=j.value("cameras",Json::array()).size();j["cameras"].push_back({{"type","perspective"},{"perspective",{{"yfov",o.cameraFov*rf::pi/180},{"znear",.05f},{"zfar",1000}}}});node["camera"]=ci;}
  // Children may have already been attached to this node.
  if(j["nodes"][index].contains("children"))node["children"]=j["nodes"][index]["children"];j["nodes"][index]=node;
 }
 Json animation={{"name","Editor movement"},{"samplers",Json::array()},{"channels",Json::array()}};
 for(auto [id,index]:nodeIndex){const auto&o=*d.find(id);if(motionKeys(o).empty()&&o.motion.behavior==Behavior::None)continue;std::vector<float>times;unsigned count=std::min(18000u,unsigned(std::ceil(d.duration*d.fps)));for(unsigned f=0;f<=count;f++)times.push_back(std::min(d.duration,static_cast<float>(f)/d.fps));std::vector<float>p,r,s;for(float time:times){auto pose=evaluate(o,time);Mat4 local=matrix(pose);if(!included.contains(o.parent)&&o.parent){auto full=d.world(time,true);local=full.at(id);pose=decompose(local);}auto q=orientation(pose);p.insert(p.end(),{pose.position.x,pose.position.y,pose.position.z});r.insert(r.end(),{q.x,q.y,q.z,q.w});s.insert(s.end(),{pose.scale.x,pose.scale.y,pose.scale.z});}const auto timeAccessor=accessor(times,1,"SCALAR",true);for(auto [name,data,components,type]:std::array<std::tuple<const char*,std::vector<float>*,int,const char*>,3>{{{"translation",&p,3,"VEC3"},{"rotation",&r,4,"VEC4"},{"scale",&s,3,"VEC3"}}}){const auto sampler=animation["samplers"].size();animation["samplers"].push_back({{"input",timeAccessor},{"output",accessor(*data,components,type)},{"interpolation","LINEAR"}});animation["channels"].push_back({{"sampler",sampler},{"target",{{"node",index},{"path",name}}}});}}
 if(!animation["channels"].empty())j["animations"]=Json::array({animation});
 // Light-only scenes have no meshes, accessors or vertex buffers.
 for(const auto* key:{"meshes","accessors","bufferViews","images","textures","samplers"})
  if(j.contains(key) && j[key].empty()) j.erase(key);
 while(buffer.size()%4)buffer.push_back(0);if(buffer.empty())buffer.push_back(0);while(buffer.size()%4)buffer.push_back(0);j["buffers"]=Json::array({{{"byteLength",buffer.size()}}});if(!binary){j["buffers"][0]["uri"]="data:application/octet-stream;base64,"+base64(buffer);atomicWrite(path,j.dump(2));}else{std::string header=j.dump();while(header.size()%4)header+=' ';Bytes out;u32(out,0x46546c67);u32(out,2);u32(out,formatSize(28+header.size()+buffer.size()));u32(out,formatSize(header.size()));u32(out,0x4e4f534a);out.insert(out.end(),header.begin(),header.end());u32(out,formatSize(buffer.size()));u32(out,0x004e4942);out.insert(out.end(),buffer.begin(),buffer.end());binaryWrite(path,out);}
}
}
