#include <vsgraysim/core/DeviceId.h>
#include <vsgraysim/core/ObjectId.h>
#include <vsgraysim/core/Time.h>
#include <vsgraysim/core/UtcEpoch.h>
#include <vsgraysim/core/Memory.h>
#include <vsgraysim/core/Config.h>
#include <vsgraysim/core/Diagnostics.h>
#include <vector>
#include <stdexcept>

using namespace vsgraysim::core;
void check(bool ok){if(!ok)throw std::runtime_error("core contract");}
int main() {
    static_assert(objectId("abc")==0x1a47e90bu);
    check(PeriodicTimeline(60).at(60*3600)==fromSeconds(3600.));
    check(parseUtcEpoch("2024-02-29T12:30:00Z").hours()==12.5);
    check(!DeviceId{}.valid());
    static_assert(sizeof(ObjectId)==4 && sizeof(FrameSerial)==8);
    static_assert(!std::is_convertible_v<Tick,FrameSerial>);
    static_assert(namedObject("abc")==ObjectId(0x1a47e90bu));
    try {parseUtcEpoch("2100-02-29T00:00:00Z");check(false);}
    catch(const std::invalid_argument&) {}
    check(boundedInteger("8",1,8)==8);
    for(const auto* invalid:{"","9","-1","3x","9999999999999999999999"})
        check(!boundedInteger(invalid,1,8));

    int warnings=0;
    Diagnostics log{[](void* counter,const Diagnostic&) noexcept {
        ++*static_cast<int*>(counter);
    },&warnings};
    log.report({Level::Trace,"core","ignored"});
    log.report({Level::Warning,"core","accepted"});
    check(warnings==1);

    BudgetResource budget(4096);
    auto* aligned=budget.allocate(4096,64);
    check(reinterpret_cast<std::uintptr_t>(aligned)%64==0);
    try {(void)budget.allocate(1);check(false);}catch(const std::bad_alloc&) {}
    check(budget.used()==4096);
    budget.deallocate(aligned,4096,64);
    check(!budget.used()&&budget.peak()==4096);
    BudgetResource unavailable(128,std::pmr::null_memory_resource());
    try {(void)unavailable.allocate(32);check(false);}catch(const std::bad_alloc&) {}
    check(!unavailable.used()&&!unavailable.peak());
    ScratchArena<256> scratch(&budget);
    for(int i=0;i<50;++i) {
        {
            std::pmr::vector<int> values(scratch.resource());
            values.resize(32);
            check(!budget.used());
            values.resize(256);
            check(budget.used()>0);
        }
        scratch.reset();
        check(!budget.used());
    }
}
