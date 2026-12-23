#pragma once
#include <vsgraysim/render/NativeVoxelPresentation.h>
#include <vsgraysim/render/ExternalDisplayBuffer.h>
#include <cstdint>
#include <memory>

namespace vsgraysim::render {
// Trusted, same-host SOCK_SEQPACKET endpoints. Send only after collect()
// proves the producer has signalled ready. One persistent surface per link.
// A lost peer invalidates the link, never wait on an abandoned semaphore.
class SharedViewportSender {
public:
    explicit SharedViewportSender(int socket):socket_(socket){}
    bool writable();
    void publish(const std::shared_ptr<ExternalDisplayBuffer>&,VkExtent2D,uint64_t tick);
private:
    int socket_;
    std::shared_ptr<ExternalDisplayBuffer> surface_;
    uint64_t serial_=0;
    bool pending_=false;
};

class SharedViewportReceiver {
public:
    SharedViewportReceiver(int socket,std::shared_ptr<VoxelDeviceContext>);
    ~SharedViewportReceiver();
    SharedViewportReceiver(const SharedViewportReceiver&)=delete;
    // Poll on the presentation thread. The borrowed image stays valid until
    // receiver destruction. Sample on the same graphics queue before polling again.
    bool poll();
    const NativeVoxelHdrSource& source()const;
    uint64_t tick()const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
