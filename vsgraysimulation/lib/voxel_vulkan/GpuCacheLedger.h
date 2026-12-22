#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace vsgraysim::render {
// Linux open-file-description locks are leases. The kernel returns the
// reservation even on SIGKILL, without PID scans or a permanent coordinator.
class GpuCacheLedger {
public:
    explicit GpuCacheLedger(std::string device, uint64_t requestedBytes);
    ~GpuCacheLedger();
    GpuCacheLedger(const GpuCacheLedger&)=delete;
    uint64_t limit() const noexcept { return limit_; }
    // The soft residency ledger counts allocator slabs once per live member.
    // Dedicated exported images carry a separate range lock across SCM_RIGHTS.
    void publishBytes(uint64_t bytes) const noexcept;
    uint64_t residentBytes() const noexcept;
    // Caller owns the CLOEXEC descriptor and may transfer it via SCM_RIGHTS.
    int reserveFd(uint64_t bytes) const noexcept;
    // Serializes only CPU ticket assignment and queue submission. No GPU
    // fence wait, command recording or resource lookup under this lock.
    std::mutex submissionMutex;
    int submissionGate()const noexcept{return member_;}
    unsigned clients() const noexcept;
    std::shared_ptr<void> reserve(uint64_t bytes) const noexcept;
private:
    std::string path_;
    int member_=-1,slot_=0;
    uint64_t limit_=0;
};
}
