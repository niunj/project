#include "GpuCacheLedger.h"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace vsgraysim::render {
namespace {
constexpr off_t members=256, base=4096;
struct File {
    int fd=-1;
    ~File(){if(fd>=0)close(fd);}
};
int openPrivate(const std::string& path) {
    int fd=open(path.c_str(),O_CLOEXEC|O_RDWR|O_NOFOLLOW|O_CREAT,0600);
    if(fd<0)return -1;
    struct stat st{};
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||st.st_nlink!=1||(st.st_mode&077)){
        close(fd);
        return -1;
    }
    return fd;
}
bool lock(int fd,off_t begin,off_t bytes,short mode=F_WRLCK){
    struct flock f{};
    f.l_type=mode;f.l_whence=SEEK_SET;f.l_start=begin;f.l_len=bytes;
    return fcntl(fd,F_OFD_SETLK,&f)==0;
}
off_t place(int fd,off_t start,off_t end,off_t bytes){
    for(int attempt=0;start<=end-bytes&&attempt<512;++attempt){
        if(lock(fd,start,bytes))return start;
        if(errno!=EAGAIN&&errno!=EACCES)return 0;
        struct flock f{};
        f.l_type=F_WRLCK;f.l_whence=SEEK_SET;f.l_start=start;f.l_len=bytes;
        if(fcntl(fd,F_OFD_GETLK,&f))return 0;
        if(f.l_type!=F_UNLCK){
            if(f.l_len<=0||f.l_start>end||f.l_len>end-f.l_start)return 0;
            start=f.l_start+f.l_len;
        }
    }
    return 0;
}
}
GpuCacheLedger::GpuCacheLedger(std::string name,uint64_t requested){
    if(name.empty()||name.find_first_not_of("0123456789abcdef-")!=std::string::npos||
       !requested||requested>(1ull<<40))throw std::invalid_argument("invalid compute ledger");
    path_="/dev/shm/voxel-compute-v1-"+std::to_string(geteuid())+"-"+name;
    File file{openPrivate(path_)};
    if(file.fd<0)throw std::runtime_error("compute ledger unavailable");
    // First active device establishes the cap. Retain a shared header lock
    // across its clients. No stale file contents survive a fresh cohort.
    if(lock(file.fd,0,1)){
        if(pwrite(file.fd,&requested,sizeof(requested),0)!=sizeof(requested))
            throw std::runtime_error("compute limit write failed");
    }
    struct flock header{};
    header.l_type=F_RDLCK;header.l_whence=SEEK_SET;header.l_len=1;
    if(fcntl(file.fd,F_OFD_SETLKW,&header)||
       pread(file.fd,&limit_,sizeof(limit_),0)!=sizeof(limit_)||!limit_||limit_>(1ull<<40)||
       !(slot_=int(place(file.fd,1,members+1,1))))throw std::runtime_error("compute registry unavailable");
    member_=file.fd;file.fd=-1;
    publishBytes(0);
}
GpuCacheLedger::~GpuCacheLedger(){if(member_>=0)close(member_);}
void GpuCacheLedger::publishBytes(uint64_t bytes)const noexcept{
    // Separate from the persistent cohort limit. Dead slots are ignored,
    // even if the process disappeared between allocation and retirement.
    while(pwrite(member_,&bytes,sizeof(bytes),slot_*sizeof(bytes))<0&&errno==EINTR){}
}
uint64_t GpuCacheLedger::residentBytes()const noexcept{
    uint64_t usage[members+1]{};
    if(pread(member_,usage,sizeof(usage),0)<0)return 0;
    uint64_t total=0;
    auto add=[&](uint64_t n){total+=std::min(n,UINT64_MAX-total);};
    add(usage[slot_]); // F_OFD_GETLK omits locks on this open description
    for(off_t pos=1;pos<=members;){
        struct flock f{};
        f.l_type=F_WRLCK;f.l_whence=SEEK_SET;f.l_start=pos;f.l_len=members+1-pos;
        if(fcntl(member_,F_OFD_GETLK,&f)||f.l_type==F_UNLCK||f.l_start<pos||f.l_start>members)break;
        add(usage[f.l_start]);
        pos=f.l_start+1;
    }
    // Each exported image retains its original OFD through the last importer.
    const auto end=base+off_t(limit_);
    for(off_t pos=base;pos<end;){
        struct flock f{};
        f.l_type=F_WRLCK;f.l_whence=SEEK_SET;f.l_start=pos;f.l_len=end-pos;
        if(fcntl(member_,F_OFD_GETLK,&f)||f.l_type==F_UNLCK||f.l_start<pos||
           f.l_len<=0||f.l_len>end-f.l_start)break;
        add(f.l_len);
        pos=f.l_start+f.l_len;
    }
    return total;
}
unsigned GpuCacheLedger::clients()const noexcept{
    unsigned count=1;
    for(off_t pos=1;pos<=members;){
        struct flock f{};
        f.l_type=F_WRLCK;f.l_whence=SEEK_SET;f.l_start=pos;f.l_len=members+1-pos;
        if(fcntl(member_,F_OFD_GETLK,&f)||f.l_type==F_UNLCK||f.l_start<pos||f.l_start>members)break;
        ++count;
        pos=f.l_start+1;
    }
    return count;
}
int GpuCacheLedger::reserveFd(uint64_t bytes)const noexcept{
    if(!bytes||bytes>limit_)return -1;
    int fd=openPrivate(path_);
    if(fd<0)return -1;
    if(lock(fd,0,1,F_RDLCK)&&place(fd,base,base+limit_,bytes))return fd;
    close(fd);
    return -1;
}
std::shared_ptr<void> GpuCacheLedger::reserve(uint64_t bytes)const noexcept try {
    auto file=std::make_shared<File>();
    file->fd=reserveFd(bytes);
    return file->fd>=0?file:nullptr;
} catch(...) {return {};}
}
