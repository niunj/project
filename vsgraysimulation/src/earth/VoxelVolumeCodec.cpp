#include "VoxelTerrain.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <zlib.h>
namespace vsgraysim::earth {
namespace {
// A district can contain millions of patch vertices. Decode CBOR directly
// into the existing surface records instead of allocating a JSON array for
// every vertex, retaining the same archive layout and validation.
class SourcePatchReader : public nlohmann::json_sax<nlohmann::json> {
public:
    explicit SourcePatchReader(VoxelSurfaceAppearance& appearance)
        : appearance_(appearance) {}

    bool start_array(size_t size) override {
        switch (depth_) {
        case 0:
            if (size == 0 || size > 1'300'000) return false;
            appearance_.patches.reserve(size);
            break;
        case 1:
            if (size != 2) return false;
            patch_ = {};
            hasCell_ = false;
            break;
        case 2:
            if (!hasCell_ || !patch_.vertices.empty() || size < 3 || size > 9) return false;
            patch_.vertices.reserve(size);
            break;
        case 3:
            if (size != vertex_.size() || ++vertexCount_ > 3'900'000) return false;
            component_ = 0;
            break;
        default:
            return false;
        }
        ++depth_;
        return true;
    }

    bool end_array() override {
        switch (depth_) {
        case 4: {
            if (component_ != vertex_.size()) return false;
            VoxelSurfaceAppearance::SurfaceVertex vertex{{vertex_[0],vertex_[1],vertex_[2]},
                {float(vertex_[3]),float(vertex_[4]),float(vertex_[5])},{float(vertex_[6]),float(vertex_[7])}};
            for (int axis=0;axis<3;++axis)
                if (vertex.position[axis] < cellLow_[axis]-appearance_.cellSize*1e-9 ||
                    vertex.position[axis] > cellLow_[axis]+appearance_.cellSize*(1+1e-9)) return false;
            const auto normalLength=glm::length(vertex.normal);
            if (!std::isfinite(normalLength) || std::abs(normalLength-1)>1e-4 ||
                vertex.uv.x<0 || vertex.uv.x>1 || vertex.uv.y<0 || vertex.uv.y>1) return false;
            patch_.vertices.push_back(vertex);
            break;
        }
        case 3:
            if (patch_.vertices.size()<3 || patch_.vertices.size()>9) return false;
            break;
        case 2:
            if (patch_.vertices.size()<3) return false;
            appearance_.patches.push_back(std::move(patch_));
            break;
        case 1:
            if (appearance_.patches.empty()) return false;
            break;
        default:
            return false;
        }
        --depth_;
        return true;
    }

    bool number_integer(number_integer_t value) override { return numeric(double(value),true); }
    bool number_unsigned(number_unsigned_t value) override { return numeric(double(value),true); }
    bool number_float(number_float_t value,const string_t&) override { return numeric(value,false); }
    bool null() override { return false; }
    bool boolean(bool) override { return false; }
    bool string(string_t&) override { return false; }
    bool binary(binary_t&) override { return false; }
    bool start_object(size_t) override { return false; }
    bool key(string_t&) override { return false; }
    bool end_object() override { return false; }
    bool parse_error(size_t,const std::string&,const nlohmann::detail::exception&) override { return false; }

private:
    bool numeric(double value,bool integer) {
        if (depth_==2 && integer && !hasCell_) {
            if (value<0 || value>=appearance_.originalOccupancy.size()) return false;
            const auto cell=uint32_t(value);
            if (!appearance_.originalOccupancy[cell] ||
                (!appearance_.patches.empty() && cell<appearance_.patches.back().cell)) return false;
            patch_.cell=cell;
            hasCell_=true;
            const auto nx=uint32_t(appearance_.dimensions[0]);
            const auto ny=uint32_t(appearance_.dimensions[1]);
            cellLow_=appearance_.origin+glm::dvec3(cell%nx,cell/nx%ny,cell/(size_t(nx)*ny))*appearance_.cellSize;
            return true;
        }
        if (depth_!=4 || component_>=vertex_.size() || !std::isfinite(value)) return false;
        vertex_[component_++]=value;
        return true;
    }

    VoxelSurfaceAppearance& appearance_;
    VoxelSurfaceAppearance::SurfacePatch patch_;
    glm::dvec3 cellLow_;
    std::array<double,8> vertex_{};
    size_t component_=0,vertexCount_=0;
    int depth_=0;
    bool hasCell_=false;
};
}

std::size_t VoxelTerrain::occupiedCount() const {return occupied_count_;}
nlohmann::json VoxelTerrain::encodeVolume(bool includeAppearance) const {
    auto runs=nlohmann::json::array();
    occupied_.visitRuns([&](size_t first,size_t length,bool){runs.push_back({first,length});});
    nlohmann::json result={{"format","voxel-volume-rle-v1"},{"dimensions",{columns_x_,layers_,columns_z_}},
        {"origin_m",{min_x,base_y_,min_z}},{"cell_size_m",resolution_m},{"occupied_runs",runs},
        {"revision",revision}};
    if(includeAppearance&&appearance_)result["surface_appearance"]=encodeVoxelSurfaceAppearance(*appearance_);
    return result;
}
nlohmann::json encodeVoxelSurfaceAppearance(const VoxelSurfaceAppearance& a) {
    nlohmann::json result;
    const char* digits="0123456789abcdef";
    // A sector can have hundreds of individually small facade atlases.
    // The colour fallback costs two hex digits per byte, so compress even
    // modest pages when this saves at least 10%. Other channels can use RLE.
    const auto packAtlas=[](const std::vector<uint8_t>& pixels,bool colour=false)->std::vector<uint8_t> {
        if(pixels.size()<=(colour?16*1024:4*1024*1024))return {};
        uLongf length=compressBound(pixels.size());
        std::vector<uint8_t> packed(length);
        if(compress2(packed.data(),&length,pixels.data(),pixels.size(),1)!=Z_OK||
           length>=(colour?pixels.size()*9/10:pixels.size()/2))
            return {};
        packed.resize(length);
        return packed;
    };
    const auto toHex=[&](const std::vector<uint8_t>& bytes){
        std::string hex(bytes.size()*2,'0');
        for(size_t i=0;i<bytes.size();++i){hex[2*i]=digits[bytes[i]>>4];hex[2*i+1]=digits[bytes[i]&15];}
        return hex;
    };
    const auto packedColour=packAtlas(a.rgba,true);
    auto faces=nlohmann::json::array();for(const auto& [key,tile]:a.faceTiles)faces.push_back({key,tile});
    auto corners=nlohmann::json::array();for(const auto& [key,c]:a.corners)corners.push_back({key,c.position.x,c.position.y,c.position.z,c.normal.x,c.normal.y,c.normal.z});
    auto pixelRuns=[](const std::vector<uint8_t>& pixels){auto runs=nlohmann::json::array();for(size_t i=0;i<pixels.size();) {size_t end=i+4;while(end<pixels.size()&&std::equal(pixels.begin()+i,pixels.begin()+i+4,pixels.begin()+end))end+=4;runs.push_back({(end-i)/4,pixels[i],pixels[i+1],pixels[i+2],pixels[i+3]});i=end;}return runs;};
    result={{"origin_m",{a.origin.x,a.origin.y,a.origin.z}},{"dimensions",a.dimensions},{"cell_size_m",a.cellSize},
        {"width",a.width},{"height",a.height},{"face_tiles",faces}};
    if(a.atlasTileTexels)result["atlas_tile_texels"]=a.atlasTileTexels;
    result[packedColour.empty()?"rgba_hex":"rgba_zlib_hex"]=
        toHex(packedColour.empty()?a.rgba:packedColour);
    if(!corners.empty())result["corners"]=corners;
    if(!a.mr_rgba.empty())result["mr_runs"]=pixelRuns(a.mr_rgba);
    if(!a.normal_rgba.empty()){
        const auto packed=packAtlas(a.normal_rgba);
        if(packed.empty())result["normal_runs"]=pixelRuns(a.normal_rgba);
        else result["normal_zlib_hex"]=toHex(packed);
    }
    if(!a.emissive_rgba.empty()) {
        if(a.hdrEmission){
            const auto packed=packAtlas(a.emissive_rgba);
            result[packed.empty()?"emissive_rgb9e5_hex":"emissive_rgb9e5_zlib_hex"]=
                toHex(packed.empty()?a.emissive_rgba:packed);
        }else result["emissive_runs"]=pixelRuns(a.emissive_rgba);
    }
    if(a.detailed()){
        if(!a.flatFaceCells.empty()){
            auto runs=nlohmann::json::array();
            for(size_t i=0;i<a.flatFaceCells.size();){
                if(!a.flatFaceCells[i]){++i;continue;}
                size_t end=i+1;
                while(end<a.flatFaceCells.size()&&a.flatFaceCells[end])++end;
                runs.push_back({i,end-i});i=end;
            }
            result["flat_face_runs"]=std::move(runs);
        }
        auto original=nlohmann::json::array();for(size_t i=0;i<a.originalOccupancy.size();){if(!a.originalOccupancy[i]){++i;continue;}size_t end=i+1;while(end<a.originalOccupancy.size()&&a.originalOccupancy[end])++end;original.push_back({i,end-i});i=end;}
        auto patches=nlohmann::json::array();for(const auto& p:a.patches){auto vertices=nlohmann::json::array();for(const auto& v:p.vertices)vertices.push_back({v.position.x,v.position.y,v.position.z,v.normal.x,v.normal.y,v.normal.z,v.uv.x,v.uv.y});patches.push_back({p.cell,std::move(vertices)});}
        result["source_occupied_runs"]=std::move(original);
        auto raw=nlohmann::json::to_cbor(patches);if(raw.size()>256ULL*1024*1024)throw std::runtime_error("source patch archive exceeds 256 MiB decoded geometry budget");uLongf length=compressBound(raw.size());std::vector<uint8_t> compressed(length);if(compress2(compressed.data(),&length,raw.data(),raw.size(),1)!=Z_OK)throw std::runtime_error("source patch compression failed");compressed.resize(length);std::string packed(length*2,'0');for(size_t i=0;i<length;++i){packed[2*i]=digits[compressed[i]>>4];packed[2*i+1]=digits[compressed[i]&15];}
        result["source_patches_zlib_cbor"]={{"raw_bytes",raw.size()},{"hex",std::move(packed)}};
    }
    return result;
}
std::shared_ptr<VoxelTerrain> VoxelTerrain::decodeVolume(const nlohmann::json& json, std::shared_ptr<const VoxelSurfaceAppearance> appearance) {
    if(json.at("format")!="voxel-volume-rle-v1")throw std::invalid_argument("unsupported voxel volume format");
    const auto& dims=json.at("dimensions");const auto& origin=json.at("origin_m");
    if(!dims.is_array()||dims.size()!=3||!origin.is_array()||origin.size()!=3)
        throw std::invalid_argument("invalid volume dimensions/origin");
    size_t volume=1;int n[3];glm::dvec3 base;
    for(int a=0;a<3;++a) {
        if(!dims[a].is_number_integer()||dims[a].get<double>()<1||dims[a].get<double>()>voxel::maxCells)
            throw std::invalid_argument("invalid volume dimension");
        n[a]=dims[a].get<int>();if(volume>voxel::maxCells/size_t(n[a]))throw std::invalid_argument("volume exceeds 4M cells");
        volume*=n[a];base[a]=origin[a].get<double>();
    }
    const auto& runs=json.at("occupied_runs");if(!runs.is_array()||runs.size()>volume)
        throw std::invalid_argument("invalid volume runs");
    voxel::Occupancy occupied(volume);size_t previousEnd=0;bool first=true;
    for(const auto& run:runs) {
        if(!run.is_array()||run.size()!=2||!run[0].is_number_integer()||!run[1].is_number_integer()||
           run[0].get<double>()<0||run[1].get<double>()<1||run[0].get<double>()>volume||run[1].get<double>()>volume)
            throw std::invalid_argument("invalid occupied run");
        const auto start=run[0].get<size_t>(),count=run[1].get<size_t>();
        if(start>volume-count||(!first&&start<=previousEnd))throw std::invalid_argument("noncanonical or overlapping volume runs");
        occupied.fill(start,count,true);previousEnd=start+count;first=false;
    }
    const voxel::Grid grid(base,json.at("cell_size_m").get<double>(),{n[0],n[1],n[2]});
    if(json.contains("surface_appearance")) {
        if(appearance)throw std::invalid_argument("ambiguous target surface appearance");
        appearance=decodeVoxelSurfaceAppearance(json.at("surface_appearance"),grid.cellSize());
    }
    if(appearance&&appearance->cellSize!=grid.cellSize())
        throw std::invalid_argument("shared surface resolution mismatch");
    auto result=fromPages(grid,std::move(occupied),false,std::move(appearance));
    if(json.contains("revision")) {
        const auto& r=json.at("revision");if(!r.is_number_integer()||r.get<double>()<0||r.get<double>()>1e12)
            throw std::invalid_argument("invalid volume revision");
        result->revision=r.get<uint64_t>();
    }
    return result;
}
std::shared_ptr<const VoxelSurfaceAppearance> decodeVoxelSurfaceAppearance(const nlohmann::json& encoded, double cellSize) {
    auto a=std::make_shared<VoxelSurfaceAppearance>();
    a->origin={encoded.at("origin_m").at(0).get<double>(),encoded.at("origin_m").at(1).get<double>(),encoded.at("origin_m").at(2).get<double>()};
    a->dimensions=encoded.at("dimensions").get<std::array<int,3>>();a->cellSize=encoded.at("cell_size_m").get<double>();
    a->width=encoded.at("width").get<uint32_t>();a->height=encoded.at("height").get<uint32_t>();
    if(!a->width||!a->height||uint64_t(a->width)*a->height>16'777'216||!std::isfinite(a->cellSize)||a->cellSize<=0||a->cellSize!=cellSize)throw std::invalid_argument("invalid target appearance atlas");
    if(const auto tile=encoded.find("atlas_tile_texels");tile!=encoded.end()){
        if(!tile->is_number_integer()||*tile<4||*tile>VoxelSurfaceAppearance::maxSourceTileSize)
            throw std::invalid_argument("invalid target atlas tile size");
        a->atlasTileTexels=tile->get<uint32_t>();
        if(a->width%a->atlasTileTexels||a->height%a->atlasTileTexels)
            throw std::invalid_argument("unaligned target atlas tiles");
    }
    size_t cells=1;for(int axis=0;axis<3;++axis){if(!std::isfinite(a->origin[axis])||a->dimensions[axis]<1||a->dimensions[axis]>4'000'000||cells>4'000'000ULL/a->dimensions[axis])throw std::invalid_argument("invalid target appearance chart");cells*=a->dimensions[axis];}
    const bool compressedColour=encoded.contains("rgba_zlib_hex");if(compressedColour&&encoded.contains("rgba_hex"))throw std::invalid_argument("ambiguous colour atlas encoding");
    const size_t byteCount=size_t(a->width)*a->height*4;
    auto digit=[](char c)->int {if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;throw std::invalid_argument("invalid target atlas encoding");};
    const auto decodeAtlas=[&](const char* name,bool compressed){
        const auto& hex=encoded.at(name).get_ref<const std::string&>();
        if(hex.empty()||hex.size()%2||(compressed?hex.size()>byteCount*2:hex.size()!=byteCount*2))
            throw std::invalid_argument("invalid target atlas byte count");
        std::vector<uint8_t> bytes(hex.size()/2);
        for(size_t i=0;i<bytes.size();++i)bytes[i]=uint8_t(digit(hex[2*i])*16+digit(hex[2*i+1]));
        if(!compressed)return bytes;
        std::vector<uint8_t> pixels(byteCount);
        uLongf length=byteCount;
        if(uncompress(pixels.data(),&length,bytes.data(),bytes.size())!=Z_OK||length!=byteCount)
            throw std::invalid_argument("invalid compressed target atlas");
        return pixels;
    };
    a->rgba=decodeAtlas(compressedColour?"rgba_zlib_hex":"rgba_hex",compressedColour);
    const auto& faces=encoded.at("face_tiles");if(!faces.is_array()||faces.size()>2'000'000)throw std::invalid_argument("invalid target face map");
    for(const auto& pair:faces) {
        if(!pair.is_array()||pair.size()!=2||!pair[0].is_number_integer()||!pair[1].is_number_integer()||pair[0].get<double>()<0||pair[1].get<double>()<0)throw std::invalid_argument("invalid target face binding");
        const auto key=pair[0].get<uint64_t>();const auto tile=pair[1].get<uint32_t>();
        if(key>=cells*6||!tile||tile>=uint64_t(a->width/10)*(a->height/10)||!a->faceTiles.emplace(key,tile).second)throw std::invalid_argument("out of range target face binding");
    }
    if(encoded.contains("corners")) {
        const auto& list=encoded.at("corners");if(!list.is_array()||list.size()>2'000'000)throw std::invalid_argument("invalid surface corners");
        for(const auto& c:list) {
            if(!c.is_array()||c.size()!=7||!c[0].is_number_integer())throw std::invalid_argument("invalid surface corner");
            const auto key=c[0].get<uint64_t>();VoxelSurfaceAppearance::Corner corner{{c[1].get<double>(),c[2].get<double>(),c[3].get<double>()},{c[4].get<float>(),c[5].get<float>(),c[6].get<float>()}};
            const auto nx=uint64_t(a->dimensions[0]+1),ny=uint64_t(a->dimensions[1]+1);const auto grid=a->origin+glm::dvec3(key%nx,key/nx%ny,key/(nx*ny))*a->cellSize;
            if(glm::length(corner.position-grid)>std::sqrt(3.)*a->cellSize+1e-6)throw std::invalid_argument("surface corner exceeds source cell neighbourhood");
            if(key>=uint64_t(a->dimensions[0]+1)*(a->dimensions[1]+1)*(a->dimensions[2]+1)||!std::isfinite(glm::length(corner.position))||!std::isfinite(glm::length(corner.normal))||std::abs(glm::length(corner.normal)-1)>1e-4||!a->corners.emplace(key,corner).second)throw std::invalid_argument("invalid reconstructed surface vertex");
        }
    }
    if(encoded.contains("source_patches")||encoded.contains("source_patches_zlib_cbor")){
        a->originalOccupancy.resize(cells,false);const auto& original=encoded.at("source_occupied_runs");size_t previous=0;bool first=true;
        if(!original.is_array()||original.size()>cells)throw std::invalid_argument("invalid original source occupancy");
        for(const auto& r:original){if(!r.is_array()||r.size()!=2||!r[0].is_number_unsigned()&&!r[0].is_number_integer()||!r[1].is_number_unsigned()&&!r[1].is_number_integer()||r[0].get<double>()<0||r[1].get<double>()<1||r[0].get<double>()>cells||r[1].get<double>()>cells)throw std::invalid_argument("invalid original source run");const size_t begin=r[0].get<size_t>(),count=r[1].get<size_t>();if(begin>cells-count||(!first&&begin<=previous))throw std::invalid_argument("overlapping original source runs");std::fill(a->originalOccupancy.begin()+begin,a->originalOccupancy.begin()+begin+count,true);previous=begin+count;first=false;}
        if(encoded.contains("flat_face_runs")){
            const auto& runs=encoded.at("flat_face_runs");
            if(!runs.is_array()||runs.size()>cells)throw std::invalid_argument("invalid deformed face runs");
            a->flatFaceCells.resize(cells,false);
            size_t end=0;
            for(const auto& run:runs){
                if(!run.is_array()||run.size()!=2||!run[0].is_number_integer()||!run[1].is_number_integer()||
                    run[0].get<double>()<end||run[0].get<double>()>=cells||
                    run[1].get<double>()<1||run[1].get<double>()>cells-run[0].get<double>())
                    throw std::invalid_argument("invalid deformed face span");
                const auto begin=run[0].get<size_t>(),count=run[1].get<size_t>();
                std::fill_n(a->flatFaceCells.begin()+begin,count,true);end=begin+count;
            }
        }
        if(!encoded.contains("source_patches")&&encoded.contains("source_patches_zlib_cbor")){
            const auto& archive=encoded.at("source_patches_zlib_cbor");
            const auto& size=archive.at("raw_bytes");
            if(!size.is_number_integer()||size.get<double>()<1||size.get<double>()>256ULL*1024*1024)
                throw std::invalid_argument("source geometry decompression budget exceeded");
            const auto& hex=archive.at("hex").get_ref<const std::string&>();
            if(hex.empty()||hex.size()%2||hex.size()>256ULL*1024*1024)
                throw std::invalid_argument("invalid compressed source geometry");
            std::vector<uint8_t> packed(hex.size()/2);
            for(size_t i=0;i<packed.size();++i)packed[i]=uint8_t(digit(hex[2*i])*16+digit(hex[2*i+1]));
            uLongf length=size.get<uLongf>();
            std::vector<uint8_t> raw(length);
            if(uncompress(raw.data(),&length,packed.data(),packed.size())!=Z_OK||length!=raw.size())
                throw std::invalid_argument("invalid compressed source geometry payload");
            SourcePatchReader reader(*a);
            if(!nlohmann::json::sax_parse(raw,&reader,nlohmann::json::input_format_t::cbor))
                throw std::invalid_argument("invalid source patch archive");
        }else{
        const auto& patches=encoded.at("source_patches");
        if(!patches.is_array()||patches.empty()||patches.size()>1'300'000)throw std::invalid_argument("invalid source patch table");
        size_t vertices=0;uint32_t previousCell=0;for(const auto& p:patches){if(!p.is_array()||p.size()!=2||!p[0].is_number_integer()||p[0].get<double>()<0||p[0].get<double>()>=cells||!p[1].is_array()||p[1].size()<3||p[1].size()>9)throw std::invalid_argument("invalid source patch");VoxelSurfaceAppearance::SurfacePatch patch;patch.cell=p[0].get<uint32_t>();if(!a->originalOccupancy[patch.cell]||(!a->patches.empty()&&patch.cell<previousCell))throw std::invalid_argument("invalid source patch owner/order");previousCell=patch.cell;
            const auto low=a->origin+glm::dvec3(patch.cell%a->dimensions[0],patch.cell/a->dimensions[0]%a->dimensions[1],patch.cell/(size_t(a->dimensions[0])*a->dimensions[1]))*a->cellSize;
            for(const auto& v:p[1]){if(!v.is_array()||v.size()!=8||++vertices>3'900'000)throw std::invalid_argument("invalid source patch vertex budget");for(const auto& x:v)if(!x.is_number()||!std::isfinite(x.get<double>()))throw std::invalid_argument("invalid source patch coordinate");VoxelSurfaceAppearance::SurfaceVertex q{{v[0].get<double>(),v[1].get<double>(),v[2].get<double>()},{v[3].get<float>(),v[4].get<float>(),v[5].get<float>()},{v[6].get<float>(),v[7].get<float>()}};for(int axis=0;axis<3;++axis)if(q.position[axis]<low[axis]-a->cellSize*1e-9||q.position[axis]>low[axis]+a->cellSize*(1+1e-9))throw std::invalid_argument("source patch escaped owning cell");if(std::abs(glm::length(q.normal)-1)>1e-4||q.uv.x<0||q.uv.x>1||q.uv.y<0||q.uv.y>1)throw std::invalid_argument("invalid source normal/UV");patch.vertices.push_back(q);}
            a->patches.push_back(std::move(patch));
        }
        }
    }
    auto decodePixels=[&](const char* name,std::vector<uint8_t>& pixels){if(!encoded.contains(name))return;const auto& runs=encoded.at(name);if(!runs.is_array()||runs.size()>a->rgba.size()/4)throw std::invalid_argument("invalid PBR runs");for(const auto& run:runs){if(!run.is_array()||run.size()!=5||!run[0].is_number_integer())throw std::invalid_argument("invalid PBR run");const auto count=run[0].get<uint64_t>();if(!count||count>(a->rgba.size()-pixels.size())/4)throw std::invalid_argument("PBR run outside atlas");uint8_t rgba[4];for(int c=0;c<4;++c){if(!run[c+1].is_number_integer()||run[c+1].get<double>()<0||run[c+1].get<double>()>255)throw std::invalid_argument("invalid PBR channel");rgba[c]=run[c+1].get<uint8_t>();}for(size_t i=0;i<count;++i)pixels.insert(pixels.end(),rgba,rgba+4);}if(pixels.size()!=a->rgba.size())throw std::invalid_argument("incomplete PBR atlas");};
    decodePixels("mr_runs",a->mr_rgba);
    const bool compressedEmission=encoded.contains("emissive_rgb9e5_zlib_hex");
    a->hdrEmission=compressedEmission||encoded.contains("emissive_rgb9e5_hex");
    if(a->hdrEmission) {
        if(encoded.contains("emissive_runs")||(compressedEmission&&encoded.contains("emissive_rgb9e5_hex")))
            throw std::invalid_argument("ambiguous emissive atlas encoding");
        a->emissive_rgba=decodeAtlas(compressedEmission?"emissive_rgb9e5_zlib_hex":"emissive_rgb9e5_hex",compressedEmission);
    }else decodePixels("emissive_runs",a->emissive_rgba);
    if(encoded.contains("normal_zlib_hex")){
        if(encoded.contains("normal_runs"))throw std::invalid_argument("ambiguous normal atlas encoding");
        a->normal_rgba=decodeAtlas("normal_zlib_hex",true);
    }else decodePixels("normal_runs",a->normal_rgba);
    return a;
}
}
