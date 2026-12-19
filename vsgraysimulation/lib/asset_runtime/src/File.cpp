#include <vsgraysim/asset_runtime/File.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#ifdef __linux__
#include <sys/stat.h>
#endif

namespace vsgraysim::asset {
File::File(const std::filesystem::path& name):path(std::filesystem::canonical(name)) {
#ifdef __linux__
    struct stat info{};
    if(::stat(path.c_str(),&info)||!S_ISREG(info.st_mode)||info.st_size<0)
        throw std::runtime_error("invalid asset file: "+path.string());
    bytes=uint64_t(info.st_size);
    version=std::to_string(info.st_dev)+"/"+std::to_string(info.st_ino)+"/"+
        std::to_string(info.st_mtim.tv_sec)+"/"+std::to_string(info.st_mtim.tv_nsec)+"/"+
        std::to_string(info.st_ctim.tv_sec)+"/"+std::to_string(info.st_ctim.tv_nsec);
#else
    bytes=std::filesystem::file_size(path);
    version=std::to_string(std::filesystem::last_write_time(path).time_since_epoch().count());
#endif
    version+="/"+std::to_string(bytes);
}
Key File::key(Kind kind,std::string variant,uint64_t chunk)const {
    return {kind,path.generic_string(),version,std::move(variant),chunk};
}
void File::verify()const {
    const File now(path);
    if(now.path!=path||now.version!=version)throw std::runtime_error("asset changed while loading: "+path.string());
}

ChunkReader::ChunkReader(Cache& cache,File file,Kind kind,uint64_t maximum,size_t blockSize)
    :cache_(cache),file_(std::move(file)),kind_(kind),size_(blockSize) {
    if(!size_||size_>16*1024*1024||file_.bytes>maximum)
        throw std::invalid_argument("invalid asset stream size");
}
void ChunkReader::next() {
    const auto variant="raw/"+std::to_string(size_);
    const auto weigh=[](const Bytes& bytes){return bytes.capacity();};
    auto loader=[&](uint64_t start) {
        return [file=file_,start,size=size_] {
            auto bytes=std::make_shared<Bytes>(size_t(std::min<uint64_t>(size,file.bytes-start)));
            std::ifstream in(file.path,std::ios::binary);
            if(!in.seekg(std::streamoff(start))||
               !in.read(reinterpret_cast<char*>(bytes->data()),std::streamsize(bytes->size())))
                throw std::runtime_error("short read: "+file.path.string());
            file.verify();
            return bytes;
        };
    };
    block_=ahead_.valid()?ahead_.get():
        cache_.load<Bytes>(file_.key(kind_,variant,offset_/size_),loader(offset_),weigh);
    ahead_={};
    if(remaining()>size_)
        ahead_=cache_.request<Bytes>(file_.key(kind_,variant,offset_/size_+1),
                                    loader(offset_+size_),weigh,Priority::Prefetch);
}
void ChunkReader::read(void* dst,size_t count) {
    if(count>remaining()||(count&&!dst))throw std::out_of_range("invalid chunk read");
    auto* out=static_cast<uint8_t*>(dst);
    while(count) {
        if(!block_)next();
        const auto pos=size_t(offset_%size_);
        const auto length=std::min(count,block_->size()-pos);
        std::memcpy(out,block_->data()+pos,length);
        offset_+=length;
        out+=length;
        count-=length;
        if(pos+length==block_->size())block_.reset();
    }
}
}
