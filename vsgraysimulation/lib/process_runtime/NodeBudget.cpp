#include <vsgraysim/process/NodeBudget.h>
#include <algorithm>
#include <cstdlib>
#include <fcntl.h>
#include <sched.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace vsgraysim::process {
namespace {
struct Slot {uint64_t cpu,ram,gpu;};
constexpr int slotCount=128;
void failed(){throw std::system_error(errno,std::generic_category(),"node resource ledger");}
uint64_t cap(const char* key,uint64_t fallback){
    const char* p=std::getenv(key);
    if(!p||!*p||*p=='-')return fallback;
    char* end=nullptr;
    const auto v=std::strtoull(p,&end,10);
    return *end||!v?fallback:std::min<uint64_t>(v,fallback);
}
}
NodeBudget::NodeBudget(Resources capacity,std::string path)
    :path_(path.empty()?"/dev/shm/vsgraysim-node-v1-"+std::to_string(geteuid()):std::move(path)),capacity_(capacity){}
Resources NodeBudget::hostCapacity(){
    cpu_set_t cpus;
    auto cores=sched_getaffinity(0,sizeof(cpus),&cpus)==0?CPU_COUNT(&cpus):sysconf(_SC_NPROCESSORS_ONLN);
    auto ram=(uint64_t(sysconf(_SC_PHYS_PAGES))*sysconf(_SC_PAGESIZE))>>20;
    return {unsigned(cap("VSGRAYSIM_NODE_CPU",std::max(1L,cores))),
            cap("VSGRAYSIM_NODE_RAM_MIB",ram-ram/8),cap("VSGRAYSIM_NODE_GPU_MIB",UINT64_MAX)};
}
NodeBudget::Token::~Token(){if(fd>=0)close(fd);}
std::shared_ptr<NodeBudget::Token> NodeBudget::scan(Resources cost,Resources& sum) const {
    auto token=std::make_shared<Token>();
    const int fd=token->fd=open(path_.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW|O_CREAT,0600);
    if(fd<0)failed();
    struct stat st{};
    if(fstat(fd,&st))failed();
    if(!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||st.st_nlink!=1||(st.st_mode&077))
        throw std::runtime_error("unsafe node ledger");
    while(flock(fd,LOCK_EX)<0)if(errno!=EINTR)failed();
    off_t vacant=-1;
    for(off_t offset=0;offset<off_t(slotCount*sizeof(Slot));offset+=sizeof(Slot)){
        struct flock lock{};
        lock.l_type=F_WRLCK;lock.l_whence=SEEK_SET;lock.l_start=offset;lock.l_len=sizeof(Slot);
        if(fcntl(fd,F_OFD_GETLK,&lock)<0)failed();
        if(lock.l_type==F_UNLCK){if(vacant<0)vacant=offset;continue;}
        Slot slot{};
        if(pread(fd,&slot,sizeof(slot),offset)!=sizeof(slot))failed();
        if(slot.cpu>UINT32_MAX-sum.cpu||slot.ram>UINT64_MAX-sum.ramMiB||slot.gpu>UINT64_MAX-sum.gpuMiB)
            throw std::overflow_error("invalid node reservation");
        sum.cpu+=slot.cpu;sum.ramMiB+=slot.ram;sum.gpuMiB+=slot.gpu;
    }
    if((!cost.cpu&&!cost.ramMiB&&!cost.gpuMiB)||vacant<0||cost.cpu>capacity_.cpu||sum.cpu>capacity_.cpu-cost.cpu||
       cost.ramMiB>capacity_.ramMiB||sum.ramMiB>capacity_.ramMiB-cost.ramMiB||
       cost.gpuMiB>capacity_.gpuMiB||sum.gpuMiB>capacity_.gpuMiB-cost.gpuMiB)return {};
    struct flock lock{};
    lock.l_type=F_WRLCK;lock.l_whence=SEEK_SET;lock.l_start=vacant;lock.l_len=sizeof(Slot);
    Slot slot{cost.cpu,cost.ramMiB,cost.gpuMiB};
    if(pwrite(fd,&slot,sizeof(slot),vacant)!=sizeof(slot)||fcntl(fd,F_OFD_SETLK,&lock)<0)failed();
    if(flock(fd,LOCK_UN))failed();
    return token;
}
Resources NodeBudget::used() const {Resources used;scan({},used);return used;}
std::shared_ptr<NodeBudget::Token> NodeBudget::reserve(Resources cost) const {
    Resources used;
    return scan(cost,used);
}
}
