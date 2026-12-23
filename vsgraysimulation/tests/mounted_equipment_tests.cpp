#include <vsgraysim/model_sdk/MountedEquipment.h>
#include <stdexcept>

using namespace vsgraysim::model_sdk;
static void check(bool condition) {
    if (!condition) throw std::logic_error("mounted equipment delivery contract");
}

int main() {
    const MountBinding mount{"r1","g1",1,1,"mast",1};
    const SceneTime input{200,3,8,4.,.02}, now{201,4,8,4.02,.02};
    MountedMessage<DeviceOutput> sample{mount,input,10,201,202,
        ProductRef{ProductRef::Kind::Observation,17,4.,"range_track"}};
    check(sample.deliverable(mount,now,9));
    check(!sample.deliverable(mount,now,10));
    check(!sample.deliverable(mount,input,9));
    auto late=now;
    late.tick=203;
    check(!sample.deliverable(mount,late,9));
    for (auto changed : {MountBinding{"r2","g1",1,1,"mast",1}, MountBinding{"r1","g2",1,1,"mast",1},
                         MountBinding{"r1","g1",1,1,"mast",2}, MountBinding{"r1","g1",2,1,"mast",1},
                         MountBinding{"r1","g1",1,2,"mast",1}, MountBinding{"r1","g1",1,1,"roof",1}}) {
        check(!sample.deliverable(changed,now,9));
    }
    const PlatformAddress receiver{"r1","g1",2,1};
    const ObservationLink link{mount,receiver,"range_track"};
    check(link.accepts(sample,mount,receiver,now,9));
    for (const auto& wrong : {PlatformAddress{"r1","g1",3,1}, PlatformAddress{"r2","g1",2,1},
                              PlatformAddress{"r1","g2",2,1}, PlatformAddress{"r1","g1",2,2}})
        check(!link.accepts(sample,mount,wrong,now,9));
    auto unrelated=sample;
    for (auto kind : {ProductRef::Kind::NavigationTruth, ProductRef::Kind::RawSignal, ProductRef::Kind::Image}) {
        std::get<ProductRef>(unrelated.payload).kind=kind;
        check(!link.accepts(unrelated,mount,receiver,now,9));
    }
    unrelated=sample;
    std::get<ProductRef>(unrelated.payload).channel="different";
    check(!link.accepts(unrelated,mount,receiver,now,9));
    unrelated=sample;
    unrelated.deliveryTick=input.tick;
    check(!link.accepts(unrelated,mount,receiver,input,9));
    auto edited=now;
    edited.contentRevision++;
    check(!sample.deliverable(mount,edited,9));
    sample.payload=DeviceReceipt{"cmd1",DeviceReceipt::Phase::Applied,{}};
    check(sample.deliverable(mount,edited,9));
    check(!link.accepts(sample,mount,receiver,now,9));
    MountedMessage<MountSample> pose{mount,input,4,200,200,{}};
    check(pose.deliverable(mount,input,3));
    check(!pose.deliverable(mount,now,3));
    check(!pose.payload.worldFromMount && !pose.payload.powered);
}
