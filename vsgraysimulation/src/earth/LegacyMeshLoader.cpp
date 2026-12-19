#include "ImportedVoxelMesh.h"
#include <filesystem>
#include <stdexcept>
#ifdef VOXEL_LEGACY_READER
#include <dlfcn.h>
#endif

namespace vsgraysim::earth::detail {
#ifdef VOXEL_LEGACY_READER
namespace {
// Internal C++ module built with the same asset headers and toolchain. Pin
// it for the process lifetime: cached image deleters can outlive an import.
using Decode=void (*)(const std::string&,const glm::dmat4&,const assets::CornerSink&);
Decode locateReader() {
    namespace fs=std::filesystem;
    std::error_code ec;
    auto directory=fs::read_symlink("/proc/self/exe",ec).parent_path();
    const fs::path built=VOXEL_LEGACY_READER;
    const auto installed=directory/".."/"lib"/"voxel"/built.filename();
    const auto path=(!ec&&fs::is_regular_file(installed))?installed:built;
    auto* module=dlopen(path.c_str(),RTLD_NOW|RTLD_LOCAL);
    if(!module)throw std::runtime_error(std::string("Legacy mesh reader unavailable. Supply a .native.glb sidecar or install the reader. ")+dlerror());
    auto decode=reinterpret_cast<Decode>(dlsym(module,"voxelDecodeLegacyMeshV1"));
    if(!decode) {
        dlclose(module);
        throw std::runtime_error("Incompatible legacy mesh reader ABI");
    }
    return decode;
}
}
#endif
void streamLegacyMesh(const std::string& path,const glm::dmat4& transform,const assets::CornerSink& emit) {
#ifdef VOXEL_LEGACY_READER
    static const auto decode=locateReader();
    decode(path,transform,emit);
#else
    throw std::runtime_error("Legacy reader disabled. Supply a .native.glb, .native.gltf or .native.obj sidecar for "+path);
#endif
}
}
