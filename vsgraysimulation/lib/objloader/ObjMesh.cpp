#include "vsgraysim/core/ObjMesh.h"
#include <glm/geometric.hpp>
#include <spdlog/spdlog.h>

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
// Material definition parsed from a .mtl file.
// ------------------------------------------------------------------------
struct ObjMaterial {
    glm::vec4 diffuse   = glm::vec4(0.7f, 0.7f, 0.7f, 1.0f);  // Kd
    glm::vec4 ambient   = glm::vec4(0.2f, 0.2f, 0.2f, 1.0f);  // Ka
    glm::vec4 specular  = glm::vec4(0.1f, 0.1f, 0.1f, 1.0f);  // Ks
    std::optional<float> shininess,roughness;                // Ns and Pr
    std::optional<float> specularStrength;                    // vsim_specular
    float metallic = 0.0f;                                  // Pm
    bool      has_texture = false;                            // map_Kd present
    std::string texture_path;
};

// Default material used when a .obj has no .mtl or an unknown usemtl.
constexpr const char* kDefaultMtlName = "__vsgraysim_default_mtl__";

// ------------------------------------------------------------------------
// Parse a .mtl file and merge the materials into `out_materials`.
// On failure, logs a detailed warning describing what went wrong so the
// user can fix the .mtl (or its path) without a debugger.
// ------------------------------------------------------------------------
void parseMtlFile(const std::string& mtl_path,
                  std::unordered_map<std::string, ObjMaterial>& out_materials) {
    namespace fs = std::filesystem;
    if (!fs::exists(mtl_path)) {
        spdlog::warn("ObjLoader: .mtl file does not exist: '{}' "
                     "(faces using its materials will fall back to "
                     "default grey)", mtl_path);
        return;
    }
    const auto mtl_size = fs::file_size(mtl_path);
    if (mtl_size == 0) {
        spdlog::warn("ObjLoader: .mtl file is empty: '{}' "
                     "(no materials will be parsed)", mtl_path);
        return;
    }

    std::ifstream in(mtl_path);
    if (!in.is_open()) {
        spdlog::warn("ObjLoader: .mtl file exists but cannot be opened "
                     "(permission denied?): '{}'", mtl_path);
        return;
    }

    std::string line;
    std::string current_name;
    ObjMaterial current;
    bool have_current = false;
    size_t line_no = 0;
    size_t mtl_count = 0;
    size_t warn_count = 0;

    auto flush_current = [&]() {
        if (have_current && !current_name.empty()) {
            out_materials[current_name] = current;
            ++mtl_count;
        }
        have_current = false;
        current = ObjMaterial{};
        current_name.clear();
    };

    while (std::getline(in, line)) {
        ++line_no;
        // Trim leading whitespace (mtl files are often indented).
        size_t p = line.find_first_not_of(" \t");
        if (p == std::string::npos) continue;
        if (line[p] == '#') continue;
        std::istringstream ss(line.substr(p));
        std::string tag;
        ss >> tag;
        if (tag == "newmtl") {
            flush_current();
            ss >> current_name;
            if (current_name.empty()) {
                spdlog::warn("ObjLoader: .mtl '{}' line {}: 'newmtl' with "
                             "no name - skipped", mtl_path, line_no);
                ++warn_count;
                continue;
            }
            have_current = true;
            if (out_materials.count(current_name) > 0) {
                spdlog::debug("ObjLoader: .mtl '{}' line {}: material '{}' "
                              "redefined (later definition wins)",
                              mtl_path, line_no, current_name);
            }
        } else if (tag == "Kd") {
            float r, g, b;
            if (!(ss >> r >> g >> b)) {
                spdlog::warn("ObjLoader: .mtl '{}' line {}: malformed 'Kd' "
                             "(expected 3 floats) - ignored", mtl_path, line_no);
                ++warn_count;
                continue;
            }
            current.diffuse = glm::vec4(r, g, b, 1.0f);
        } else if (tag == "Ka") {
            float r, g, b;
            if (!(ss >> r >> g >> b)) {
                spdlog::warn("ObjLoader: .mtl '{}' line {}: malformed 'Ka' "
                             "(expected 3 floats) - ignored", mtl_path, line_no);
                ++warn_count;
                continue;
            }
            current.ambient = glm::vec4(r, g, b, 1.0f);
        } else if (tag == "Ks") {
            float r, g, b;
            if (!(ss >> r >> g >> b)) {
                spdlog::warn("ObjLoader: .mtl '{}' line {}: malformed 'Ks' "
                             "(expected 3 floats) - ignored", mtl_path, line_no);
                ++warn_count;
                continue;
            }
            current.specular = glm::vec4(r, g, b, 1.0f);
        } else if (tag == "Ns" || tag == "Pr" || tag == "Pm" || tag == "vsim_specular") {
            float value;
            if (!(ss >> value) || !std::isfinite(value)) {
                spdlog::warn("ObjLoader: .mtl '{}' line {}: malformed '{}' "
                             "(expected a finite float) - ignored", mtl_path, line_no, tag);
                ++warn_count;
                continue;
            }
            if (tag == "Ns") current.shininess = std::max(0.f, value);
            if (tag == "Pr") current.roughness = std::clamp(value, 0.f, 1.f);
            if (tag == "Pm") current.metallic = std::clamp(value, 0.f, 1.f);
            if (tag == "vsim_specular") current.specularStrength = std::clamp(value, 0.f, 1.f);
        } else if (tag == "map_Kd") {
            std::string rest;
            std::getline(ss, rest);
            // Strip leading/trailing whitespace.
            size_t a = rest.find_first_not_of(" \t");
            size_t b = rest.find_last_not_of(" \t\r\n");
            if (a != std::string::npos && b != std::string::npos) {
                current.texture_path = rest.substr(a, b - a + 1);
                current.has_texture = true;
                // Verify the texture file exists next to the .mtl; if
                // not, log a warning (we still proceed - the diffuse
                // colour will be used as a flat material).
                fs::path tex_path = fs::path(mtl_path).parent_path() /
                                    current.texture_path;
                if (!fs::exists(tex_path)) {
                    spdlog::debug("ObjLoader: .mtl '{}' line {}: map_Kd "
                                  "texture '{}' not found next to .mtl "
                                  "(will use Kd colour as flat material)",
                                  mtl_path, line_no, current.texture_path);
                }
            }
        }
        // d / Tr / illum / Ni and other optional tags are ignored here.
    }
    flush_current();
    spdlog::info("ObjLoader: parsed '{}' ({} bytes, {} lines, {} materials, "
                 "{} warnings)",
                 mtl_path, mtl_size, line_no, mtl_count, warn_count);
}

} // anonymous namespace

// ------------------------------------------------------------------------
// Public entry point.
// On any failure path, logs a detailed diagnostic block describing what
// went wrong (file missing, file empty, no geometry, parse errors, etc.)
// so the user can fix the .obj without needing a debugger.
// ------------------------------------------------------------------------
std::vector<ObjMeshPart> loadObjMesh(const std::string& path) {
    namespace fs = std::filesystem;

    // ---- 0. Pre-flight checks ----------------------------------------
    if (path.empty()) {
        spdlog::error("ObjLoader: FAILED - empty path");
        return {};
    }
    if (!fs::exists(path)) {
        spdlog::error("ObjLoader: FAILED - file does not exist: '{}'", path);
        return {};
    }
    const auto file_size = fs::file_size(path);
    if (file_size == 0) {
        spdlog::error("ObjLoader: FAILED - file is empty: '{}'", path);
        return {};
    }

    std::ifstream in(path);
    if (!in.is_open()) {
        spdlog::error("ObjLoader: FAILED - file exists but cannot be opened "
                      "(permission denied?): '{}'", path);
        return {};
    }

    const fs::path obj_path(path);
    const std::string obj_dir = obj_path.parent_path().string();
    spdlog::info("ObjLoader: parsing '{}' ({} bytes, dir='{}')",
                 path, file_size, obj_dir);

    // ---- 1. Parse any referenced .mtl files --------------------------
    // We delay parsing until we see the first `mtllib` so we don't pay
    // the cost for models that ship without materials.
    std::unordered_map<std::string, ObjMaterial> materials;
    // Always register a default material so faces with no `usemtl` (or
    // an unknown one) still render with a visible colour.
    materials[kDefaultMtlName] = ObjMaterial{};

    // ---- 2. Stream the .obj ------------------------------------------
    std::vector<glm::vec3> positions;   // v
    std::vector<glm::vec3> normals;     // vn
    std::vector<glm::vec2> texcoords;   // vt (u,v; kept for sensor chain)

    // Buckets keyed by material name.  Using a map preserves insertion
    // order via the iteration pattern below (we use a vector alongside
    // to remember the order so output is deterministic).
    std::unordered_map<std::string, ObjMeshPart> buckets;
    std::vector<std::string> mtl_order;
    std::string current_mtl = kDefaultMtlName;
    buckets[current_mtl] = ObjMeshPart{};
    mtl_order.push_back(current_mtl);

    glm::vec3 bbox_min( 1e30f,  1e30f,  1e30f);
    glm::vec3 bbox_max(-1e30f, -1e30f, -1e30f);

    auto ensure_bucket = [&](const std::string& name) {
        if (buckets.find(name) == buckets.end()) {
            buckets[name] = ObjMeshPart{};
            mtl_order.push_back(name);
        }
    };

    std::string line;
    size_t line_no = 0;
    size_t face_count = 0;
    size_t vt_count = 0;
    size_t skipped_tokens = 0;
    size_t malformed_lines = 0;
    while (std::getline(in, line)) {
        ++line_no;
        if (line.empty()) continue;
        // Skip comments and the BOM if present.
        if (line[0] == '#') continue;
        // Trim leading whitespace.
        size_t p = line.find_first_not_of(" \t");
        if (p == std::string::npos) continue;
        if (p > 0) line = line.substr(p);

        std::istringstream ss(line);
        std::string tag;
        ss >> tag;

        if (tag == "v") {
            float x, y, z;
            if (!(ss >> x >> y >> z)) {
                if (malformed_lines < 10) {
                    spdlog::warn("ObjLoader: '{}' line {}: malformed 'v' "
                                 "(expected 3 floats) - skipped",
                                 path, line_no);
                }
                ++malformed_lines;
                continue;
            }
            positions.emplace_back(x, y, z);
            bbox_min.x = std::min(bbox_min.x, x);
            bbox_min.y = std::min(bbox_min.y, y);
            bbox_min.z = std::min(bbox_min.z, z);
            bbox_max.x = std::max(bbox_max.x, x);
            bbox_max.y = std::max(bbox_max.y, y);
            bbox_max.z = std::max(bbox_max.z, z);
        } else if (tag == "vn") {
            float x, y, z;
            if (!(ss >> x >> y >> z)) {
                if (malformed_lines < 10) {
                    spdlog::warn("ObjLoader: '{}' line {}: malformed 'vn' "
                                 "(expected 3 floats) - skipped",
                                 path, line_no);
                }
                ++malformed_lines;
                continue;
            }
            float len = std::sqrt(x * x + y * y + z * z);
            if (len > 1e-12f) { x /= len; y /= len; z /= len; }
            normals.emplace_back(x, y, z);
        } else if (tag == "vt") {
            // Texture coords: kept for the sensor chain (uv per vertex).
            float u, v;
            if (ss >> u >> v) {
                texcoords.emplace_back(u, v);
                ++vt_count;
            } else {
                ++vt_count;
                continue;
            }
        } else if (tag == "mtllib") {
            std::string mtl_file;
            ss >> mtl_file;
            if (!mtl_file.empty()) {
                fs::path mtl_path = fs::path(obj_dir) / mtl_file;
                if (!fs::exists(mtl_path)) {
                    // Some exporters put the .mtl next to the .obj with
                    // a different basename; try resolving relative to
                    // the .obj itself as a last resort.
                    mtl_path = obj_path;
                    mtl_path.replace_filename(mtl_file);
                }
                if (fs::exists(mtl_path)) {
                    parseMtlFile(mtl_path.string(), materials);
                    // Make sure the default material still exists.
                    if (materials.find(kDefaultMtlName) == materials.end()) {
                        materials[kDefaultMtlName] = ObjMaterial{};
                    }
                } else {
                    spdlog::warn("ObjLoader: '{}' line {}: .mtl '{}' not "
                                 "found next to .obj (tried '{}'). Faces "
                                 "using its materials will fall back to "
                                 "default grey.",
                                 path, line_no, mtl_file, mtl_path.string());
                }
            }
        } else if (tag == "usemtl") {
            std::string name;
            ss >> name;
            if (!name.empty()) {
                if (materials.find(name) == materials.end()) {
                    spdlog::warn("ObjLoader: '{}' line {}: usemtl '{}' "
                                 "references unknown material (no .mtl "
                                 "loaded, or name not defined in .mtl). "
                                 "Using default grey.",
                                 path, line_no, name);
                    // Reuse the default material object so unknown mtl
                    // names still render with a sensible colour.
                    materials[name] = materials[kDefaultMtlName];
                }
                current_mtl = name;
                ensure_bucket(current_mtl);
            }
        } else if (tag == "f") {
            // Parse face vertices.  Each token is `v`, `v/vt`,
            // `v//vn`, or `v/vt/vn` (1-based; negative = relative).
            struct FaceVert { int v; int vt; int vn; };
            std::vector<FaceVert> fv;
            std::string tok;
            while (ss >> tok) {
                FaceVert v{-1, -1, -1};
                bool tok_ok = true;
                // Split on '/'.
                size_t a = 0;
                size_t pos = 0;
                int field = 0;
                while (pos <= tok.size() && field < 3) {
                    size_t next = tok.find('/', pos);
                    std::string num = (next == std::string::npos)
                                      ? tok.substr(pos)
                                      : tok.substr(pos, next - pos);
                    if (!num.empty()) {
                        int idx = 0;
                        try {
                            idx = std::stoi(num);
                        } catch (const std::exception&) {
                            if (malformed_lines < 10) {
                                spdlog::warn("ObjLoader: '{}' line {}: "
                                             "face token '{}' is not a "
                                             "valid integer - skipped",
                                             path, line_no, tok);
                            }
                            ++malformed_lines;
                            tok_ok = false;
                            break;
                        }
                        if (idx > 0)      idx -= 1;
                        else if (idx < 0) {
                            if (field == 0) idx = static_cast<int>(positions.size()) + idx;
                            else if (field == 1) idx = static_cast<int>(texcoords.size()) + idx;
                            else if (field == 2) idx = static_cast<int>(normals.size()) + idx;
                        }
                        if (field == 0) v.v  = idx;
                        else if (field == 1) v.vt = idx;
                        else if (field == 2) v.vn = idx;
                    }
                    field++;
                    if (next == std::string::npos) break;
                    pos = next + 1;
                    a = pos;
                    (void)a;
                }
                if (!tok_ok) continue;
                if (v.v < 0 || v.v >= static_cast<int>(positions.size())) {
                    ++skipped_tokens;
                    if (skipped_tokens <= 5) {
                        spdlog::warn("ObjLoader: '{}' line {}: face vertex "
                                     "index {} out of range [1, {}] - "
                                     "skipped (token='{}')",
                                     path, line_no, v.v + 1,
                                     positions.size(), tok);
                    } else if (skipped_tokens == 6) {
                        spdlog::warn("ObjLoader: '{}' line {}: further "
                                     "out-of-range face vertex warnings "
                                     "suppressed", path, line_no);
                    }
                    continue;
                }
                fv.push_back(v);
            }
            if (fv.size() < 3) {
                if (malformed_lines < 10) {
                    spdlog::debug("ObjLoader: '{}' line {}: face has <3 "
                                  "valid vertices ({}) - skipped",
                                  path, line_no, fv.size());
                }
                continue;
            }
            ++face_count;

            // Fan triangulation: triangle (fv[0], fv[k], fv[k+1]).
            ObjMeshPart& bucket = buckets[current_mtl];
            for (size_t k = 1; k + 1 < fv.size(); ++k) {
                const FaceVert& a = fv[0];
                const FaceVert& b = fv[k];
                const FaceVert& c = fv[k + 1];
                glm::vec3 p0 = positions[a.v];
                glm::vec3 p1 = positions[b.v];
                glm::vec3 p2 = positions[c.v];

                // Use the .obj-provided normal when available, else
                // compute a face normal from the cross product.
                glm::vec3 n0, n1, n2;
                auto face_n = [&]() {
                    glm::vec3 e1 = p1 - p0;
                    glm::vec3 e2 = p2 - p0;
                    const auto cross = glm::cross(e1, e2);
                    glm::vec3 n = cross / glm::length(cross);
                    if (!std::isfinite(n.x) || !std::isfinite(n.y) ||
                        !std::isfinite(n.z)) {
                        n = glm::vec3(0.0f, 1.0f, 0.0f);
                    }
                    return n;
                };
                if (a.vn >= 0 && a.vn < static_cast<int>(normals.size()))
                    n0 = normals[a.vn];
                else n0 = face_n();
                if (b.vn >= 0 && b.vn < static_cast<int>(normals.size()))
                    n1 = normals[b.vn];
                else n1 = face_n();
                if (c.vn >= 0 && c.vn < static_cast<int>(normals.size()))
                    n2 = normals[c.vn];
                else n2 = face_n();

                uint32_t base = static_cast<uint32_t>(bucket.positions.size());
                bucket.positions.push_back(p0);  bucket.normals.push_back(n0);
                bucket.positions.push_back(p1);  bucket.normals.push_back(n1);
                bucket.positions.push_back(p2);  bucket.normals.push_back(n2);
                auto push_uv = [&](const FaceVert& fv0) {
                    if (fv0.vt >= 0 && fv0.vt < static_cast<int>(texcoords.size()))
                        bucket.uvs.push_back(texcoords[fv0.vt]);
                    else
                        bucket.uvs.push_back(glm::vec2(0.0f, 0.0f));
                };
                push_uv(a); push_uv(b); push_uv(c);
                bucket.indices.push_back(base + 0);
                bucket.indices.push_back(base + 1);
                bucket.indices.push_back(base + 2);
            }
        }
        // o / g / s / l / etc. are ignored.
    }

    // ---- 3. Assemble the scene graph ---------------------------------
    // Log a per-stage summary so we can diagnose files that parse but
    // produce no geometry (e.g. only comments/empty lines, or all face
    // indices out of range).
    spdlog::info("ObjLoader: '{}' parse summary: lines={}, v={}, vn={}, "
                 "vt={}, f={}, materials={}, skipped_tokens={}, "
                 "malformed_lines={}",
                 path, line_no, positions.size(), normals.size(),
                 vt_count, face_count, materials.size(), skipped_tokens,
                 malformed_lines);

    size_t total_verts = 0, total_idx = 0;
    for (const auto& kv : buckets) {
        total_verts += kv.second.positions.size();
        total_idx   += kv.second.indices.size();
    }
    if (total_verts == 0 || total_idx == 0) {
        // Distinguish the various reasons we might have ended up with
        // no geometry so the user knows how to fix the file.
        if (positions.empty()) {
            spdlog::error("ObjLoader: FAILED - no 'v' vertices found in "
                          "'{}' (lines={}, malformed={}). The file may "
                          "be empty, all comments, or not a Wavefront "
                          ".obj at all.", path, line_no, malformed_lines);
        } else if (face_count == 0) {
            spdlog::error("ObjLoader: FAILED - file has {} vertices but "
                          "0 valid faces in '{}' (skipped_tokens={}, "
                          "malformed_lines={}). All 'f' lines may be "
                          "malformed or reference out-of-range indices.",
                          positions.size(), path, skipped_tokens,
                          malformed_lines);
        } else {
            spdlog::error("ObjLoader: FAILED - {} faces parsed but 0 "
                          "vertices after triangulation in '{}' (this "
                          "shouldn't happen - please report).",
                          face_count, path);
        }
        return {};
    }

    std::vector<ObjMeshPart> result;
    for (const auto& name : mtl_order) {
        const auto it=buckets.find(name);
        if (it==buckets.end() || it->second.positions.empty()) continue;
        const auto material=materials.find(name);
        const auto& mat=material!=materials.end()?material->second:materials.at(kDefaultMtlName);
        it->second.material={name,mat.diffuse,mat.texture_path};
        it->second.roughness=mat.roughness;
        // Diffuse-only photogrammetry often carries Ns even when Ks disables
        // the specular lobe. Preserve that opt-out in the native PBR import.
        if(mat.specularStrength)
            it->second.specularStrength=*mat.specularStrength;
        else if(mat.specular.x==0.f&&mat.specular.y==0.f&&mat.specular.z==0.f)
            it->second.specularStrength=0.f;
        if (!it->second.roughness && mat.shininess)
            it->second.roughness=std::sqrt(2.f/(*mat.shininess+2.f));
        it->second.metallic=mat.metallic;
        result.push_back(std::move(it->second));
    }
    spdlog::info("ObjLoader: '{}' -> {} verts, {} tris, {} faces, "
                 "{}/{} materials, bbox=({:.1f},{:.1f},{:.1f}).."
                 "({:.1f},{:.1f},{:.1f})",
                 path, total_verts, total_idx / 3, face_count,
                 result.size(), materials.size(),
                 bbox_min.x, bbox_min.y, bbox_min.z,
                 bbox_max.x, bbox_max.y, bbox_max.z);
    return result;
}

} // namespace vsgraysim
