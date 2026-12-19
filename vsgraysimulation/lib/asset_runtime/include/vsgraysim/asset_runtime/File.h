#pragma once
#include <vsgraysim/asset_runtime/Cache.h>
#include <filesystem>
#include <vector>

namespace vsgraysim::asset {
// File-backed keys include canonical source, physical file generation and
// decode settings. Call verify after decoding and before publishing.
struct File {
    explicit File(const std::filesystem::path&);
    std::filesystem::path path;
    std::string version;
    uint64_t bytes=0;
    Key key(Kind kind,std::string variant,uint64_t chunk=0)const;
    void verify()const;
};

// A bounded sequential cursor. The caller may retain one block and one
// speculative successor outside the LRU. No asynchronous job borrows it.
class ChunkReader {
public:
    using Bytes=std::vector<uint8_t>;
    ChunkReader(Cache&,File,Kind,uint64_t maximum,size_t blockSize=512*1024);
    uint64_t remaining()const noexcept {return file_.bytes-offset_;}
    void read(void* destination,size_t count);
    void verify()const {file_.verify();}
private:
    Cache& cache_;
    File file_;
    Kind kind_;
    size_t size_;
    uint64_t offset_=0;
    std::shared_ptr<const Bytes> block_;
    Ticket<Bytes> ahead_;
    void next();
};
}
