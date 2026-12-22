#include "ModelLibrary.h"
#include "WebWorkspace.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QMap>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QtEndian>
#include <QUuid>
#include <cmath>
#include <filesystem>
#include <stdexcept>

namespace vsgraysim::service {
namespace {
using Json = ModelLibrary::Json;

Json read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return nullptr;
    const auto bytes = file.readAll();
    auto result = Json::parse(bytes.begin(), bytes.end(), nullptr, false);
    return result.is_discarded() ? Json(nullptr) : result;
}

void write(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        throw WorkspaceError{503,"model_storage","无法写入模型库"};
}

QString text(const Json& json, const char* field) {
    return QString::fromStdString(json.at(field).get<std::string>());
}

bool modelId(const std::string& id) {
    return id.size() <= 64 && !id.empty() && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == id.npos;
}

void finiteNumber(const Json& value, double low, double high) {
    if (!value.is_number() || !std::isfinite(value.get<double>()) ||
        value.get<double>() < low || value.get<double>() > high)
        throw WorkspaceError{400,"model_sensor_properties","传感材质参数超出范围"};
}

Json rotation(const Json& angles) {
    if (!angles.is_array() || angles.size()!=3)
        throw WorkspaceError{400,"model_profile","请输入有效的姿态"};
    for (const auto& angle : angles) finiteNumber(angle,-180,180);
    return angles;
}

Json sensorProperties(const Json& input) {
    if (!input.is_object()) throw WorkspaceError{400,"model_sensor_properties","传感材质必须是对象"};
    for (const auto& [field, value] : input.items()) {
        double min = 0., max = 1.;
        if (field == "temperature_k") { min = 1.; max = 5000.; }
        else if (field == "rcs_scale" || field == "dielectric_imag") max = 1e8;
        else if (field == "dielectric_real") { min = 1.; max = 1e8; }
        else if (field == "sigma0_db") { min = -120.; max = 120.; }
        else if (field == "dielectric_model" && value.is_number_integer()) max = 3.;
        else if (field != "rho_tv" && field != "rho_swir" && field != "eps_mwir" &&
                 field != "eps_lwir" && field != "surface_rough")
            throw WorkspaceError{400,"model_sensor_properties","未知的传感材质字段"};
        finiteNumber(value,min,max);
    }
    return input;
}

Json sensorRegions(const Json& input) {
    if (!input.is_array() || input.size()>1024)
        throw WorkspaceError{400,"model_sensor_regions","每份档案最多支持 1024 条区域或单体素赋值"};
    for (const auto& item : input) {
        if (!item.is_object() || !item.contains("name") || !item.contains("properties") || !item.at("name").is_string() ||
            text(item,"name").trimmed().isEmpty() || text(item,"name").size()>64)
            throw WorkspaceError{400,"model_sensor_regions","请输入局部区域的名称和边界"};
        if (item.contains("cell")) {
            const auto& cell=item.at("cell");
            if (item.size()!=3 || !cell.is_array() || cell.size()!=3)
                throw WorkspaceError{400,"model_sensor_regions","请输入三个体素索引"};
            for (const auto& axis : cell) {
                if (!axis.is_number_integer()) throw WorkspaceError{400,"model_sensor_regions","体素索引必须是整数"};
                finiteNumber(axis,0,3999999);
            }
        } else {
            if (item.size()!=4 || !item.contains("min_m") || !item.contains("max_m"))
                throw WorkspaceError{400,"model_sensor_regions","请输入局部区域边界"};
            const auto& low=item.at("min_m");
            const auto& high=item.at("max_m");
            if (!low.is_array() || !high.is_array() || low.size()!=3 || high.size()!=3)
                throw WorkspaceError{400,"model_sensor_regions","局部区域需要三个坐标轴的最小值和最大值"};
            for (size_t axis=0;axis<3;++axis) {
                finiteNumber(low[axis],-100000,100000);
                finiteNumber(high[axis],-100000,100000);
                if (low[axis].get<double>()>=high[axis].get<double>())
                    throw WorkspaceError{400,"model_sensor_regions","局部区域每轴的最大值必须大于最小值"};
            }
        }
        if (sensorProperties(item.at("properties")).empty())
            throw WorkspaceError{400,"model_sensor_regions","局部区域至少需要一项传感材质参数"};
    }
    return input;
}

Json materialPatch(const Json& flat) {
    Json result=flat;
    for (const auto* key : {"rcs_scale","dielectric_real","dielectric_imag","dielectric_model","sigma0_db","surface_rough"}) {
        if (!flat.contains(key)) continue;
        result["radar"][key]=flat.at(key);
        result.erase(key);
    }
    return result;
}

Json modelMaterial(const Json& properties,const Json& regions) {
    Json patches=Json::array();
    for (auto item : sensorRegions(regions)) {
        item["material"]=materialPatch(item.at("properties"));
        item.erase("properties");
        item.erase("name");
        patches.push_back(std::move(item));
    }
    return {{"material",materialPatch(sensorProperties(properties))},{"regions",std::move(patches)}};
}

void requireEmbeddedGlb(const QByteArray& bytes) {
    const auto fail = [] { throw WorkspaceError{400,"invalid_glb","请选择材质和纹理均包含在文件中的 GLB 2.0 模型"}; };
    if (bytes.size() < 28 || bytes.size() > 24 * 1024 * 1024 || !bytes.startsWith("glTF")) fail();
    const auto integer = [&](size_t offset) { return qFromLittleEndian<quint32>(bytes.constData() + offset); };
    if (integer(4) != 2 || integer(8) != quint32(bytes.size()) || integer(16) != 0x4e4f534a) fail();
    const auto length = integer(12);
    if (length == 0 || length > 1024 * 1024 || length + 28 > quint32(bytes.size())) fail();
    const auto begin = bytes.constData() + 20;
    const auto scene = Json::parse(begin, begin + length, nullptr, false);
    if (!scene.is_object() || !scene.contains("meshes") || !scene["meshes"].is_array() || scene["meshes"].empty()) fail();
    if (integer(24 + length) != 0x004e4942 || integer(20 + length) != quint32(bytes.size()) - length - 28) fail();
    for (const auto* field : {"buffers","images"}) {
        const auto resources = scene.value(field, Json::array());
        if (!resources.is_array()) fail();
        for (const auto& resource : resources) if (!resource.is_object() || resource.contains("uri")) fail();
    }
}
}

ModelLibrary::ModelLibrary(QString root, QString account) : root_(std::move(root)),
    models_(QDir(QDir(root_).filePath("models")).canonicalPath()),
    profiles_(QDir(models_).filePath(".profiles")), imports_(QDir(models_).filePath("Imports")) {
    if (models_.isEmpty()) throw std::runtime_error("missing repository models directory");
    if (account.isEmpty()) migrateLegacy(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/model-library");
    else {
        const auto folder=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/users/"+account;
        profiles_=folder+"/profiles";
        imports_=folder+"/imports";
    }
}

QString ModelLibrary::assetPath(const QString& relative) const {
    const bool imported=relative.startsWith("Imports/");
    const auto root=imported?imports_:models_;
    const QFileInfo file(QDir(root).filePath(imported?relative.mid(8):relative));
    const auto path=file.canonicalFilePath();
    return file.isFile() && path.startsWith(root + "/") ? path : QString{};
}

void ModelLibrary::migrateLegacy(const QString& directory) {
    const QDir legacy(directory);
    if (!legacy.exists()) return;
    const auto move=[&](const QString& oldPath,const QString& newPath) {
        if (QFileInfo(oldPath).isSymLink() || QFileInfo::exists(newPath)) return;
        if (!QDir().mkpath(QFileInfo(newPath).path()) || !QDir().rename(oldPath,newPath))
            qWarning() << "Could not move legacy model file" << oldPath << "to" << newPath;
    };
    const QDir saved(legacy.filePath("profiles"));
    for (const auto& file : saved.entryList({"*.json"},QDir::Files|QDir::NoSymLinks)) {
        if (!modelId(QFileInfo(file).completeBaseName().toStdString())) continue;
        move(saved.filePath(file),QDir(profiles_).filePath(file));
    }
    for (const auto& folder : legacy.entryList({"import-*"},QDir::Dirs|QDir::NoSymLinks)) {
        if (!modelId(folder.toStdString()) || !QFileInfo(legacy.filePath(folder+"/asset.glb")).isFile()) continue;
        move(legacy.filePath(folder),QDir(imports_).filePath(folder));
    }
}

ModelLibrary::Json ModelLibrary::catalog() const {
    const auto manifest=read(QDir(models_).filePath("library.json"));
    const auto curated=manifest.is_object()?manifest.value("models",Json::array()):Json::array();
    QSet<QString> primary;
    QSet<QString> packages;
    const auto family=[](const QString& path) {
        const QFileInfo file(path);
        return (file.path()+"/"+file.completeBaseName()).toCaseFolded();
    };
    auto items=Json::array();
    for (const auto& model : curated) {
        if (model.contains("asset")) {
            if (assetPath(text(model,"asset")).isEmpty()) continue;
            primary.insert(family(text(model,"asset")));
            if (model.value("package",false)) packages.insert(QFileInfo(text(model,"asset")).path()+"/");
        }
        items.push_back(model);
    }

    const QDir imports(imports_);
    for (const auto& folder : imports.entryList({"import-*"},QDir::Dirs|QDir::NoSymLinks)) {
        if (!modelId(folder.toStdString())) continue;
        auto item=read(imports.filePath(folder+"/model.json"));
        const auto asset="Imports/"+folder+"/asset.glb";
        if (!item.is_object() || item.value("id",std::string())!=folder.toStdString() || assetPath(asset).isEmpty()) continue;
        item["asset"]=asset.toStdString();
        items.push_back(std::move(item));
    }

    const QStringList formats{"glb","gltf","usd","usdc","usda","obj","dae","fbx","stl","ply","vsgb","vsgt","ive","osgb","osg","vsgterrain"};
    QMap<QString,std::pair<int,QString>> assets;
    QDirIterator iterator(models_,QDir::Files|QDir::NoSymLinks,QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const auto path=QDir(models_).relativeFilePath(iterator.next());
        if (path.startsWith("Imports/") || path.contains("/source/",Qt::CaseInsensitive)) continue;
        if (std::any_of(packages.cbegin(),packages.cend(),[&](const auto& prefix){return path.startsWith(prefix);}))
            continue;
        const QFileInfo asset(path);
        const int priority=formats.indexOf(asset.suffix().toLower());
        if (priority<0 || asset.fileName().endsWith(".obj.vsgb",Qt::CaseInsensitive)) continue;
        const auto key=family(path);
        if (primary.contains(key)) continue;
        if (!assets.contains(key) || std::pair{priority,path}<assets[key]) assets[key]={priority,path};
    }
    for (auto it=assets.cbegin();it!=assets.cend();++it) {
        const auto& path=it.value().second;
        const auto name=QFileInfo(path).completeBaseName();
        const auto hash=QCryptographicHash::hash(it.key().toUtf8(),QCryptographicHash::Sha256).toHex().left(16);
        const bool heightmap=path.endsWith(".vsgterrain",Qt::CaseInsensitive);
        if (heightmap) {
            const auto descriptor=read(QDir(models_).filePath(path));
            if (!descriptor.is_object() || descriptor.value("format",std::string())!="vsgterrain-project" ||
                !descriptor.contains("extent") || !descriptor.contains("heightmap") ||
                assetPath(QFileInfo(path).path()+"/"+text(descriptor,"heightmap")).isEmpty()) continue;
        }
        const bool terrain=heightmap || path.startsWith("Terrain/",Qt::CaseInsensitive) || path.startsWith("地形库/");
        items.push_back({{"id",("asset-"+hash).toStdString()},{"name",name.toStdString()},{"heightmap",heightmap},
            {"asset",path.toStdString()},{"terrain",terrain},{"up_axis","y"},
            {"category",terrain?"地形":"本地模型"},{"description",("models/"+path).toStdString()}});
    }
    return items;
}

ModelLibrary::Json ModelLibrary::entry(const std::string& id) const {
    if (modelId(id)) for (const auto& item : catalog()) if (item.at("id")==id) return item;
    throw WorkspaceError{404,"model_not_found","找不到库中资产"};
}

QString ModelLibrary::thumbnail(const std::string& id) const {
    const auto item=entry(id);
    if (!item.contains("thumbnail")) return {};
    const auto path=assetPath(text(item,"thumbnail"));
    const auto suffix=QFileInfo(path).suffix().toLower();
    return suffix=="jpg" || suffix=="jpeg" || suffix=="png" ? path : QString{};
}

ModelLibrary::Json ModelLibrary::publicEntry(const Json& entry) const {
    auto result = entry;
    const auto asset=entry.contains("asset")?assetPath(text(entry,"asset")):QString{};
    result["format"]=asset.isEmpty()?"地形体素":QFileInfo(asset).suffix().toUpper().toStdString();
    result["library_path"]=asset.isEmpty()?"models/library.json":("models/"+QDir(models_).relativeFilePath(asset)).toStdString();
    result["mesh_terrain"]=entry.value("terrain",false) && !asset.isEmpty() && !entry.value("heightmap",false);
    result["large_asset"]=!asset.isEmpty() && QFileInfo(asset).size()>=64*1024*1024;
    if (entry.contains("thumbnail") && !assetPath(text(entry,"thumbnail")).isEmpty())
        result["thumbnail_url"]="/model-thumbnails/"+entry.at("id").get<std::string>();
    result["has_voxel"] = entry.contains("voxel_scene") || entry.value("heightmap",false);
    result["rotation_deg"] = {0.,0.,0.};
    result["revision"] = 0;
    result["sensor_properties"] = Json::object();
    result["sensor_regions"] = Json::array();
    for (const auto* field : {"asset","up_axis","voxel_scene","voxel_object","thumbnail","heightmap","package"}) result.erase(field);
    const auto profile = read(QDir(profiles_).filePath(text(entry,"id") + ".json"));
    if (profile.is_object()) result.update(profile);
    return result;
}

ModelLibrary::Json ModelLibrary::list() const {
    auto results=Json::array();
    for (const auto& item : catalog()) results.push_back(publicEntry(item));
    return results;
}

ModelLibrary::Json ModelLibrary::get(const std::string& id) const { return publicEntry(entry(id)); }

ModelLibrary::Json ModelLibrary::update(const std::string& id, const Json& request) {
    auto current = get(id);
    if (request.at("expected_revision") != current.at("revision"))
        throw WorkspaceError{409,"model_conflict","模型档案有新版本，请重新打开"};
    const auto name = text(request,"name").trimmed();
    const auto angles = rotation(request.at("rotation_deg"));
    if (name.isEmpty() || name.size() > 64 || name.contains(QRegularExpression("[\\x00-\\x1f]")))
        throw WorkspaceError{400,"model_profile","请输入有效的名称和姿态"};
    Json profile = {{"name",name.toStdString()},{"rotation_deg",angles},
                    {"revision",current.at("revision").get<uint64_t>()+1},
                    {"sensor_properties",sensorProperties(request.value("sensor_properties",current.at("sensor_properties")))},
                    {"sensor_regions",sensorRegions(request.value("sensor_regions",current.at("sensor_regions")))}};
    const auto& folder = profiles_;
    if (!QDir().mkpath(folder)) throw WorkspaceError{503,"model_storage","无法创建模型档案目录"};
    write(QDir(folder).filePath(QString::fromStdString(id)+".json"), QByteArray::fromStdString(profile.dump()));
    current.update(profile);
    return current;
}

std::string ModelLibrary::matchingModel(const QString& scene, const Json& object) const {
    const auto manifest=read(QDir(models_).filePath("library.json"));
    if (!manifest.is_object()) return {};
    for (const auto& item : manifest.at("models")) {
        if (!item.contains("voxel_scene") || item.at("voxel_object") != object) continue;
        if (QFileInfo(QDir(root_).filePath(text(item,"voxel_scene"))).canonicalFilePath() == scene)
            return item.at("id").get<std::string>();
    }
    return {};
}

ModelLibrary::Json ModelLibrary::sensorBinding(const std::string& id, const Json& expectedRevision) const {
    const auto profile = get(id);
    if (profile.at("revision") != expectedRevision)
        throw WorkspaceError{409,"model_conflict","模型档案有新版本，请重试"};
    auto binding=modelMaterial(profile.at("sensor_properties"),profile.at("sensor_regions"));
    if (binding.at("material").empty() && binding.at("regions").empty())
        throw WorkspaceError{409,"model_sensor_empty","请先在模型工作台填写传感材质"};
    binding["model_id"]=id;
    binding["revision"]=expectedRevision;
    return binding;
}

ModelLibrary::Json ModelLibrary::importGlb(const QByteArray& data) {
    requireEmbeddedGlb(data);
    QDir store(imports_);
    if (store.entryList({"import-*"},QDir::Dirs | QDir::NoDotAndDotDot).size() >= 32)
        throw WorkspaceError{409,"model_limit","本机导入模型已达 32 个"};
    const auto id = QString("import-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto folder = store.filePath(id);
    if (!QDir().mkpath(folder)) throw WorkspaceError{503,"model_storage","无法创建导入目录"};
    try {
        const auto path = QDir(folder).filePath("asset.glb");
        write(path,data);
        Json model = {{"id",id.toStdString()},{"name","导入模型"},{"category","本机导入"},
            {"description","自包含 GLB · 原模型预览"},{"asset",("Imports/"+id+"/asset.glb").toStdString()},{"up_axis","y"}};
        write(QDir(folder).filePath("model.json"), QByteArray::fromStdString(model.dump()));
        return publicEntry(model);
    } catch (...) {
        QDir(folder).removeRecursively();
        throw;
    }
}

ModelLibrary::Json ModelLibrary::renderSpec(const std::string& id, const std::string& representation,
                                           const Json& sensorPreview, const Json& visualRotation) const {
    const auto asset = entry(id);
    const auto profile = publicEntry(asset);
    const bool terrain=asset.value("terrain",false);
    Json spec = {{"representation",representation},{"rotation_deg",profile.at("rotation_deg")},
                 {"up_axis",asset.at("up_axis")}};
    const bool spectral=representation=="sensor";
    if (!spectral && representation!="voxel" && representation!="original")
        throw WorkspaceError{400,"model_representation","模型显示模式无效"};
    if (terrain && representation=="original" && !profile.at("mesh_terrain").get<bool>())
        throw WorkspaceError{400,"model_representation","地形档案使用地形表面"};
    spec["terrain"]=terrain;
    if (!visualRotation.is_null()) spec["rotation_deg"]=rotation(visualRotation);
    if (spectral) {
        if (!sensorPreview.is_object())
            throw WorkspaceError{400,"model_sensor_view","请选择测量波段"};
        const auto band=sensorPreview.at("band").get<std::string>();
        const bool radar=band=="S" || band=="C" || band=="X" || band=="Ku";
        const bool infrared=band=="SWIR" || band=="MWIR" || band=="LWIR";
        const auto product=sensorPreview.value("product",radar?"rcs":band=="TV"?"optical":"infrared");
        if (!((radar && (product=="echo" || product=="rcs")) || (infrared && product=="infrared") ||
              (band=="TV" && product=="optical")))
            throw WorkspaceError{400,"model_sensor_view","结果类型与传感波段不匹配"};
        spec["sensor_preview"]={{"band",band},{"product",product},{"binding",modelMaterial(
            sensorPreview.value("sensor_properties",profile.at("sensor_properties")),
            sensorPreview.value("sensor_regions",profile.at("sensor_regions")))}};
        spec["rotation_deg"]=rotation(sensorPreview.value("rotation_deg",profile.at("rotation_deg")));
        spec["sensor_preview"]["temporary_voxels"]=!asset.contains("voxel_scene");
        // Heat zones are authored in the source mesh's local metre frame.
        // Load its scale, axes and chart together, before the user's overrides.
        if (!terrain && (band=="MWIR" || band=="LWIR")) {
            const auto catalog=read(QDir(root_).filePath("config/deployment/catalog.json"));
            if (catalog.contains("models") && catalog.at("models").contains(id)) {
                const auto& model=catalog.at("models").at(id);
                if (model.contains("sensor_materials")) {
                    auto source=model.at("source");
                    const auto relative=text(source,"path");
                    const auto path=relative.startsWith("models/")?assetPath(relative.mid(7)):QString{};
                    if (path.isEmpty()) throw WorkspaceError{404,"model_missing","红外模型源文件不可用"};
                    source["path"]=path.toStdString();
                    const Json specimen={{"id","preview"},{"role","target"},{"source",source},
                        {"material",model.at("material")},{"sensor_materials",model.at("sensor_materials")},
                        {"rotation_deg",spec.at("rotation_deg")},{"physics",{{"motion","static"}}}};
                    spec["definition"]={{"format","voxel-scene-v1"},{"utc_origin",{{"hours_utc",12.}}},
                                        {"objects",Json::array({specimen})}};
                    spec["sensor_preview"]["temporary_voxels"]=false;
                    return spec;
                }
            }
        }
    }
    if (representation == "original" || !asset.contains("voxel_scene")) {
        const auto path=assetPath(text(asset,"asset"));
        if (path.isEmpty()) throw WorkspaceError{404,"model_missing","模型原件不可用"};
        if (representation != "original") {
            Json source={{"type","mesh"},{"path",path.toStdString()},{"up_axis",asset.at("up_axis")},
                         {"max_dimension",96},{"fill_interior",false}};
            if (asset.value("heightmap",false)) {
                const auto descriptor=read(path);
                source={{"type","earth"},{"map",path.toStdString()},{"cell_size_m",descriptor.at("extent").get<double>()/64.},
                        {"bottom_m",-128.},{"hd_subdivisions",2},{"mode","hd"},{"earth",{{"strict",false}}}};
            }
            spec["definition"]={{"format","voxel-scene-v1"},{"objects",Json::array(
                {{{"id","preview"},{"role",terrain?"terrain":"target"},{"source",source},{"rotation_deg",spec.at("rotation_deg")},
                  {"physics",{{"motion","static"}}}}})}};
        } else spec["path"] = path.toStdString();
        return spec;
    }
    const auto scenePath = QDir(root_).filePath(text(asset,"voxel_scene"));
    const auto definition = read(scenePath);
    for (auto object : definition.at("objects")) {
        if (object.at("id") != asset.at("voxel_object")) continue;
        auto& source = object.at("source");
        const auto* key=terrain?"map":"path";
        const auto path=QFileInfo(QFileInfo(scenePath).dir().filePath(text(source,key))).canonicalFilePath();
        if (path.isEmpty()) throw WorkspaceError{404,"model_missing","体素材源不可用"};
        source[key] = path.toStdString();
        if (terrain) {
            source["earth"]["strict"]=false; // Isolated specimen preview admits rays beyond the tile.
            if (source.contains("sea_surface_mask")) {
                auto& mask=source["sea_surface_mask"];
                mask["map"]=QFileInfo(scenePath).dir().absoluteFilePath(text(mask,"map")).toStdString();
            }
        }
        object["id"]="preview";
        object["position_m"]={0.,0.,0.};
        object["velocity_mps"]={0.,0.,0.};
        object.erase("pose_track");
        object.erase("rotor_drive");
        object["rotation_deg"]=spec.at("rotation_deg");
        object["physics"]={{"motion","static"}};
        spec["definition"]={{"format","voxel-scene-v1"},{"geo_anchor",definition.at("geo_anchor")},
                            {"objects",Json::array({object})}};
        if (definition.contains("utc_origin")) spec["definition"]["utc_origin"]=definition.at("utc_origin");
        return spec;
    }
    throw WorkspaceError{404,"model_missing","体素版本不可用"};
}
}
