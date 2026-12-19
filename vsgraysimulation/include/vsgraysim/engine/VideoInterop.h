#pragma once
#include <vsgraysim/engine/ViewportStream.h>
#include <array>
#include <cstring>
#include <string>
#include <system_error>
#include <sys/socket.h>
#include <unistd.h>

namespace vsgraysim::engine::stream {
// The service holds both ends for worker restarts. Only the corresponding
// producer/consumer inherit an endpoint. Never put descriptors in HTTP JSON.
struct VideoLink {
    int fd[2]{-1,-1};
    VideoLink(){
        if(::socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0,fd))
            throw std::system_error(errno,std::generic_category(),"video socketpair");
    }
    ~VideoLink(){for(int f:fd)::close(f);}
    VideoLink(const VideoLink&)=delete;
};
using Handles=std::array<int,3>;
inline bool sendSurface(int socket,const std::string& stamp,const Handles* handles){
    if(stamp.empty()||stamp.size()>maxMetadata)return false;
    iovec part{const_cast<char*>(stamp.data()),stamp.size()};
    msghdr msg{};
    msg.msg_iov=&part;
    msg.msg_iovlen=1;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(Handles))]{};
    if(handles){
        msg.msg_control=control;
        msg.msg_controllen=sizeof(control);
        auto* c=CMSG_FIRSTHDR(&msg);
        c->cmsg_level=SOL_SOCKET;c->cmsg_type=SCM_RIGHTS;
        c->cmsg_len=CMSG_LEN(sizeof(Handles));
        std::memcpy(CMSG_DATA(c),handles->data(),sizeof(Handles));
    }
    ssize_t n;
    do n=::sendmsg(socket,&msg,MSG_NOSIGNAL|MSG_DONTWAIT);while(n<0&&errno==EINTR);
    return n==ssize_t(stamp.size());
}
struct SurfacePacket {
    Handles handles{-1,-1,-1};
    std::string metadata;
    SurfacePacket()=default;
    SurfacePacket(const SurfacePacket&)=delete;
    ~SurfacePacket(){for(int f:handles)if(f>=0)::close(f);}
    bool receive(int socket){
        std::array<char,maxMetadata> bytes;
        iovec part{bytes.data(),bytes.size()};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(Handles))]{};
        msghdr msg{};
        msg.msg_iov=&part;msg.msg_iovlen=1;
        msg.msg_control=control;msg.msg_controllen=sizeof(control);
        ssize_t n;
        do n=::recvmsg(socket,&msg,MSG_CMSG_CLOEXEC|MSG_DONTWAIT);while(n<0&&errno==EINTR);
        if(n<=0)return false;
        unsigned count=0;
        for(auto* c=CMSG_FIRSTHDR(&msg);c;c=CMSG_NXTHDR(&msg,c)){
            if(c->cmsg_level!=SOL_SOCKET||c->cmsg_type!=SCM_RIGHTS)continue;
            auto* f=reinterpret_cast<int*>(CMSG_DATA(c));
            for(size_t i=0;i<(c->cmsg_len-CMSG_LEN(0))/sizeof(int);++i){
                if(count<handles.size())handles[count]=f[i];
                else ::close(f[i]);
                ++count;
            }
        }
        if((msg.msg_flags&(MSG_TRUNC|MSG_CTRUNC))||(count&&count!=handles.size()))
            throw std::runtime_error("truncated video descriptor packet");
        metadata.assign(bytes.data(),size_t(n));
        return true;
    }
};
}
