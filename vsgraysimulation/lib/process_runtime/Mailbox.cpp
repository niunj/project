#include <vsgraysim/process/Mailbox.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <new>
#include <stdexcept>
#include <system_error>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vsgraysim::process {
struct Mailbox::Header {
    pthread_mutex_t mutex;
    uint64_t sequence;
    size_t meta,bytes;
};
namespace {
void check(int rc){if(rc)throw std::system_error(rc,std::generic_category(),"shared mailbox");}
struct Lock {
    pthread_mutex_t* m;
    explicit Lock(pthread_mutex_t* p,bool wait):m(p) {
        // Even a SIGSTOP in the peer must not indefinitely block the host.
        int rc;
        if(wait){
            timespec deadline{};
            if(clock_gettime(CLOCK_REALTIME,&deadline))check(errno);
            deadline.tv_nsec+=20000000;
            if(deadline.tv_nsec>=1000000000){++deadline.tv_sec;deadline.tv_nsec-=1000000000;}
            rc=pthread_mutex_timedlock(m,&deadline);
        }else rc=pthread_mutex_trylock(m);
        if(rc==EBUSY){m=nullptr;return;}
        if(rc==EOWNERDEAD) {
            // Neither a partial record nor a dead producer's last value may
            // cross a recovery boundary.
            check(pthread_mutex_consistent(m));
            abandoned=true;
        } else check(rc);
    }
    bool abandoned=false;
    ~Lock(){if(m)pthread_mutex_unlock(m);}
};
}
Mailbox::Mailbox(size_t n):capacity_(n){map(true);}
Mailbox::Mailbox(int fd,int event,size_t n):fd_(fd),event_(event),capacity_(n){map(false);}
void Mailbox::map(bool init) {
    if(!capacity_||capacity_>256ul*1024*1024)throw std::invalid_argument("invalid mailbox capacity");
    const size_t size=sizeof(Header)+capacity_;
    try {
        if(init){
            fd_=memfd_create("voxel-frame",MFD_CLOEXEC|MFD_ALLOW_SEALING);
            if(fd_<0)check(errno);
            if(ftruncate(fd_,size)||fcntl(fd_,F_ADD_SEALS,F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL)<0)check(errno);
            event_=eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
            if(event_<0)check(errno);
        } else {
            struct stat st{};
            if(fstat(fd_,&st)||st.st_size!=off_t(size))throw std::invalid_argument("mismatched mailbox");
            if(fcntl(fd_,F_SETFD,FD_CLOEXEC)||fcntl(event_,F_SETFD,FD_CLOEXEC))check(errno);
        }
        void* ptr=mmap(nullptr,size,PROT_READ|PROT_WRITE,MAP_SHARED,fd_,0);
        if(ptr==MAP_FAILED)check(errno);
        shared_=static_cast<Header*>(ptr);
        if(init) {
            new(ptr) Header{};
            pthread_mutexattr_t attr;
            check(pthread_mutexattr_init(&attr));
            int rc=pthread_mutexattr_setpshared(&attr,PTHREAD_PROCESS_SHARED);
            if(!rc)rc=pthread_mutexattr_setrobust(&attr,PTHREAD_MUTEX_ROBUST);
            if(!rc)rc=pthread_mutex_init(&shared_->mutex,&attr);
            pthread_mutexattr_destroy(&attr);
            check(rc);
        }
    }catch(...){
        if(shared_)munmap(shared_,size);
        if(fd_>=0)close(fd_);
        if(event_>=0)close(event_);
        throw;
    }
}
Mailbox::~Mailbox(){munmap(shared_,sizeof(Header)+capacity_);close(fd_);close(event_);}
void Mailbox::acknowledge(){
    uint64_t count;
    while(::read(event_,&count,sizeof(count))<0&&errno==EINTR){}
}
void Mailbox::publish(std::string_view header,std::string_view payload){
    if(header.empty()||payload.empty()||header.size()>capacity_||payload.size()>capacity_-header.size())
        throw std::length_error("invalid shared record");
    {
        Lock lock(&shared_->mutex,true);
        auto* bytes=reinterpret_cast<char*>(shared_+1);
        std::memcpy(bytes,header.data(),header.size());
        std::memcpy(bytes+header.size(),payload.data(),payload.size());
        shared_->meta=header.size();shared_->bytes=payload.size();++shared_->sequence;
    }
    const uint64_t one=1;
    while(write(event_,&one,sizeof(one))<0&&errno==EINTR){}
}
bool Mailbox::read(Record& out) const {
    Lock lock(&shared_->mutex,false);
    if(!lock.m)return false;
    if(lock.abandoned){shared_->bytes=0;return false;}
    const auto n=shared_->meta,b=shared_->bytes;
    if(!n||!b||n>capacity_||b>capacity_-n||out.sequence==shared_->sequence)return false;
    const auto* data=reinterpret_cast<const char*>(shared_+1);
    out.header.assign(data,n);out.payload.assign(data+n,b);out.sequence=shared_->sequence;
    return true;
}
}
