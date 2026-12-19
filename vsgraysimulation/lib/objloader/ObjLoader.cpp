#include "vsgraysim/core/ObjMesh.h"
#include "vsgraysim/core/ObjLoader.h"

#include <spdlog/spdlog.h>

#include <vsg/core/Array.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/maths/vec3.h>
#include <vsg/maths/vec4.h>
#include <vsg/utils/Builder.h>
#include <vsg/io/Options.h>
#include <vsg/io/VSG.h>
#include <vsg/io/read.h>
#include <vsg/io/write.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace vsgraysim {

namespace {

namespace fs = std::filesystem;

// ------------------------------------------------------------------------
// Binary cache (.vsgb) helpers.
//
// Parsing the project's large .obj files (Desert 95MB, Taipei 298MB)
// takes 5-10s per launch.  After a successful parse the resulting
// vsg::Node is serialised with vsg::write() to "<obj>.vsgb" (native
// VSG binary) and a small "<obj>.vsgb.meta" sidecar records the content
// fingerprint of the .obj and its sibling .mtl files.  On the next
// launch the cache is loaded with vsg::read_cast() as long as the
// fingerprint still matches, skipping the parse entirely.
// ------------------------------------------------------------------------

constexpr const char* kVsgbCacheExt = ".vsgb";
constexpr const char* kVsgbMetaExt  = ".vsgb.meta";
constexpr const char* kVsgbSlotsExt = ".vsgb.slots";   // 材质槽清单 sidecar

fs::path vsgbCachePath(const fs::path& obj) { return fs::path(obj.string() + kVsgbCacheExt); }
fs::path vsgbMetaPath(const fs::path& obj)  { return fs::path(obj.string() + kVsgbMetaExt); }
fs::path vsgbSlotsPath(const fs::path& obj) { return fs::path(obj.string() + kVsgbSlotsExt); }

/// Fingerprint of a file: 64-bit FNV-1a hash of the content plus its
/// size.  Content-based (not mtime) so that build-time copies or syncs
/// that refresh timestamps do not invalidate the cache; the cache only
/// goes stale when the content actually changes.
std::string fileStamp(const fs::path& p) {
    std::error_code ec;
    const auto s = fs::file_size(p, ec);
    if (ec) return {};
    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) return {};
    uint64_t h = 1469598103934665603ull;  // FNV-1a offset basis
    char buf[65536];
    while (in) {
        in.read(buf, sizeof(buf));
        const std::streamsize n = in.gcount();
        for (std::streamsize i = 0; i < n; ++i) {
            h ^= static_cast<unsigned char>(buf[i]);
            h *= 1099511628211ull;  // FNV-1a prime
        }
    }
    if (!in.eof()) return {};
    return std::to_string(h) + "|" + std::to_string(s);
}

/// Files whose modification invalidates the cache: the .obj itself plus
/// every .mtl sitting next to it.
std::vector<fs::path> cacheSourceFiles(const fs::path& obj) {
    std::vector<fs::path> files{ obj };
    std::error_code ec;
    const fs::path dir = obj.parent_path();
    for (auto it = fs::directory_iterator(dir, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (it->path().extension() == ".mtl") files.push_back(it->path());
    }
    return files;
}

/// Write the fingerprint sidecar for a just-written cache.
void writeCacheMeta(const fs::path& obj) {
    const fs::path meta = vsgbMetaPath(obj);
    std::ofstream out(meta, std::ios::trunc);
    if (!out.is_open()) {
        spdlog::warn("ObjLoader: cannot write cache meta '{}'", meta.string());
        return;
    }
    for (const auto& f : cacheSourceFiles(obj)) {
        out << f.filename().string() << "|" << fileStamp(f) << "\n";
    }
}

/// True when the sidecar exists and every recorded fingerprint matches
/// the current state of the source files.
bool cacheMetaMatches(const fs::path& obj) {
    const fs::path meta = vsgbMetaPath(obj);
    std::ifstream in(meta);
    if (!in.is_open()) return false;
    std::map<std::string, std::string> expected;
    std::string line;
    while (std::getline(in, line)) {
        const size_t bar = line.find('|');
        if (bar == std::string::npos) continue;
        expected[line.substr(0, bar)] = line.substr(bar + 1);
    }
    const auto files = cacheSourceFiles(obj);
    if (files.size() != expected.size()) return false;
    for (const auto& f : files) {
        const auto it = expected.find(f.filename().string());
        if (it == expected.end()) return false;
        if (it->second != fileStamp(f)) return false;
    }
    return true;
}

/// Write the material-slot sidecar (one line per root child, same order):
///   name|KdR|KdG|KdB|map_kd
void writeSlotsSidecar(const fs::path& obj,
                       const std::vector<ObjMaterialSlot>& slots) {
    std::ofstream out(vsgbSlotsPath(obj), std::ios::trunc);
    if (!out.is_open()) {
        spdlog::warn("ObjLoader: cannot write slots sidecar '{}'",
                     vsgbSlotsPath(obj).string());
        return;
    }
    for (const auto& s : slots) {
        out << s.name << '|' << s.diffuse.x << '|' << s.diffuse.y << '|'
            << s.diffuse.z << '|' << s.map_kd << '\n';
    }
}

/// Read the material-slot sidecar; false when absent/corrupt.
bool readSlotsSidecar(const fs::path& obj,
                      std::vector<ObjMaterialSlot>& slots) {
    std::ifstream in(vsgbSlotsPath(obj));
    if (!in.is_open()) return false;
    slots.clear();
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        const size_t p1 = line.find('|');
        const size_t p2 = (p1 == std::string::npos) ? std::string::npos : line.find('|', p1 + 1);
        const size_t p3 = (p2 == std::string::npos) ? std::string::npos : line.find('|', p2 + 1);
        const size_t p4 = (p3 == std::string::npos) ? std::string::npos : line.find('|', p3 + 1);
        if (p4 == std::string::npos) return false;   // corrupt → re-parse
        ObjMaterialSlot s;
        s.name = line.substr(0, p1);
        try {
            s.diffuse.x = std::stof(line.substr(p1 + 1, p2 - p1 - 1));
            s.diffuse.y = std::stof(line.substr(p2 + 1, p3 - p2 - 1));
            s.diffuse.z = std::stof(line.substr(p3 + 1, p4 - p3 - 1));
        } catch (const std::exception&) {
            return false;
        }
        s.map_kd = line.substr(p4 + 1);
        slots.push_back(std::move(s));
    }
    // An empty sidecar is legitimate (model without materials).
    return true;
}

/// Options with the native VSG reader/writer guaranteed to be present
/// (needed to read/write .vsgb regardless of what the caller provided).
vsg::ref_ptr<vsg::Options> cacheOptions(vsg::ref_ptr<vsg::Options> options) {
    auto opts = options ? options : vsg::Options::create();
    for (const auto& rw : opts->readerWriters) {
        if (dynamic_cast<vsg::VSG*>(rw.get())) return opts;
    }
    opts->add(vsg::VSG::create());
    return opts;
}

// ------------------------------------------------------------------------
// Build a vsg::StateGroup + vsg::VertexIndexDraw for one material
// bucket, configured with the material's diffuse colour.
// Returns null (and logs the reason) on failure.
// ------------------------------------------------------------------------
vsg::ref_ptr<vsg::Node>
buildMaterialNode(const std::string& mtl_name,
                  const ObjMeshPart& bucket,
                  vsg::ref_ptr<vsg::Options> options) {
    if (bucket.positions.empty()) {
        spdlog::warn("ObjLoader: buildMaterialNode('{}') - no vertices, "
                     "skipping", mtl_name);
        return {};
    }
    if (bucket.indices.empty()) {
        spdlog::warn("ObjLoader: buildMaterialNode('{}') - no indices, "
                     "skipping", mtl_name);
        return {};
    }
    // Sanity check: normals array must match verts array (we generate
    // one normal per vertex in the triangulation step).
    if (bucket.normals.size() != bucket.positions.size()) {
        spdlog::warn("ObjLoader: buildMaterialNode('{}') - normal/vertex "
                     "count mismatch (verts={}, norms={}). Regenerating "
                     "face normals.", mtl_name, bucket.positions.size(),
                     bucket.normals.size());
        // Fall back: rebuild normals as flat face normals.  This
        // shouldn't happen in practice but protects against bugs in
        // the face parser.
        std::vector<glm::vec3> fixed_norms = bucket.normals;
        fixed_norms.resize(bucket.positions.size(), glm::vec3(0.0f, 1.0f, 0.0f));
        ObjMeshPart fixed = bucket;
        fixed.normals = std::move(fixed_norms);
        return buildMaterialNode(mtl_name, fixed, options);
    }

    static_assert(sizeof(glm::vec3) == sizeof(vsg::vec3));
    static_assert(sizeof(glm::vec2) == sizeof(vsg::vec2));
    auto vsg_verts = vsg::vec3Array::create(bucket.positions.size());
    std::memcpy(vsg_verts->dataPointer(), bucket.positions.data(),
                bucket.positions.size() * sizeof(vsg::vec3));
    auto vsg_norms = vsg::vec3Array::create(bucket.normals.size());
    std::memcpy(vsg_norms->dataPointer(), bucket.normals.data(),
                bucket.normals.size() * sizeof(vsg::vec3));
    auto vsg_idx = vsg::uintArray::create(bucket.indices.size());
    std::memcpy(vsg_idx->dataPointer(), bucket.indices.data(),
                bucket.indices.size() * sizeof(uint32_t));

    // Optional uv channel (binding2): present only when every vertex has
    // a texcoord (no-uv .obj files keep the 2-array layout unchanged).
    vsg::ref_ptr<vsg::vec2Array> vsg_uvs;
    if (bucket.uvs.size() == bucket.positions.size()) {
        vsg_uvs = vsg::vec2Array::create(bucket.uvs.size());
        std::memcpy(vsg_uvs->dataPointer(), bucket.uvs.data(),
                    bucket.uvs.size() * sizeof(vsg::vec2));
    }

    auto vid = vsg::VertexIndexDraw::create();
    if (vsg_uvs) vid->assignArrays({vsg_verts, vsg_norms, vsg_uvs});
    else         vid->assignArrays({vsg_verts, vsg_norms});
    vid->assignIndices(vsg_idx);
    vid->indexCount    = static_cast<uint32_t>(bucket.indices.size());
    vid->instanceCount = 1;

    auto builder = vsg::Builder::create();
    builder->options = options ? options : vsg::Options::create();

    vsg::StateInfo si;
    si.lighting = true;
    auto sg = builder->createStateGroup(si);
    if (!sg) {
        spdlog::error("ObjLoader: buildMaterialNode('{}') - "
                      "Builder::createStateGroup returned null (verts={}, "
                      "idx={}, lighting=1). This usually means the vsg::Builder "
                      "failed to find a Phong shader set in the options.",
                      mtl_name, bucket.positions.size(), bucket.indices.size());
        return {};
    }
    sg->addChild(vid);
    // Log the material colour so we can verify it was parsed; the
    // Phong shader's default diffuse is mid-grey, but the geometry is
    // still visible.  A future improvement could push mat.diffuse into
    // a uniform via a custom DescriptorSet.
    spdlog::debug("ObjLoader: mtl '{}' diffuse=({:.2f},{:.2f},{:.2f}) "
                  "verts={} idx={}",
                  mtl_name, bucket.material.diffuse.x, bucket.material.diffuse.y, bucket.material.diffuse.z,
                  bucket.positions.size(), bucket.indices.size());
    return sg;
}

} // anonymous namespace

vsg::ref_ptr<vsg::Node>
loadObjNode(const std::string& path, vsg::ref_ptr<vsg::Options> options,
            std::vector<ObjMaterialSlot>* out_slots, const std::vector<ObjMeshPart>* parsed) {
    if (out_slots) out_slots->clear();
    const fs::path obj_path(path);
    if (!fs::is_regular_file(obj_path)) return {};
    auto cache_opts = cacheOptions(options);

    // ---- 0b. Binary cache (.vsgb) ------------------------------------
    // If a valid cached parse exists, load it and skip the whole parse.
    // When the caller requests material slots, the slots sidecar must
    // also exist (caches written before uv/slot support are stale then).
    const fs::path cache_path = vsgbCachePath(obj_path);
    const bool slots_needed = (out_slots != nullptr);
    if (fs::exists(cache_path) && cacheMetaMatches(obj_path) &&
        (!slots_needed || readSlotsSidecar(obj_path, *out_slots))) {
        auto cached = vsg::read_cast<vsg::Node>(cache_path.string(), cache_opts);
        if (cached) {
            spdlog::info("ObjLoader: loaded cached '{}' ({} bytes)",
                         cache_path.string(), fs::file_size(cache_path));
            return cached;
        }
        spdlog::warn("ObjLoader: cache read failed for '{}' - "
                     "re-parsing source", cache_path.string());
    } else if (fs::exists(cache_path)) {
        spdlog::info("ObjLoader: cache '{}' exists but sources changed - "
                     "re-parsing", cache_path.string());
    }

    if (out_slots) out_slots->clear();

    const auto decoded=parsed?std::vector<ObjMeshPart>{}:loadObjMesh(path);
    const auto& inputs=parsed?*parsed:decoded;
    auto root=vsg::Group::create();
    for (const auto& bucket : inputs) {
        auto node=buildMaterialNode(bucket.material.name,bucket,options);
        if (node) {
            root->addChild(node);
            if (out_slots) {
                const auto& color=bucket.material.diffuse;
                out_slots->push_back({bucket.material.name,{color.r,color.g,color.b,color.a},bucket.material.map_kd});
            }
        } else {
            spdlog::warn("ObjLoader: '{}' - buildMaterialNode failed for "
                         "material '{}' ({} verts, {} idx)", path, bucket.material.name,
                         bucket.positions.size(), bucket.indices.size());
        }
    }
    if (root->children.empty()) return {};

    // ---- 4. Write the binary cache for next launch -------------------
    if (vsg::write(root, cache_path.string(), cache_opts)) {
        writeCacheMeta(obj_path);
        if (out_slots) writeSlotsSidecar(obj_path, *out_slots);
        spdlog::info("ObjLoader: wrote cache '{}'", cache_path.string());
    } else {
        spdlog::warn("ObjLoader: failed to write cache '{}' - "
                     "will re-parse next launch", cache_path.string());
    }

    return root;
}

} // namespace vsgraysim
