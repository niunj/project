#include <vsgraysim/engine/Equipment.h>
#include <vsgraysim/broker/BrokerNet.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <map>
#include <mutex>

namespace vsgraysim::engine {
namespace {
struct Subscriptions {
    std::mutex mutex;
    std::map<uint32_t,size_t> users;
};
class Binding final : public IEquipmentBinding {
    std::shared_ptr<Subscriptions> subscriptions;
    uint32_t id;
    SensorType type;
    bool isRemote;
public:
    Binding(std::shared_ptr<Subscriptions> owner,uint32_t id,SensorType type,bool remote)
        : subscriptions(std::move(owner)),id(id),type(type),isRemote(remote){}
    ~Binding() override {
        std::lock_guard lock(subscriptions->mutex);
        auto it=subscriptions->users.find(id);
        if(it!=subscriptions->users.end()&&!--it->second){
            subscriptions->users.erase(it);
            SimDataBroker::instance().unsubscribe(id);
        }
    }
    bool remote() const override {return isRemote;}
    EquipmentStatus status(bool localPaused) const override {
        auto& net=BrokerNet::instance();
        auto& broker=SimDataBroker::instance();
        EquipmentStatus result;
        result.info=EquipmentRegistry::instance().findById(id);
        result.connected=result.info&&(isRemote?net.simOnline()&&net.leaseActive(id):broker.isServerOnline());
        result.paused=result.connected&&(isRemote?!net.lastSimMeta().running:localPaused);
        result.powered=result.info?result.info->powered:broker.isEquipmentPowered(id);
        return result;
    }
    uint64_t requestPower(bool on) override {
        const auto info=EquipmentRegistry::instance().findById(id);
        ControlCommand command;
        command.type=on?ControlCommand::Type::PowerOn:ControlCommand::Type::PowerOff;
        command.equipment_type=type;
        command.equipment_id=id;
        BrokerNet::instance().sendControl(command);
        return info?info->last_seen_ms:0;
    }
    Measurement latest(std::optional<uint64_t> expected) const override {
        auto& broker=SimDataBroker::instance();
        Measurement result;
        const auto accept=[&](auto& slot,auto frame) {
            if(!frame)return;
            if(expected&&frame->surface_revision!=*expected)result.surfaceMismatch=true;
            else slot=std::move(frame);
        };
        switch(type){
        case SensorType::RADAR:{
            auto shared=isRemote?broker.radarSnapshot(id):nullptr;
            if(shared&&!shared->empty()){accept(result.radar,std::move(shared));break;}
            RadarFrame frame;
            if(!broker.latestRadarMeta(id,&frame)||frame.empty())break;
            const auto handle=broker.channelHandle(id);
            const auto bytes=size_t(frame.range_bins)*frame.doppler_bins*sizeof(std::complex<float>);
            const bool resident=handle.device_ptr&&handle.size_bytes>=bytes;
            if(!resident&&(!broker.latestRadar(id,&frame)||frame.empty()))break;
            accept(result.radar,std::make_shared<RadarFrame>(std::move(frame)));
            if(resident&&result.radar)result.gpu=handle;
            break;
        }
        case SensorType::VIS:{
            auto shared=isRemote?broker.visSnapshot(id):nullptr;
            if(shared&&!shared->empty()){accept(result.vis,std::move(shared));break;}
            VisFrame frame;
            if(broker.latestVis(id,&frame)&&!frame.empty())accept(result.vis,std::make_shared<VisFrame>(std::move(frame)));
            break;
        }
        case SensorType::IR:{
            auto shared=isRemote?broker.irSnapshot(id):nullptr;
            if(shared&&!shared->empty()){accept(result.ir,std::move(shared));break;}
            IrFrame frame;
            if(broker.latestIr(id,&frame)&&!frame.empty())accept(result.ir,std::make_shared<IrFrame>(std::move(frame)));
            break;
        }
        case SensorType::SAR:{
            auto shared=isRemote?broker.sarSnapshot(id):nullptr;
            if(shared&&!shared->empty()){accept(result.sar,std::move(shared));break;}
            SarFrame frame;
            if(broker.latestSar(id,&frame)&&!frame.empty())accept(result.sar,std::make_shared<SarFrame>(std::move(frame)));
            break;
        }
        case SensorType::SONAR:accept(result.sonar,broker.sonarSnapshot(id));break;
        case SensorType::LASER:break;
        }
        return result;
    }
};
class Equipment final : public IEquipmentData {
    std::shared_ptr<Subscriptions> subscriptions=std::make_shared<Subscriptions>();
public:
    std::vector<EquipmentInfo> discover() const override {return SimDataBroker::instance().scanOnlineEquipment();}
    std::unique_ptr<IEquipmentBinding> subscribe(uint32_t id,SensorType type) override {
        if(!id)return {};
        std::lock_guard lock(subscriptions->mutex);
        const auto info=EquipmentRegistry::instance().findById(id);
        if(!info)return {};
        auto& count=subscriptions->users[id];
        if(!count&&!SimDataBroker::instance().subscribe(id)){
            subscriptions->users.erase(id);
            return {};
        }
        auto binding=std::make_unique<Binding>(subscriptions,id,type,info->remote);
        ++count;
        return binding;
    }
};
}
IEquipmentData& equipment(){static Equipment service;return service;}
}
