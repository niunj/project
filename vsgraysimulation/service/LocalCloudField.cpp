#include "LocalCloudField.h"
#include <vsgraysim/render/CloudStepClock.h>
#include <vsgraysim/render/NativeCloudSolver.h>
#include <vsgraysim/asset_runtime/Digest.h>
#include <vsgraysim/task_runtime/TaskExecutor.h>
#include <chrono>
#include <cstring>
#include <QSaveFile>
#include <cmath>
#include <deque>

namespace vsgraysim::service {
using namespace vsgraysim::render;
struct LocalCloudField::Impl {
    std::unique_ptr<NativeCloudSolver> field;
    CloudStepClock clock;
    earth::SceneWeatherState fallback;
    std::filesystem::path directory;
    std::string generation;
    std::deque<std::filesystem::path> files;
    nlohmann::json published;
    std::array<double,2> windTravel{};
    uint64_t fieldTick=0, lastPublished=0;
    struct Volume { uint64_t revision; std::filesystem::path path; nlohmann::json descriptor; };
    using Writer=tasks::TaskExecutor<1>;
    std::unique_ptr<Writer> writer;
    std::future<Volume> pending;
};

LocalCloudField::LocalCloudField(const CloudTick& state, const nlohmann::json& clouds,
                                 std::filesystem::path directory,std::string generation)
    : impl_(std::make_unique<Impl>()) {
    auto& p=*impl_;
    p.directory=std::move(directory);
    p.generation=std::move(generation);
    p.fallback.cover=clouds.value("cover",p.fallback.cover);
    p.fallback.cloudBase=clouds.value("cumulus_altitude",p.fallback.cloudBase);
    p.fallback.windSpeed=clouds.value("wind_speed",p.fallback.windSpeed);
    p.fallback.windAzimuth=clouds.value("wind_az",p.fallback.windAzimuth);
    const auto weather=state.weather.value_or(p.fallback);
    GpuVoxelCloudConfig config;
    config.originMetres.y=float(weather.cloudBase);
    p.field=std::make_unique<NativeCloudSolver>(config);
    advance(state);
}
LocalCloudField::~LocalCloudField()=default;
void LocalCloudField::advance(const CloudTick& state) {
    auto& p=*impl_;
    const auto count=p.clock.advance(state.seconds,true);
    if(!count)return;
    const auto w=state.weather.value_or(p.fallback);
    const double az=w.windAzimuth*3.141592653589793/180.;
    GpuVoxelCloudFrame frame;
    frame.stepSeconds=float(CloudStepClock::stepSeconds);
    frame.simulationSeconds=state.seconds-p.clock.pendingSeconds();
    frame.cloudCover=float(w.cover);
    frame.ambientWind={float(std::sin(az)*w.windSpeed),0,float(std::cos(az)*w.windSpeed)};
    frame.ambientTemperatureK=float(std::max(225.,w.temperature-.0065*w.cloudBase));
    frame.ambientPressurePa=float(101325.*std::pow(std::max(.1,1.-.0065*w.cloudBase/288.15),5.25588));
    frame.ambientVapourMixingRatio=float(.0065+.0035*w.cover);
    p.field->advance(frame,count);
    const double advanced=count*CloudStepClock::stepSeconds;
    p.windTravel[0]+=frame.ambientWind.x*advanced;
    p.windTravel[1]+=frame.ambientWind.z*advanced;
    p.fieldTick=state.tick;
}
void LocalCloudField::stageDisplay() {
    auto& p=*impl_;
    const auto revision=p.field->revision();
    if(p.pending.valid() || (revision==p.lastPublished && !p.published.is_null()))return;
    const auto cells=p.field->readThermodynamics();
    // The solver owns the GPU mapping. The writer must never hold that span
    // across the next advance or access the Vulkan device from another thread.
    std::vector<uint8_t> bytes(cells.size_bytes());
    std::memcpy(bytes.data(),cells.data(),bytes.size());
    const auto& c=p.field->config();
    const auto centre=cells[(size_t(c.depth/2)*c.height+c.height/2)*c.width+c.width/2];
    const auto path=p.directory/("cloud-"+p.generation+"-"+std::to_string(revision)+".bin");
    nlohmann::json metadata={{"generation",p.generation},{"revision",std::to_string(revision)},{"field_tick",std::to_string(p.fieldTick)},
                 {"shape_xyz",{c.width,c.height,c.depth}},{"voxel_m",c.voxelSizeMetres},
                 {"origin_east_up_north_m",{c.originMetres.x,c.originMetres.y,c.originMetres.z}},
                 {"wind_travel_east_north_m",p.windTravel},{"format","rgba32f-le-x-fastest"},{"channels",{"vapour_kg_kg","liquid_kg_m3","temperature_delta_K","rain_kg_m3"}},
                 {"centre_liquid_kg_m3",centre.y},{"bytes",bytes.size()}};
    if(!p.writer)p.writer=std::make_unique<Impl::Writer>(Impl::Writer::Policy{1,{1},{0},1});
    p.pending=p.writer->submit(0,[bytes=std::move(bytes),volume=Impl::Volume{revision,path,std::move(metadata)}]() mutable {
        volume.descriptor["sha256"]=asset::sha256(bytes);
        QSaveFile file(QString::fromStdString(volume.path.string()));
        const auto size=qint64(bytes.size());
        if(!file.open(QIODevice::WriteOnly)||file.write(reinterpret_cast<const char*>(bytes.data()),size)!=size||!file.commit())
            throw std::runtime_error("cannot publish local cloud field");
        return std::move(volume);
    });
}
const nlohmann::json& LocalCloudField::publish(bool allowPending) {
    auto& p=*impl_;
    for(;;) {
        if(!p.pending.valid()){
            if(!p.published.is_null() && p.lastPublished==p.field->revision())return p.published;
            stageDisplay();
        }
        if(allowPending&&!p.published.is_null() &&
           p.pending.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return p.published;
        auto result=p.pending.get();
        p.lastPublished=result.revision;
        p.published=std::move(result.descriptor);
        p.files.push_back(std::move(result.path));
        if(p.files.size()>4){std::filesystem::remove(p.files.front());p.files.pop_front();}
        if(allowPending)return p.published;
        // A pause can arrive while the last regular publication is in flight.
        // Drain it, then write the exact final field if the solver has advanced.
    }
}
}
