#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vsgraysim::sdk {
// The catalog owns metadata, never source files. One file may have several roles.
struct ResourceSource {
    std::string category;
    std::filesystem::path path;
};
struct ResourceRecord : ResourceSource {
    std::string generation;
    uint64_t bytes;
};
struct Computation {
    std::string category, algorithm, parameters;
    uint32_t version=1;
    std::vector<ResourceSource> inputs; // ordered. Include every external dependency.
    uint64_t expectedBytes=0; // zero for a variable-size result
};
struct ResourceStats {
    uint64_t sources=0, products=0, bytes=0;
    uint64_t hits=0, builds=0, corrupt=0, bypass=0; // current instance
};
struct ResourceGroup {
    std::string category;
    uint64_t count, bytes;
};
class Resources {
public:
    using Bytes=std::vector<uint8_t>;
    using Builder=std::function<Bytes()>;
    explicit Resources(const std::filesystem::path& directory,uint64_t budget=2ull<<30);
    ~Resources();
    Resources(const Resources&)=delete;
    Resources& operator=(const Resources&)=delete;
    static Resources& shared();
    bool enabled() const;
    void index(const std::vector<ResourceSource>&);
    // Explicit bulk import only. The engine never walks a library per frame.
    void indexLibrary(const std::filesystem::path& root);
    // Read the project and its local, explicitly referenced asset manifests.
    void indexScene(const std::filesystem::path& scene);
    std::vector<ResourceRecord> find(const std::string& category,size_t limit=100,size_t offset=0) const;
    std::vector<ResourceGroup> groups(bool computed) const;
    // Only deterministic CPU bytes. Do not persist GPU handles or live world state.
    Bytes reuse(const Computation&,const Builder&);
    // Small, deterministic frame jobs only. Recompute on lock contention
    // rather than queueing a frame behind unrelated bulk data or a peer.
    Bytes reuseInteractive(const Computation&,const Builder&);
    ResourceStats stats() const;
    void trim(uint64_t targetBytes);
    void invalidate(const std::filesystem::path& source);
private:
    Bytes reuseImpl(const Computation&,const Builder&,bool interactive);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
