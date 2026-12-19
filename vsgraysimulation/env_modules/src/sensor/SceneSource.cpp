#include "rocky_env/SceneSource.h"
#include "rocky_env/SensorApi.h"
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsgraysim/scene_adapter/Orientation.h>
#include "SceneSchema.h"        // P1: 场景 JSON 字段校验 (轻量, 随 nlohmann)

#include <nlohmann/json.hpp>

#include <vsg/all.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <utility>

namespace rockyenv {
namespace sensor {

// ===========================================================================
// 工具
// ===========================================================================
namespace {
/// 程序化盒体半尺寸 (m): type → 形体 (mesh 回退用)
vsg::dvec3 proceduralHalfExtent(const std::string& type) {
    if (type == "missile") return {0.2, 0.2, 1.2};
    if (type == "uav" || type == "aircraft") return {1.0, 0.25, 1.0};
    if (type == "tank") return {3.0, 1.2, 1.7};
    return {1.0, 0.75, 1.0};   // ground_station / 未知类型
}

}
ThermalScene buildThermalSceneGraph(const SceneData& data, MeshLoader loader,
                                    TerrainProvider terrainProvider,
                                    const std::string& thermalState,
                                    OceanProvider oceanProvider,
                                    TextureLuminance texLumFn,
                                    float solarHeatK,
                                    GeoElevationQuery elevationQuery) {
    // ---- 累积器 (uint 索引, 大网格安全; 画家序: 地面 → 对象 JSON 序) ----
    std::vector<vsg::vec3> pos;
    std::vector<vsg::vec2> props;
    std::vector<uint32_t> idx;
    std::vector<uint32_t> matIdx;                 // B2: 顶点材质索引 (RT 材质表)
    std::vector<vsg::vec2> uvs;                   // TV 彩色: 逐顶点 uv (binding3)
    std::vector<uint32_t> slotIdx;                // TV 彩色: 逐顶点贴图槽号 (binding4)
    std::vector<RadarMaterial> materials;         // B2: RT 材质表 ([0]=地形)
    std::vector<MeshSlotInfo> texSlots;           // TV 彩色: 全局贴图槽表 ([0]=缺省)
    std::map<std::string, uint32_t> texSlotByKey; // map_kd → 槽号 (跨网格去重)
    std::map<const void*, uint32_t> matSlot;      // 面组/兜底指针 → 材质索引 (去重)
    vsg::dvec3 bmin(1e30, 1e30, 1e30), bmax(-1e30, -1e30, -1e30);
    uint32_t tris = 0;

    auto materialFor = [&](const void* key, const RadarMaterial& m) -> uint32_t {
        auto it = matSlot.find(key);
        if (it != matSlot.end()) return it->second;
        const uint32_t id = uint32_t(materials.size());
        materials.push_back(m);
        matSlot.emplace(key, id);
        return id;
    };
    materials.push_back(data.ground.radar);       // [0] = 地形材质
    texSlots.push_back(MeshSlotInfo{});           // [0] = 无贴图缺省槽

    auto addVertex = [&](const vsg::dvec3& p, float T, float eps, uint32_t mat,
                         vsg::vec2 uv = vsg::vec2(0.0f, 0.0f), uint32_t slot = 0) {
        pos.push_back(vsg::vec3(float(p.x), float(p.y), float(p.z)));
        props.push_back(vsg::vec2(T, eps));
        matIdx.push_back(mat);
        uvs.push_back(uv);
        slotIdx.push_back(slot);
        bmin = {std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z)};
        bmax = {std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z)};
    };
    auto addTri = [&](const vsg::dvec3& a, const vsg::dvec3& b, const vsg::dvec3& c,
                      float T, float eps, uint32_t mat,
                      vsg::vec2 uvA = vsg::vec2(0.0f, 0.0f),
                      vsg::vec2 uvB = vsg::vec2(0.0f, 0.0f),
                      vsg::vec2 uvC = vsg::vec2(0.0f, 0.0f),
                      uint32_t slot = 0) {
        const uint32_t base = uint32_t(pos.size());
        addVertex(a, T, eps, mat, uvA, slot);
        addVertex(b, T, eps, mat, uvB, slot);
        addVertex(c, T, eps, mat, uvC, slot);
        idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
        ++tris;
    };
    auto addQuad = [&](const vsg::dvec3& a, const vsg::dvec3& b, const vsg::dvec3& c,
                       const vsg::dvec3& d, float T, float eps, uint32_t mat) {
        addTri(a, b, c, T, eps, mat);
        addTri(a, c, d, T, eps, mat);
    };
    auto addBox = [&](const vsg::dvec3& c, const vsg::dvec3& h, float T, float eps, uint32_t mat) {
        const double x0 = c.x - h.x, x1 = c.x + h.x;
        const double y0 = c.y - h.y, y1 = c.y + h.y;
        const double z0 = c.z - h.z, z1 = c.z + h.z;
        addQuad({x0,y0,z0},{x1,y0,z0},{x1,y0,z1},{x0,y0,z1}, T, eps, mat);   // 底
        addQuad({x0,y1,z0},{x1,y1,z0},{x1,y1,z1},{x0,y1,z1}, T, eps, mat);   // 顶
        addQuad({x0,y0,z0},{x1,y0,z0},{x1,y1,z0},{x0,y1,z0}, T, eps, mat);   // -z
        addQuad({x0,y0,z1},{x1,y0,z1},{x1,y1,z1},{x0,y1,z1}, T, eps, mat);   // +z
        addQuad({x0,y0,z0},{x0,y0,z1},{x0,y1,z1},{x0,y1,z0}, T, eps, mat);   // -x
        addQuad({x1,y0,z0},{x1,y0,z1},{x1,y1,z1},{x1,y1,z0}, T, eps, mat);   // +x
    };

    // ---- 地面三级链: ① TerrainProvider (.vsgterrain 高度场) →
    //      ② rocky 地表高程网格 (GeoElevationQuery 桥 + geo_anchor) →
    //      ③ 常高平面兜底 (无锚点/无查询, 近似) ----
    {
        // 平面/网格范围: 随对象分布自适应 (原 GroundDesc.half_extent 语义内联化)
        double maxR = 0.0;
        for (const auto& o : data.objects)
            maxR = std::max(maxR, std::sqrt(simcore::toScene(o.position_enu).x * simcore::toScene(o.position_enu).x +
                                            simcore::toScene(o.position_enu).z * simcore::toScene(o.position_enu).z));
        const double he = std::clamp(maxR * 1.5 + 100.0, 500.0, 20000.0);
        bool groundFromProvider = false;
        if (terrainProvider) {
            TerrainMeshData tm;
            if (terrainProvider(tm) && tm.vertices.size() >= 3) {
                const float T = tm.temp_k > 0.0f ? tm.temp_k : data.ground.temp_k;
                const float E = tm.emissivity > 0.0f ? tm.emissivity : data.ground.emissivity;
                const size_t nTri = tm.vertices.size() / 3;
                for (size_t t = 0; t < nTri; ++t) {
                    // 批次3: 逐顶点热属性命中 → 覆盖整网格缺省 (空数组 = 旧行为)
                    for (int k = 0; k < 3; ++k) {
                        const size_t v = 3 * t + size_t(k);
                        const float vT = (v < tm.vertex_temp_k.size() && tm.vertex_temp_k[v] > 0.0f)
                                             ? tm.vertex_temp_k[v] : T;
                        const float vE = (v < tm.vertex_emissivity.size() && tm.vertex_emissivity[v] > 0.0f)
                                             ? tm.vertex_emissivity[v] : E;
                        addVertex(vsg::dvec3(tm.vertices[v]), vT, vE, 0u);
                    }
                    const uint32_t base = uint32_t(pos.size()) - 3;
                    idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
                    ++tris;
                }
                groundFromProvider = true;
                std::printf("[SceneSource] 地面: TerrainProvider 地形网格 %zu 三角 "
                            "(T=%.1fK ε=%.2f, 真实高程进 RT)\n", nTri, T, E);
            } else {
                std::printf("[SceneSource] 地面: TerrainProvider 未提供网格 → 高程链下一级\n");
            }
        }
        // ② rocky 地表高程网格: 锚点 ENU 平面 + 逐顶点真实椭球高 (遮挡/地平
        //    语义随真实地形; 查询失败点回落锚点高)。
        if (!groundFromProvider && elevationQuery && data.anchor.valid) {
            using namespace simcore::geo;
            GeoAnchor anchor;
            anchor.lat_deg = data.anchor.lat_deg; anchor.lon_deg = data.anchor.lon_deg;
            anchor.alt_m = data.anchor.alt_m; anchor.heading_deg = data.anchor.heading_deg;
            const auto localToWorld = makeEnuToWorldMatrix(anchor);
            const vsg::dvec3 E(localToWorld[0].x, localToWorld[0].y, localToWorld[0].z);
            const vsg::dvec3 U(localToWorld[1].x, localToWorld[1].y, localToWorld[1].z);
            const vsg::dvec3 Z(localToWorld[2].x, localToWorld[2].y, localToWorld[2].z);
            const vsg::dvec3 P0(localToWorld[3].x, localToWorld[3].y, localToWorld[3].z);
            constexpr int kN = 64;                              // 64×64 → 8k 三角
            const double cell = (2.0 * he) / kN;
            size_t miss = 0;
            auto elevAt = [&](int i, int j) -> double {
                const double x = -he + i * cell, z = -he + j * cell;
                const vsg::dvec3 flat = P0 + E * x + Z * z;     // 平面点 y=0 → ECEF
                const vsg::dvec3 g = ecefToGeodetic(flat.x, flat.y, flat.z);
                double elev = 0.0;
                if (elevationQuery(g.x, g.y, elev)) {
                    const auto surface = geodeticToECEF(g.x, g.y, elev);
                    return vsg::dot(surface - P0, U); // includes earth curvature in the local frame
                }
                ++miss;
                return 0.0;                                     // 查询失败 → 锚点高
            };
            std::vector<double> hgt(size_t(kN + 1) * (kN + 1));
            for (int j = 0; j <= kN; ++j)
                for (int i = 0; i <= kN; ++i)
                    hgt[size_t(j) * (kN + 1) + i] = elevAt(i, j);
            for (int j = 0; j < kN; ++j) {
                for (int i = 0; i < kN; ++i) {
                    const double x0 = -he + i * cell, x1 = x0 + cell;
                    const double z0 = -he + j * cell, z1 = z0 + cell;
                    const double h00 = hgt[size_t(j) * (kN + 1) + i];
                    const double h10 = hgt[size_t(j) * (kN + 1) + i + 1];
                    const double h01 = hgt[size_t(j + 1) * (kN + 1) + i];
                    const double h11 = hgt[size_t(j + 1) * (kN + 1) + i + 1];
                    addQuad({x0,h00,z0},{x1,h10,z0},{x1,h11,z1},{x0,h01,z1},
                            data.ground.temp_k, data.ground.emissivity, 0u);
                }
            }
            groundFromProvider = true;
            std::printf("[SceneSource] 地面: rocky 高程网格 %dx%d (半宽 %.0fm, T=%.1fK ε=%.2f, "
                        "查询失败 %zu 点→锚点高)\n", kN, kN, he, data.ground.temp_k,
                        data.ground.emissivity, miss);
        }
        if (!groundFromProvider) {
            // ③ 常高平面兜底 = 无真实高程/遮挡, RT 结果为近似
            // 海面场景: 兜底板必须沉到海平面以下 (sea_level-5m) —— 板与波面共面
            // 会在近场 z-fighting (低风速波幅≈0 时板 ε=0.92 顶替海面) 并在
            // 板外缘形成假地平带; 沉板后板仅作波隙背板。
            double h = data.ground.height;
            if (data.ocean.enabled)
                h = std::min(h, double(data.ocean.sea_level) - 5.0);
            addQuad({-he,h,-he},{he,h,-he},{he,h,he},{-he,h,he},
                    data.ground.temp_k, data.ground.emissivity, 0u);
            std::printf("[SceneSource] 地面: 常高平面兜底 (%.0fm 半宽 @y=%.1f, T=%.1fK ε=%.2f) —— "
                        "无锚点/无高程查询, RT/成像为平面近似\n", he, h, data.ground.temp_k,
                        data.ground.emissivity);
        }
    }

    // ---- 海面 (批次3: OceanProvider 命中 → 波面三角形汤进 RT, 相位冻结 t0) ----
    if (oceanProvider) {
        OceanMeshData om;
        if (oceanProvider(om) && om.vertices.size() >= 3) {
            const uint32_t waterMat = materialFor(&om.water_material, om.water_material);
            // 白沫材质: 发射率/反照率/rcs 任一指定 → 独立材质槽, 否则复用水面
            const bool foamSpecified = om.foam_material.emissivity > 0.0f ||
                                       om.foam_material.rho_tv > 0.0f ||
                                       om.foam_material.rcs_lut_id >= 0;
            const uint32_t foamMat = foamSpecified
                                         ? materialFor(&om.foam_material, om.foam_material)
                                         : waterMat;
            const size_t nTri = om.vertices.size() / 3;
            size_t foamTris = 0;
            for (size_t t = 0; t < nTri; ++t) {
                const bool isFoam = t < om.face_flags.size() && om.face_flags[t] != 0;
                if (isFoam) ++foamTris;
                const uint32_t mat = isFoam ? foamMat : waterMat;
                for (int k = 0; k < 3; ++k) {
                    const size_t v = 3 * t + size_t(k);
                    const float vT = (v < om.vertex_temp_k.size() && om.vertex_temp_k[v] > 0.0f)
                                         ? om.vertex_temp_k[v] : om.sea_temp_k;
                    const float vE = (v < om.vertex_emissivity.size() && om.vertex_emissivity[v] > 0.0f)
                                         ? om.vertex_emissivity[v] : 0.98f;
                    addVertex(vsg::dvec3(om.vertices[v]), vT, vE, mat);
                }
                const uint32_t base = uint32_t(pos.size()) - 3;
                idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
                ++tris;
            }
            std::printf("[SceneSource] 海面: OceanProvider 波面网格 %zu 三角 "
                        "(海温 %.1fK, 白沫面 %zu, 相位冻结 t0)\n",
                        nTri, om.sea_temp_k, foamTris);
        } else {
            std::printf("[SceneSource] 海面: OceanProvider 未提供网格 → 无海面\n");
        }
    }

    // ---- 对象 (mesh 三角形汤 / 程序化盒体回退; 网格按路径缓存共享) ----
    std::map<std::string, MeshLoadResult> meshCache;
    // TV 彩色: map_kd 路径 → 全局贴图槽号 (跨网格去重共享, [0]=无贴图)
    auto texSlotFor = [&](const std::string& mapKd, const vsg::vec4& kd) -> uint32_t {
        if (mapKd.empty()) return 0;
        auto it = texSlotByKey.find(mapKd);
        if (it != texSlotByKey.end()) return it->second;
        const uint32_t id = uint32_t(texSlots.size());
        texSlots.push_back({mapKd, kd});
        texSlotByKey.emplace(mapKd, id);
        return id;
    };
    for (const auto& o : data.objects) {
        const auto firstVertex=pos.size();
        // P4 工况倍率: thermalState 命中该对象 states 表 → 全温度 × 系数
        // (优先级 CLI > 场景 JSON 顶层 > base 由调用方解析后传入)
        float stateMul = 1.0f;
        if (!thermalState.empty()) {
            auto it = o.thermal_states.find(thermalState);
            if (it != o.thermal_states.end()) stateMul = it->second;
        }
        auto groupForFace = [&](uint32_t face) -> std::tuple<float, float, uint32_t> {
            for (const auto& g : o.thermal_groups)
                if (face >= g.face_begin && face <= g.face_end)
                    return {g.temp_k * stateMul, g.emissivity, materialFor(&g, g.radar)};
            return {o.fallback_temp_k * stateMul, o.fallback_emissivity,
                    materialFor(&o.fallback_radar, o.fallback_radar)};
        };
        if (stateMul != 1.0f)
            std::printf("[SceneSource] %s: 工况 '%s' 温度倍率 %.2f "
                        "(面组+兜底温度已乘)\n",
                        o.object_id.c_str(), thermalState.c_str(), stateMul);

        const MeshLoadResult* mesh = nullptr;
        if (loader && !o.mesh_path.empty()) {
            auto it = meshCache.find(o.mesh_path);
            if (it == meshCache.end()) {
                MeshLoadResult m;
                if (loader(o.mesh_path, m))
                    it = meshCache.emplace(o.mesh_path, std::move(m)).first;
                else
                    std::fprintf(stderr, "[SceneSource] 网格加载失败: %s → 程序化盒体回退\n",
                                 o.mesh_path.c_str());
            }
            if (it != meshCache.end()) mesh = &it->second;
        }

        if (mesh && mesh->vertices.size() >= 3) {
            // 本网格槽号 → 全局贴图槽号重映射 (跨网格按 map_kd 去重共享)
            std::vector<uint32_t> slotRemap(mesh->slots.size(), 0);
            for (size_t s = 0; s < mesh->slots.size(); ++s)
                slotRemap[s] = texSlotFor(mesh->slots[s].map_kd, mesh->slots[s].kd);
            // B1: 槽号 → 贴图亮度 (懒计算缓存; <0 = 未知/无贴图 → 不调制)
            std::map<uint32_t, float> slotLum;
            auto lumForSlot = [&](uint32_t slot) -> float {
                auto it = slotLum.find(slot);
                if (it != slotLum.end()) return it->second;
                float lum = -1.0f;
                if (texLumFn && slot != 0 && slot < texSlots.size())
                    lum = texLumFn(texSlots[slot].map_kd);
                slotLum.emplace(slot, lum);
                return lum;
            };
            const size_t nTri = mesh->vertices.size() / 3;
            const size_t nUv = mesh->uvs.size();
            for (size_t t = 0; t < nTri; ++t) {
                // face_range 归一化: 已加载三角形 t → 声称面索引 (比例近似:
                // assimp 不保证 OBJ 面序; 精确面组烘焙 = 场景设计侧职责)
                const uint32_t face = (o.face_count > 0)
                                          ? uint32_t((double(t) * double(o.face_count)) / double(nTri))
                                          : 0;
                const auto [T, eps, mat] = groupForFace(face);
                const uint32_t slot = (t < mesh->tri_slots.size() &&
                                       mesh->tri_slots[t] < slotRemap.size())
                                          ? slotRemap[mesh->tri_slots[t]] : 0;
                // B1: 贴图亮度升温 —— 暗面 (沥青/深色屋顶) 白天吸热更热, 亮面
                // (混凝土/白漆) 反射偏冷; 面组均温上按贴图内容分层 → 红外细节
                float Tb = T;
                if (solarHeatK > 0.0f) {
                    const float lum = lumForSlot(slot);
                    if (lum >= 0.0f)
                        Tb = T + (1.0f - lum) * solarHeatK;
                }
                const vsg::dvec3 a = vsg::dvec3(mesh->vertices[3 * t + 0]) + simcore::toScene(o.position_enu);
                const vsg::dvec3 b = vsg::dvec3(mesh->vertices[3 * t + 1]) + simcore::toScene(o.position_enu);
                const vsg::dvec3 c = vsg::dvec3(mesh->vertices[3 * t + 2]) + simcore::toScene(o.position_enu);
                const vsg::vec2 uva = (3 * t + 0 < nUv) ? mesh->uvs[3 * t + 0] : vsg::vec2(0.0f, 0.0f);
                const vsg::vec2 uvb = (3 * t + 1 < nUv) ? mesh->uvs[3 * t + 1] : vsg::vec2(0.0f, 0.0f);
                const vsg::vec2 uvc = (3 * t + 2 < nUv) ? mesh->uvs[3 * t + 2] : vsg::vec2(0.0f, 0.0f);
                addTri(a, b, c, Tb, eps, mat, uva, uvb, uvc, slot);
            }
            std::printf("[SceneSource] %s: mesh %zu 三角, %zu 材质槽 (贴图 %zu), %zu 面组 (T=%.1fK ε=%.2f)\n",
                        o.object_id.c_str(), nTri, mesh->slots.size(),
                        texSlots.size() - 1, o.thermal_groups.size(),
                        o.thermal_groups.empty() ? o.fallback_temp_k : o.thermal_groups.front().temp_k,
                        o.thermal_groups.empty() ? o.fallback_emissivity
                                                 : o.thermal_groups.front().emissivity);
        } else {
            // 程序化盒体: type → 尺寸; 首面组温度 (面组映射仅网格有意义)
            const vsg::dvec3 half = proceduralHalfExtent(o.type);
            const vsg::dvec3 c = simcore::toScene(o.position_enu) + vsg::dvec3(0.0, half.y, 0.0);
            const auto [T, eps, mat] = groupForFace(0);
            addBox(c, half, T, eps, mat);
            std::printf("[SceneSource] %s: 程序化盒体 (%s), T=%.1fK ε=%.2f @ ENU(%.1f, %.1f, %.1f)\n",
                        o.object_id.c_str(), o.type.c_str(), T, eps,
                        simcore::toScene(o.position_enu).x, simcore::toScene(o.position_enu).y, simcore::toScene(o.position_enu).z);
        }
        const auto rotation=simcore::headingRotation(o.rotation_deg.y,o.rotation_deg.x,o.rotation_deg.z);
        for (size_t i=firstVertex;i<pos.size();++i) {
            const auto p=simcore::toScene(o.position_enu) + rotation*((vsg::dvec3(pos[i])-simcore::toScene(o.position_enu))*o.scale);
            pos[i]=vsg::vec3(p);
        }
    }

    if (pos.empty()) return {};
    bmin=vsg::dvec3(1e30,1e30,1e30); bmax=vsg::dvec3(-1e30,-1e30,-1e30);
    for (const auto& vertex:pos) {
        const vsg::dvec3 p(vertex);
        bmin={std::min(bmin.x,p.x),std::min(bmin.y,p.y),std::min(bmin.z,p.z)};
        bmax={std::max(bmax.x,p.x),std::max(bmax.y,p.y),std::max(bmax.z,p.z)};
    }

    // ---- VSG 组装 (单 draw, index 序 = 画家序; 无深度附件设计, 见 SensorPipeline) ----
    auto posArr = vsg::vec3Array::create(pos.size());
    auto propsArr = vsg::vec2Array::create(props.size());
    auto matArr = vsg::uintArray::create(matIdx.size());
    auto uvArr = vsg::vec2Array::create(uvs.size());
    auto slotArr = vsg::uintArray::create(slotIdx.size());
    auto idxArr = vsg::uintArray::create(idx.size());
    std::memcpy(posArr->dataPointer(), pos.data(), pos.size() * sizeof(vsg::vec3));
    std::memcpy(propsArr->dataPointer(), props.data(), props.size() * sizeof(vsg::vec2));
    std::memcpy(matArr->dataPointer(), matIdx.data(), matIdx.size() * sizeof(uint32_t));
    std::memcpy(uvArr->dataPointer(), uvs.data(), uvs.size() * sizeof(vsg::vec2));
    std::memcpy(slotArr->dataPointer(), slotIdx.data(), slotIdx.size() * sizeof(uint32_t));
    std::memcpy(idxArr->dataPointer(), idx.data(), idx.size() * sizeof(uint32_t));

    auto draw = vsg::VertexIndexDraw::create();
    // binding0=pos, binding1=props, binding2=mat_idx(B2), binding3=uv, binding4=tex_slot
    draw->assignArrays({posArr, propsArr, matArr, uvArr, slotArr});
    draw->assignIndices(idxArr);                     // uint32 → VK_INDEX_TYPE_UINT32
    draw->indexCount = static_cast<uint32_t>(idx.size());
    draw->instanceCount = 1;

    if (texSlots.size() > 1)
        std::printf("[SceneSource] 贴图槽表: %zu 槽 (含缺省, 跨网格去重)\n", texSlots.size());

    ThermalScene ts;
    ts.node = draw;
    ts.materials = std::move(materials);
    ts.tex_slots = std::move(texSlots);
    ts.bound_min = bmin;
    ts.bound_max = bmax;
    ts.has_bounds = true;
    ts.triangle_count = tris;
    return ts;
}

} // namespace sensor
} // namespace rockyenv
