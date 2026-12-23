#include <vsgraysim/broker/VoxelEquipmentProcess.h>
#include <tasks/GpuDevices.h>
#include <VoxelDeviceContext.h>
#include <vsgraysim/model_packages/stations/SensorSettings.h>
#include <vsgraysim/model_packages/stations/RangeTrack.h>
#include <vsgraysim/task_runtime/InstanceTasks.h>
#include <vsgraysim/task_runtime/MeasurementPlan.h>
#include <vsgraysim/task_runtime/TaskLifecycle.h>
#include "CoastalRadarPreview.h"
#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include <vsgraysim/broker/SensorProductCodec.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <filesystem>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <fstream>
#include <iostream>
#include <chrono>
#include <cmath>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <vsgraysim/process/Process.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <cstdlib>
#include <cstring>
#include <sys/prctl.h>
#include <unistd.h>
#include <cerrno>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <type_traits>
#include <utility>

namespace vsgraysim {
namespace {
std::string measurementHub(){
    const char* path=std::getenv("VSGRAYSIM_MEASUREMENT_HUB");
    return path?path:"";
}
using json=nlohmann::json;namespace fs=std::filesystem;using Clock=std::chrono::steady_clock;
double ms(Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
void writeAll(int fd,const void* value,size_t size){auto* bytes=static_cast<const char*>(value);while(size){const auto n=::write(fd,bytes,size);if(n<0&&errno==EINTR)continue;if(n<=0)throw std::runtime_error("task pipe write failed");bytes+=n;size-=size_t(n);}}
void writeJson(int fd,const json& j,size_t limit=2*1024*1024){const auto line=j.dump()+"\n";if(line.size()>limit)throw std::runtime_error("task descriptor exceeds IPC budget");writeAll(fd,line.data(),line.size());}
struct PipeReader {
    int fd=-1;std::string buffer;size_t offset=0;
    bool fill(int timeout=30000){if(offset){buffer.erase(0,offset);offset=0;}pollfd descriptor{fd,POLLIN,0};int ready;do{ready=::poll(&descriptor,1,timeout);}while(ready<0&&errno==EINTR);if(ready<=0)throw std::runtime_error("measurement task timeout");char data[65536];ssize_t n;do{n=::read(fd,data,sizeof(data));}while(n<0&&errno==EINTR);if(n<=0)return false;buffer.append(data,size_t(n));return true;}
    json line(int timeout=30000,size_t limit=2*1024*1024){for(;;){const auto end=buffer.find('\n',offset);if(end!=std::string::npos){if(end-offset>limit)throw std::runtime_error("oversized task line");auto out=json::parse(buffer.begin()+offset,buffer.begin()+end);offset=end+1;return out;}if(buffer.size()-offset>limit)throw std::runtime_error("oversized task line");if(!fill(timeout))throw std::runtime_error("measurement worker pipe closed");}}
    std::vector<uint8_t> bytes(size_t count){if(count>16*1024*1024)throw std::runtime_error("oversized measurement payload");std::vector<uint8_t> out;out.reserve(count);while(count){const size_t available=std::min(count,buffer.size()-offset);if(available){out.insert(out.end(),buffer.data()+offset,buffer.data()+offset+available);offset+=available;count-=available;}else if(!fill())throw std::runtime_error("truncated measurement payload");}return out;}
};
json readJson(const std::string& path,uint64_t limit){if(!fs::is_regular_file(path)||fs::file_size(path)>limit)throw std::runtime_error("invalid task resource: "+path);std::ifstream input(path);return json::parse(input);}
void atomicJson(const fs::path& path,const json& value){const auto tmp=path.string()+".pending";std::ofstream output(tmp);output<<value;output.close();if(!output)throw std::runtime_error("cannot write task resource");fs::rename(tmp,path);}

}
struct VoxelEquipmentProcess::Impl {
    using Descriptor=std::shared_ptr<const json>;
    struct Stamp {
        uint64_t tick=0, contentRevision=0;
        double fixedStep=0;
        Stamp()=default;
        Stamp(const earth::VoxelSceneSnapshotPtr& s):tick(s->tick),contentRevision(s->contentRevision),fixedStep(s->fixedStep){}
        double timeSeconds()const{return tick*fixedStep;}
    };
    struct Work {
        Descriptor descriptor;
        json initial;
        std::vector<uint32_t> active;
        Stamp truth;
        uint64_t previousRevision;
        Clock::time_point queued;
        std::vector<Descriptor> prefix;
        Descriptor resume;
        std::vector<uint32_t> reset;
        json tuning;
        bool replay=false;
        uint64_t committed=0;
    };
    struct Completion {
        std::vector<wire::SensorProduct> products;
        json scheduler;
        uint64_t sampleItems=0;
        uint64_t rejected = 0;
        size_t steps=1;
        double measurementMs = 0, queueMs = 0, rpcMs = 0, startupMs = 0;
        Work work;
    };

    earth::VoxelScene& scene;
    earth::VoxelEquipmentConfig config;
    json document,assignment;
    bool coastal=false;
    unsigned reservedCpu=0;
    std::map<uint32_t,uint64_t> lastFrame;
    uint64_t sampleItems=0;
    void beforeTick(const std::string&);
    void advanceMeasurements(const Descriptor&,earth::VoxelSceneSnapshotPtr);
    bool poll();
    void idle();
    json diagnostics()const;
    std::string executable, directory;
    const size_t capacity;
    earth::VoxelLiveArchiveWriter* archive;
    json topologyStages=json::object();

    // The ordered I/O lane owns the protocol while there is outstanding work.
    // The scene owner uses it directly only at a drained topology boundary.
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::deque<Work> waiting;
    std::deque<Completion> completed;
    std::exception_ptr failure;
    std::thread executor;
    bool stopping = false;
    process::Child child;
    const std::string hub=measurementHub();
    int connection=-1,remotePid=0;
    std::string node,lease;
    std::vector<std::string> deviceOrder;
    uint64_t snapshotBytes=0, resultBytes=0;
    // Called only with mutex held. Remote PIDs are never local process handles.
    int workerPid()const{return hub.empty()?child.pid():remotePid;}
    void connectHub(){
        sockaddr_un address{};
        if(hub.empty()||hub.front()!='/'||hub.size()>=sizeof(address.sun_path))
            throw std::runtime_error("invalid measurement hub socket path");
        address.sun_family=AF_UNIX;
        std::memcpy(address.sun_path,hub.c_str(),hub.size()+1);
        const int fd=::socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
        if(fd<0)throw std::runtime_error("cannot open measurement hub socket");
        ucred peer{};socklen_t length=sizeof(peer);
        if(::connect(fd,reinterpret_cast<sockaddr*>(&address),sizeof(address))||
           ::getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&peer,&length)||peer.uid!=::geteuid()){
            ::close(fd);
            throw std::runtime_error("measurement hub unavailable or wrong owner");
        }
        connection=input=output=fd;
    }
    size_t outstanding = 0;
    int input = -1, output = -1;
    PipeReader reader;
    uint64_t sequence = 0, epoch = 0;

    // Owner-thread state. Capture subscription demand and the exact input
    // snapshot at submission rather than looking at a newer world on the lane.
    json initial;
    std::map<uint32_t,tasks::Cadence> deadlines;
    std::map<uint32_t,tasks::TaskLifecycle> controls;
    // Acquisition belongs to each sensor. It never changes subscriptions or task policy.
    enum class Acquisition {Continuous, Standby, Single, Held};
    struct Gate {
        Acquisition mode=Acquisition::Continuous;
        uint64_t tick=0, revision=0;
        std::optional<uint64_t> firstFrame;
        bool open() const {return mode==Acquisition::Continuous||mode==Acquisition::Single;}
        const char* label() const {
            switch(mode){
                case Acquisition::Single:return "single";
                case Acquisition::Held:return "held";
                case Acquisition::Standby:return "standby";
                default:return "continuous";
            }
        }
    };
    std::map<uint32_t,Gate> gates;
    tasks::RetryWindow retry;
    std::string lastError;
    uint64_t lostSteps=0, failedTick=0, warmTick=0;
    bool restarting=false, requestWarmup=false;
    Descriptor resume;
    // Only lightweight poses and the reference to the current immutable
    // geometry are retained. Never keep old scene snapshots or GPU buffers.
    std::deque<Descriptor> journal;
    std::vector<uint32_t> journalIds;
    uint64_t replayed=0, replayBoundary=0, submitted=0;
    bool replaying=false;
    static constexpr size_t journalLimit=256;
    std::vector<uint32_t> demandIds()const{
        std::vector<uint32_t> ids;
        for(const auto& e:config.equipment)if(enabled(e.sensor.id))ids.push_back(e.sensor.id);
        return ids;
    }
    void record(const Descriptor& d,const std::vector<uint32_t>& ids){
        if(ids!=journalIds||!resetStreams.empty()||(!journal.empty()&&
           (journal.back()->at("content_revision")!=d->at("content_revision")||
            journal.back()->at("tick").get<uint64_t>()+1!=d->at("tick")))){
            journal.clear();
        }
        journalIds=ids;
        if(ids.empty())return;
        journal.push_back(d);
        if(journal.size()>journalLimit)journal.pop_front();
    }
    std::set<uint32_t> resetStreams;
    json tuning=json::object();
    std::map<uint32_t,stations::RangeTrack> tracks;
    std::map<uint32_t,double> validFrom;
    bool enabled(uint32_t id)const {
        const auto info=EquipmentRegistry::instance().findById(id);
        return gates.at(id).open()&&info&&info->powered&&controls.at(id).needed(SimDataBroker::instance().isSubscribed(id));
    }
    // Owner-only. A batch holds at most three non-due descriptors plus its
    // final step. It may never span a lease change or a topology boundary.
    std::optional<Work> staged;
    uint64_t rpcBatches=0;
    std::vector<uint32_t> active;
    uint64_t previousRevision = 0;
    bool allocated = false;
    size_t highWatermark = 0;
    uint64_t published = 0, rejected = 0, jobs = 0, starts = 0, completedTick = 0;
    double sensorMs = 0, roundtripMs = 0, initializationMs = 0;
    double topologyDrainMs = 0, topologyPrepareMs = 0;
    Clock::time_point used = Clock::now(), deadline{};
    static constexpr auto startupLimit=std::chrono::seconds(125);
    static constexpr auto requestLimit=std::chrono::seconds(30);
    json scheduler = json::object(), timings = json::array();
    uint32_t lastProducts = 0;

    Impl(earth::VoxelScene& s, earth::VoxelEquipmentConfig c, json d,
         std::string e, std::string root, size_t slots, earth::VoxelLiveArchiveWriter* publication)
        : scene(s), config(std::move(c)), document(std::move(d)), executable(std::move(e)),
          directory(std::move(root)), capacity(slots),archive(publication) {
        for(const auto& device:config.equipment) {
            const auto& spec=device.sensor;
            controls.try_emplace(spec.id);
            // A new world generation cannot use an exposure that began before
            // its checkpoint. No held product or partial integration crosses it.
            if(s.snapshot()->tick)validFrom[spec.id]=s.snapshot()->timeSeconds();
            gates.try_emplace(spec.id);
            deadlines.emplace(spec.id,spec.radar?
                core::PeriodicTimeline::fromHz(spec.radar->prf).dividedBy(spec.radar->cpi_pulses):
                core::PeriodicTimeline::fromHz(1./spec.period_seconds));
        }
        if (capacity < 1 || capacity > 4) throw std::invalid_argument("invalid GPU measurement queue capacity");
    }

    ~Impl() { terminate(); }
    void terminate() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
            waiting.clear();
            if(connection>=0)::shutdown(connection,SHUT_RDWR);
            if (executor.joinable() && outstanding ) child.kill();
        }
        wake.notify_all();
        if (executor.joinable()) executor.join();
        stop();
    }

    // Only the scene owner retires an epoch. Never forward partial results
    // or stale deltas after losing the child or its ordered pipe.
    void resetLane(const std::string& reason) {
        terminate();
        waiting.clear();
        completed.clear();
        failure=nullptr;
        stopping=false;
        outstanding=0;
        staged.reset();
        initial=nullptr;
        resume.reset();
        allocated=false;
        restarting=replaying=false;
        if(reason.empty())journal.clear();
        requestWarmup=false;
        active.clear();
        lastProducts=0;
        const auto tick=scene.snapshot()->tick;
        if(!reason.empty()){
            lastError=reason.substr(0,250);
            retry.failed(Clock::now());
            failedTick=tick;
            spdlog::warn("measurement group {} at tick {}: {}",assignment.at("slot").get<unsigned>(),tick,lastError);
        } else retry.reset();
        for(const auto& [id,_]:controls){
            EquipmentRegistry::instance().setActive(id,false);
            if(reason.empty()||journal.empty())validFrom[id]=scene.snapshot()->timeSeconds();
        }
    }
    void check() {
        std::lock_guard lock(mutex);
        if(connection>=0){
            pollfd p{connection,POLLIN,0};
            if(::poll(&p,1,0)>0&&(p.revents&(POLLHUP|POLLERR|POLLNVAL)))
                throw std::runtime_error("compute node disconnected");
        }
        if(child.pid()&&!child.running()) {
            input=output=-1;
            reader={};
            throw std::runtime_error("GPU task process exited unexpectedly, status="+std::to_string(child.exitCode()));
        }
    }

    json rpc(json request) {
        request["sequence"] = ++sequence;
        const auto& snapshot=request.at("descriptor");
        const json task={{"generation",assignment.at("generation")},{"slot",assignment.at("slot")},
            {"tick",snapshot.at("tick")},{"revision",snapshot.at("revision")},
            {"content_revision",snapshot.at("content_revision")},{"operation",request.at("operation")},
            {"sequence",sequence},{"epoch",epoch}};
        request["task"]=task;
        if(!hub.empty())request["lease"]=lease;
        writeJson(input,request,request.contains("prefix")?8*1024*1024:2*1024*1024);
        auto response = reader.line();
        if (response.value("sequence", uint64_t(0)) != sequence || !response.value("ok", false))
            throw std::runtime_error(response.value("error", std::string("measurement task acknowledgement mismatch")));
        if(response.at("task")!=task)throw std::runtime_error("stale measurement result or wrong snapshot");
        if(!hub.empty()){
            if(response.at("lease")!=lease)throw std::runtime_error("stale node lease");
            std::lock_guard lock(mutex);
            snapshotBytes=response.at("snapshot_bytes").get<uint64_t>();
            resultBytes=response.at("result_bytes").get<uint64_t>();
        }
        return response;
    }

    void stop() {
        std::lock_guard lock(mutex);
        child.stop();
        if(connection>=0){::close(connection);connection=-1;}
        remotePid=0;
        node.clear();lease.clear();
        input=output=-1;
        reader={};
    }

    static process::Resources reservation(bool coast) {
        // The Kaikoura checkpoint reader holds about 1.7 GiB resident with
        // terrain and ocean. The GPU path uses the paged live archive.
        return {1,coast?2048u:512u,coast?0u:512u};
    }

    double start(const json& descriptor) {
        const auto begin = Clock::now();
        lastSent.reset();
        ::signal(SIGPIPE, SIG_IGN);
        const auto configPath = (fs::path(directory) / "equipment.json").string();
        const auto initialPath = (fs::path(directory) / "initial.json").string();
        auto bootstrap=assignment;
        bootstrap["epoch"]=++epoch;
        if(hub.empty()){
            atomicJson(configPath, {{"assignment",bootstrap},{"config",document}});
            atomicJson(initialPath, descriptor);
        }

        process::Launch launch;
        launch.executable=executable;
        launch.arguments={"--measurement-worker",configPath,initialPath,std::to_string(::getpid())};
        launch.captureOutput=true;
        // No controller UUID crosses the network. A new epoch rebuilds the
        // scene on the next eligible device and replays the existing journal.
        if(!deviceOrder.empty())
            launch.environment["VSGRAYSIM_SENSOR_GPU"]=deviceOrder[(epoch-1)%deviceOrder.size()];
        launch.cost=reservation(coastal);
        const bool parallel=coastal&&hub.empty()&&config.equipment.size()>1&&
            process::NodeBudget::hostCapacity().cpu>=4;
        if(parallel)launch.cost.cpu=2;
        if(coastal)launch.environment["VSGRAYSIM_COASTAL_HELPER"]=parallel?"1":"0";
        {
            std::lock_guard lock(mutex);
            if(stopping)throw std::runtime_error("measurement worker stopping");
            if(hub.empty()){
                // Reserve atomically. Another world may have claimed the last
                // helper slot. A single CPU can still run the same samples.
                try {child.start(launch);}
                catch(const std::system_error& e){
                    if(!parallel||e.code()!=std::errc::device_or_resource_busy)throw;
                    launch.cost=reservation(coastal);
                    launch.environment["VSGRAYSIM_COASTAL_HELPER"]="0";
                    child.start(launch);
                }
                reservedCpu=launch.cost.cpu;
                input=child.input();
                output=child.output();
            } else connectHub();
        }
        reader.fd = output;
        sequence = 0;
        try {
            if(!hub.empty())writeJson(input,{{"assignment",bootstrap},{"config",document},{"initial",descriptor}},4*1024*1024);
            // Remote cold starts include queueing, geometry transfer and a
            // possible first Vulkan pipeline build. Heartbeats run separately.
            const auto ready = reader.line(hub.empty()?120000:240000);
            if (!ready.value("ok", false) || ready.at("assignment")!=bootstrap)
                throw std::runtime_error(ready.value("error", std::string("GPU process initialization failed")));
            if(!hub.empty()){
                std::lock_guard lock(mutex);
                remotePid=ready.at("pid").get<int>();
                node=ready.at("node").get<std::string>();
                lease=ready.at("lease").get<std::string>();
                if(remotePid<=0||node.empty()||lease.empty())throw std::runtime_error("invalid compute node identity");
                snapshotBytes=ready.at("snapshot_bytes").get<uint64_t>();
                resultBytes=0;
            }
        } catch (...) {
            stop();
            throw;
        }
        return ms(begin);
    }

    // Only the I/O thread advances this baseline. The protocol is ordered,
    // and an RPC failure terminates the lane rather than continuing a gap.
    Descriptor lastSent;
    json encodeStep(const Descriptor& current) {
        const auto previous=std::exchange(lastSent,current);
        if(!previous||previous->at("content_revision")!=current->at("content_revision")||
           previous->at("checkpoint_file")!=current->at("checkpoint_file"))return *current;
        const auto& prior=previous->at("objects");
        const auto& poses=current->at("objects");
        if(prior.size()!=poses.size())return *current;
        auto delta=json::object();
        for(const auto& [name,value]:current->items())if(name!="objects")delta[name]=value;
        delta["base_tick"]=previous->at("tick");
        auto& changes=delta["changed_poses"]=json::object();
        for(const auto& [name,pose]:poses.items()){
            const auto it=prior.find(name);
            if(it==prior.end())return *current;
            if(*it!=pose)changes[name]=pose;
        }
        return delta;
    }

    Completion measure(Work work) {
        Completion result;
        result.queueMs = ms(work.queued);
        if (!work.initial.is_null()) {
            result.startupMs = start(work.initial);
        }
        if (!work.descriptor) {
            // A subscribed, paused world can initialise without sampling tick zero.
            result.steps = 0;
            return result;
        }
        const auto begin = Clock::now();
        json request={{"operation","advance"},{"enabled",work.active}};
        if(work.resume)request["resume"]=*work.resume;
        if(!work.reset.empty())request["reset"]=work.reset;
        if(!work.tuning.empty())request["tuning"]=work.tuning;
        for(const auto& prior:work.prefix)request["prefix"].push_back(encodeStep(prior));
        request["descriptor"]=encodeStep(work.descriptor);
        work.descriptor.reset();
        work.prefix.clear();
        result.steps=request.contains("prefix")?1+request.at("prefix").size():1;
        const auto reply=rpc(std::move(request));
        const auto& sizes = reply.at("payload_sizes");
        if (!sizes.is_array() || sizes.size() > 256) throw std::runtime_error("invalid GPU product batch");
        uint64_t bytes = 0;
        for (const auto& size : sizes) {
            const auto count = size.get<uint64_t>();
            if (count > 64 * 1024 * 1024 - bytes) throw std::runtime_error("GPU batch exceeds 64 MiB");
            bytes += count;
            const auto payload = reader.bytes(count);
            wire::SensorProduct product;
            if (!wire::decodeSensorProduct(payload.data(), payload.size(), product))
                throw std::runtime_error("invalid GPU product encoding");
            std::visit([&](const auto& frame) {
                const bool version = frame.surface_revision == work.truth.contentRevision ||
                                     frame.surface_revision == work.previousRevision;
                const bool scheduled = std::find(work.active.begin(), work.active.end(), frame.sensor_id) != work.active.end();
                const auto spec=std::find_if(config.equipment.begin(),config.equipment.end(),
                    [&](const auto& e){return e.sensor.id==frame.sensor_id;});
                if (!scheduled || !version || spec==config.equipment.end() ||
                    frame.platform_id!=spec->equipment.platform_id || !std::isfinite(frame.sim_time) ||
                    frame.sim_time<=(work.truth.tick-result.steps)*work.truth.fixedStep-1e-9 ||
                    frame.sim_time > work.truth.timeSeconds() + 1e-9)
                    throw std::runtime_error("GPU product does not match submitted truth");
            }, product);
            result.products.push_back(std::move(product));
        }
        result.sampleItems=reply.value("sample_items",uint64_t(0));
        result.measurementMs = reply.value("sensor_ms", 0.);
        result.rejected = reply.value("rejected_windows", uint64_t(0));
        result.scheduler = reply.value("scheduler", json::object());
        result.rpcMs = ms(begin);
        result.work = std::move(work);
        return result;
    }

    void run() {
        for (;;) {
            Work work;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&]{ return stopping || !waiting.empty(); });
                if (stopping) return;
                work = std::move(waiting.front());
                waiting.pop_front();
            }
            try {
                auto result = measure(std::move(work));
                std::lock_guard lock(mutex);
                if (stopping) return;
                completed.push_back(std::move(result));
            } catch (...) {
                std::lock_guard lock(mutex);
                failure = std::current_exception();
                wake.notify_all();
                return;
            }
            wake.notify_all();
        }
    }

    void publish(Completion result) {
        if (result.startupMs > 0) {
            initializationMs = result.startupMs;
            ++starts;
        }
        if (!result.steps) {
            // A successful retry at the initial paused boundary has no gap
            // or prior sample to rebase. It must be ready before pressing play.
            if(restarting && warmTick==0 && scene.snapshot()->tick==0)restarting=false;
            return;
        }
        retry.completed(Clock::now());
        const auto begin = Clock::now();
        for (const auto& product : result.products) std::visit([&](const auto& frame) {
            if (!enabled(frame.sensor_id)) return;
            const auto id=frame.sensor_id;
            if(result.work.replay && frame.sim_time<=result.work.committed*result.work.truth.fixedStep+1e-9)return;
            if(auto it=validFrom.find(id);it!=validFrom.end()){
                // A complete exposure/CPI must belong to this activation.
                const auto period=core::toSeconds(deadlines.at(id).at(1));
                if(frame.sim_time-period<it->second-1.e-8)return;
                validFrom.erase(it);
            }
            if(lastFrame.count(frame.sensor_id)&&frame.frame_id<=lastFrame.at(frame.sensor_id)) throw std::runtime_error("non-monotonic measurement frame");
            lastFrame[frame.sensor_id]=frame.frame_id;
            auto& broker = SimDataBroker::instance();
            using T = std::decay_t<decltype(frame)>;
            bool accepted;
            if constexpr (std::is_same_v<T, RadarFrame>) accepted = broker.publishRadar(frame);
            else if constexpr (std::is_same_v<T, SarFrame>) accepted = broker.publishSar(frame);
            else if constexpr (std::is_same_v<T, IrFrame>) accepted = broker.publishIr(frame);
            else accepted = broker.publishVis(frame);
            if (accepted) {
                ++published;
                if constexpr(std::is_same_v<T,RadarFrame>)
                    if(auto track=tracks.find(id);track!=tracks.end())track->second.observe(frame);
                auto& gate=gates.at(id);
                if(!gate.firstFrame)gate.firstFrame=frame.frame_id;
                if(gate.mode==Acquisition::Single)gate.mode=Acquisition::Held;
                EquipmentRegistry::instance().setActive(frame.sensor_id, true);
            } else if (enabled(frame.sensor_id)) {
                throw std::runtime_error("world broker rejected GPU task product");
            }
        }, product);
        for (const auto& e : config.equipment)
            if (!enabled(e.sensor.id)) EquipmentRegistry::instance().setActive(e.sensor.id, false);
        sampleItems+=result.sampleItems;
        sensorMs = result.measurementMs;
        roundtripMs = result.rpcMs;
        rejected = result.rejected;
        scheduler = std::move(result.scheduler);
        lastProducts = uint32_t(result.products.size());
        if(result.work.replay&&result.work.truth.tick>completedTick)
            replayed+=std::min<uint64_t>(result.steps,result.work.truth.tick-completedTick);
        completedTick = std::max(completedTick,result.work.truth.tick);
        jobs+=result.steps;
        ++rpcBatches;
        if (lastProducts) {
            if (timings.size() == 600) timings.erase(timings.begin());
            // Retain the actual product membership. One GPU batch can contain
            // multiple receivers and must never be billed as independent times.
            std::set<uint32_t> ids;
            for(const auto& product:result.products)
                std::visit([&](const auto& frame){ids.insert(frame.sensor_id);},product);
            timings.push_back({{"worker_start",starts},{"products",ids},{"sensor_ms",sensorMs},{"roundtrip_ms",roundtripMs},{"queue_ms",result.queueMs},
                {"completion_ms",ms(result.work.queued)},{"publish_ms",ms(begin)}});
        }
    }

    void collect(bool drain) {
        for (;;) {
            std::optional<Completion> result;
            {
                std::unique_lock lock(mutex);
                if (drain && outstanding)
                    wake.wait_until(lock,deadline,[&]{return failure||!completed.empty();});
                if(outstanding&&completed.empty()&&!failure&&Clock::now()>=deadline){
                    lock.unlock();
                    resetLane("measurement worker deadline exceeded");
                    return;
                }
                if (failure) {
                    const auto error=failure;
                    lock.unlock();
                    try {std::rethrow_exception(error);}
                    catch(const std::exception& ex){resetLane(ex.what());}
                    return;
                }
                if (completed.empty()) return;
                result.emplace(std::move(completed.front()));
                completed.pop_front();
                --outstanding;
                deadline=Clock::now()+requestLimit;
            }
            try{publish(std::move(*result));}
            catch(const std::exception& ex){resetLane(ex.what());return;}
        }
    }

    bool due(uint64_t tick,double step,const std::vector<uint32_t>& ids)const {
        // Flush at CPI boundaries. Coastal workers replay every intervening
        // pose in order, including all pulse sample times within each step.
        const auto a=core::fromSeconds(double(tick-1)*step), b=core::fromSeconds(double(tick)*step);
        return std::any_of(ids.begin(),ids.end(),[&](auto id){return deadlines.at(id).due(a,b);});
    }
    bool canStage()const {
        return capacity>1 && allocated && (!staged||staged->prefix.size()<2);
    }
    void submitStaged() {
        if(!staged)return;
        // The executor may still be busy on the preceding exposure.
        // Wait only at an actual deadline, a full batch or a barrier.
        if(outstanding>=capacity)collect(true);
        if(!staged)return;
        {
            std::lock_guard lock(mutex);
            if(!executor.joinable())executor=std::thread([this]{run();});
            if(!outstanding)deadline=Clock::now()+(staged->initial.is_null()?requestLimit:startupLimit);
            waiting.push_back(std::move(*staged));
            staged.reset();
            highWatermark=std::max(highWatermark,++outstanding);
            allocated=true;
        }
        wake.notify_one();
        if(capacity==1)collect(true);
    }

    void prepare(earth::VoxelSceneSnapshotPtr candidate) {
        if (candidate->contentRevision == scene.snapshot()->contentRevision) return;
        if(restarting){ resetLane({});return; }
        if (!allocated) {
            if (initial.is_null()) return;
            // If the very first tick changes topology, the old scene must
            // exist in the child before it can stage the new one.
            try{initializationMs=start(initial);}
            catch(const std::exception& ex){resetLane(ex.what());return;}
            ++starts;
            initial = nullptr;
            allocated = true;
        }
        // Older exposures and the startup descriptor still reference the old
        // archive. Drain before replacing it and before staging the next AS.
        const auto drainStart = Clock::now();
        submitStaged();
        collect(true);
        if(!allocated)return;
        topologyDrainMs = ms(drainStart);
        const auto prepareStart = Clock::now();
        const auto temporary = fs::path(directory) / ("prepare-" + std::to_string(candidate->contentRevision) + ".json");
        auto path=temporary.string();
        try {
            if(archive)path=archive->publish(candidate);
            else atomicJson(temporary,earth::encodeVoxelSceneSnapshot(candidate));
            const auto archiveMs=ms(prepareStart);
            const auto descriptor=voxelSceneDescriptor(candidate,path);
            json reply;
            try{reply=rpc({{"operation","prepare"},{"descriptor",descriptor}});}
            catch(const std::exception& ex){
                if(!archive){std::error_code ignored;fs::remove(temporary,ignored);}
                resetLane(ex.what());
                return;
            }
            topologyStages=reply.value("stages",json::object());
            topologyStages["archive_ms"]=archiveMs;
            topologyStages["tick"]=candidate->tick;
            topologyStages["content_revision"]=candidate->contentRevision;
        } catch (...) {
            std::error_code error;
            fs::remove(temporary,error);
            fs::remove(temporary.string()+".pending",error);
            throw;
        }
        if(!archive)fs::remove(temporary);
        topologyPrepareMs = ms(prepareStart);
    }
};

VoxelEquipmentProcess::VoxelEquipmentProcess(earth::VoxelScene& scene, earth::VoxelEquipmentConfig config,
        json document, std::string exe, std::string directory, size_t capacity,earth::VoxelLiveArchiveWriter* archive,
        unsigned workers,std::string generation,bool coastal) {
    if(coastal&&!scene.snapshot()->ocean)
        throw std::invalid_argument("unsupported measurement medium");
    std::vector<tasks::MeasurementStream> streams,previewStreams;
    for(const auto& e:config.equipment) {
        if(EquipmentRegistry::instance().findById(e.sensor.id))throw std::invalid_argument("equipment id already registered");
        if(!e.mountObject.empty()&&!scene.snapshot()->objects.count(e.mountObject))throw std::invalid_argument("equipment mount object missing");
        const auto& r=e.sensor.radar;
        const auto cost=r?double(r->n_fast)*r->prf:double(e.sensor.profile.width)*e.sensor.profile.height/e.sensor.period_seconds;
        auto& group=coastal&&e.equipment.type!=SensorType::IR?previewStreams:streams;
        group.push_back({e.sensor.id,sensorTypeName(e.equipment.type),cost});
    }
    for(const auto& p:config.platforms)
        if(!scene.snapshot()->objects.count(p.object))throw std::invalid_argument("platform object missing");
    if(generation.empty())generation=fs::path(directory).parent_path().filename().string();
    std::vector<gpu_tasks::Device> adapters;
    if(!streams.empty()&&measurementHub().empty()){
        auto instance=render::VoxelDeviceContext::defaultInstance();
        adapters=gpu_tasks::measurementDevices(instance->vk(),false);
        if(!workers)workers=std::min<size_t>(4,adapters.size());
    }
    if(!workers||workers>4)throw std::invalid_argument("measurement slots must be 1..4");
    const auto budget=process::NodeBudget::hostCapacity();
    const auto used=process::NodeBudget(budget).used();
    const auto cost=Impl::reservation(streams.empty());
    auto available=[](uint64_t capacity,uint64_t reserved,uint64_t unit){
        return (capacity-std::min(capacity,reserved))/unit;
    };
    // Pin streams only once. When the host is busy, retain batching within
    // fewer lanes. Child::start obtains the actual lease under the node lock.
    auto slots=std::min<uint64_t>({workers,available(budget.cpu,used.cpu,cost.cpu),
        available(budget.ramMiB,used.ramMiB,cost.ramMiB)});
    if(cost.gpuMiB)slots=std::min(slots,available(budget.gpuMiB,used.gpuMiB,cost.gpuMiB));
    // The remote coordinator owns slot admission. Local GPU availability
    // cannot cap remote work on a CPU-only world host.
    if(!measurementHub().empty())slots=workers;
    // A coastal radar never forces a thermal camera into the CPU preview.
    // Group by backend before applying the slot budget, one minimum per
    // active backend. The node lease still guards actual worker admission.
    const unsigned gpuSlots=unsigned(std::max<uint64_t>(slots,1));
    using Plan=decltype(tasks::measurementPlan({},1));
    Plan plan;
    if(!streams.empty())plan=tasks::measurementPlan(std::move(streams),
        previewStreams.empty()?gpuSlots:std::max(1u,gpuSlots-1));
    std::vector<gpu_tasks::Demand> demands;
    for(auto& part:plan){
        bool radar=std::any_of(config.equipment.begin(),config.equipment.end(),[&](auto& e){
            return e.sensor.radar&&std::binary_search(part.ids.begin(),part.ids.end(),e.sensor.id);
        });
        demands.push_back({radar,cost.gpuMiB<<20,part.load});
    }
    std::vector<std::vector<std::string>> bindings;
    if(!adapters.empty())bindings=gpu_tasks::place(adapters,demands);
    const auto gpuCount=plan.size();
    if(!previewStreams.empty()){
        auto preview=tasks::measurementPlan(std::move(previewStreams),gpuCount?1u:gpuSlots);
        for(auto& p:preview){p.slot=plan.size();plan.push_back(std::move(p));}
    }
    if(!fs::create_directory(directory))throw std::runtime_error("measurement directory must be new");
    for(const auto& part:plan) {
        auto assigned=config;
        std::erase_if(assigned.equipment,[&](const auto& e){
            return !std::binary_search(part.ids.begin(),part.ids.end(),e.sensor.id);
        });
        const auto dir=fs::path(directory)/std::to_string(part.slot);
        if(!fs::create_directory(dir))throw std::runtime_error("measurement slot already exists");
        auto lane=std::make_unique<Impl>(scene,std::move(assigned),document,exe,dir.string(),capacity,archive);
        const bool preview=part.slot>=gpuCount;
        lane->assignment={{"version",1},{"generation",generation},{"slot",part.slot},
            {"equipment_ids",part.ids},{"backend",preview?"coastal_preview":"vulkan"}};
        lane->coastal=preview;
        if(!preview)lane->assignment["requires_atomic"]=demands[part.slot].requiresAtomic;
        if(!preview&&!bindings.empty())lane->deviceOrder=std::move(bindings[part.slot]);
        lanes_.push_back(std::move(lane));
    }
    for(const auto& e:config.equipment) {
        SimDataBroker::instance().resetEquipmentChannel(e.sensor.id);
        EquipmentRegistry::instance().registerEquipment(e.equipment);
    }
    SimDataBroker::instance().enableHostFrameCache(true);
    scene.addPublicationParticipant("gpu-measurement-pool",[this](auto candidate){
        // No lane may keep an old archive in flight across a topology commit.
        if(candidate->contentRevision==lanes_.front()->scene.snapshot()->contentRevision)return;
        flush();
        for(auto& lane:lanes_)lane->prepare(candidate);
    });
}
VoxelEquipmentProcess::~VoxelEquipmentProcess() {
    lanes_.front()->scene.removePublicationParticipant("gpu-measurement-pool");
    for(auto& lane:lanes_) {
        auto equipment=std::move(lane->config.equipment);
        lane.reset();
        for(const auto& e:equipment) {
            EquipmentRegistry::instance().unregisterEquipment(e.sensor.id);
            SimDataBroker::instance().unsubscribe(e.sensor.id);
        }
    }
}

void VoxelEquipmentProcess::Impl::beforeTick(const std::string& archive) {
    auto& p = *this;
    p.collect(false);
    p.active.clear();
    if(p.restarting) {
        if(p.outstanding||p.replaying)return;
        // Rebase only a newly started, unused worker. No samples are
        // synthesised for the interval where the group was unavailable.
        const auto state=p.scene.snapshot();
        if(state->tick!=p.warmTick)
            p.resume=std::make_shared<const json>(voxelSceneDescriptor(state,archive));
        const auto gapStart=p.retry.attempts?p.completedTick:p.warmTick;
        if(state->tick>gapStart)p.lostSteps+=state->tick-gapStart;
        for(const auto& [id,_]:p.controls)p.validFrom[id]=state->timeSeconds();
        p.restarting=false;
    }
    if(!p.allocated&&(p.retry.attempts||p.requestWarmup)&&(p.capacity>1||!p.retry.allowed(Clock::now())))return;
    for (const auto& e : p.config.equipment)
        if (enabled(e.sensor.id)) p.active.push_back(e.sensor.id);
    if(p.staged&&p.staged->active!=p.active)p.submitStaged();
    if(!p.allocated&&p.retry.locked())return;
    if (!p.active.empty()) {
        p.used = Clock::now();
        if (!p.allocated) {
            const auto state = p.scene.snapshot();
            p.initial = voxelSceneDescriptor(state, archive);
            p.previousRevision = state->contentRevision;
        }
    } else idle();
}

void VoxelEquipmentProcess::Impl::advanceMeasurements(const Descriptor& descriptor,earth::VoxelSceneSnapshotPtr state) {
    auto& p = *this;
    Impl::Work work{descriptor, std::exchange(p.initial, nullptr),
                    p.active, state, p.previousRevision, Clock::now()};
    work.resume=std::exchange(p.resume,nullptr);
    work.tuning=p.tuning;
    work.reset.assign(p.resetStreams.begin(),p.resetStreams.end());
    p.resetStreams.clear();
    const bool defer=!work.resume&&work.reset.empty()&&p.canStage() && state->contentRevision==p.previousRevision &&
        !p.due(state->tick,state->fixedStep,p.active);
    p.previousRevision=state->contentRevision;
    if(p.staged) {
        work.prefix=std::move(p.staged->prefix);
        work.prefix.push_back(std::move(p.staged->descriptor));
    }
    p.staged=std::move(work);
    if(!defer)p.submitStaged();
}

bool VoxelEquipmentProcess::Impl::poll() {
    auto& p=*this;
    p.collect(false);
    if(p.replaying){
        // Startup can overlap motion. Apply backpressure only while replaying
        // the finite gap, and keep servicing commands between nonblocking polls.
        if(p.outstanding&&p.submitted==p.warmTick)return true;
        const auto state=p.scene.snapshot();
        if(p.journal.empty()||p.journalIds!=p.demandIds()||!p.resetStreams.empty()||
           p.journal.back()->at("tick")!=state->tick||p.journal.front()->at("tick")>p.submitted){
            if(p.outstanding)return false;
            if(p.submitted>p.warmTick){
                if(state->tick>p.completedTick)p.lostSteps+=state->tick-p.completedTick;
                p.resetLane({});
            }
            p.replaying=false;
            return true;
        }
        while(p.submitted<state->tick&&p.outstanding<p.capacity){
            const auto offset=p.submitted+1-p.journal.front()->at("tick").get<uint64_t>();
            Impl::Work work{p.journal.at(offset),nullptr,p.journalIds,state,state->contentRevision,Clock::now()};
            work.truth.tick=++p.submitted;
            work.tuning=p.tuning;
            work.replay=true;
            work.committed=p.replayBoundary;
            p.staged=std::move(work);
            p.submitStaged();
        }
        if(p.outstanding||p.submitted!=state->tick)return false;
        p.replaying=p.restarting=false;
    }
    if(p.restarting||p.outstanding<p.capacity)return true;
    if(!p.canStage())return false;
    const auto state=p.scene.snapshot();
    std::vector<uint32_t> demand;
    for(const auto& e:p.config.equipment)if(enabled(e.sensor.id))demand.push_back(e.sensor.id);
    return (!p.staged||p.staged->active==demand)&&!p.due(state->tick+1,state->fixedStep,demand);
}
void VoxelEquipmentProcess::control(uint32_t id,const std::string& action,const std::string& consumer) {
    for(auto& lane:lanes_) {
        auto it=lane->controls.find(id);
        if(it==lane->controls.end())continue;
        auto next=it->second;
        const auto state=lane->scene.snapshot();
        if(action=="retune"){
            const auto args=json::parse(consumer);
            lane->submitStaged();
            lane->collect(true);
            auto& gate=lane->gates.at(id);
            lane->tracks.erase(id);
            if(args.value("scan","")=="echo_range"){
                const auto sensor=std::find_if(lane->config.equipment.begin(),lane->config.equipment.end(),
                    [id](const auto& e){return e.sensor.id==id;});
                if(sensor==lane->config.equipment.end())throw std::invalid_argument("unknown radar");
                lane->tracks[id].pulse=stations::tune(*sensor,lane->config,args).previewWaveform;
            }
            lane->tuning[std::to_string(id)]=args;
            gate.tick=state->tick;
            ++gate.revision;
            gate.firstFrame.reset();
            if(gate.mode==Impl::Acquisition::Held)gate.mode=Impl::Acquisition::Standby;
            lane->validFrom[id]=state->timeSeconds();
            lane->resetStreams.insert(id);
            EquipmentRegistry::instance().setActive(id,false);
            return;
        }
        if(action=="acquisition"){
            using Mode=Impl::Acquisition;
            if(consumer!="standby"&&consumer!="single"&&consumer!="continuous")
                throw std::invalid_argument("unsupported acquisition mode");
            auto& gate=lane->gates.at(id);
            const auto mode=consumer=="standby"?Mode::Standby:consumer=="single"?Mode::Single:Mode::Continuous;
            if(gate.mode==mode&&mode!=Mode::Single)return;
            // Drain queued frames under the old gate. An armed exposure must start after this boundary.
            lane->submitStaged();
            lane->collect(true);
            gate.mode=mode;
            gate.firstFrame.reset();
            gate.tick=state->tick;
            ++gate.revision;
            lane->resetStreams.insert(id);
            lane->validFrom[id]=state->timeSeconds();
            EquipmentRegistry::instance().setActive(id,false);
            return;
        }
        next.apply(action,consumer,state->tick);
        if(next.revision==it->second.revision)return;
        const bool was=lane->enabled(id);
        const bool alone=std::none_of(lane->controls.begin(),lane->controls.end(),
            [&](const auto& entry){return entry.first!=id&&lane->enabled(entry.first);});
        // Stopping the last user must also cancel a blocked cold launch.
        // A shared lane keeps its child and all unrelated stream histories.
        if((alone&&(action=="restart"||action=="stop"))||(action=="restart"&&lane->retry.locked())){
            it->second=std::move(next);
            lane->resetLane({});
            lane->requestWarmup=action=="restart"&&lane->capacity>1;
            return;
        }
        // The boundary applies to one stream. Finish already submitted work
        // on its lane, without touching another lane or changing the clock.
        lane->submitStaged();
        lane->collect(true);
        it->second=std::move(next);
        const bool now=lane->enabled(id);
        if(action=="restart"||action=="stop"||was!=now){
            lane->resetStreams.insert(id);
            lane->validFrom[id]=state->timeSeconds();
            EquipmentRegistry::instance().setActive(id,false);
        }
        return;
    }
    throw std::invalid_argument("unknown measurement task");
}
void VoxelEquipmentProcess::flush() {
    for(auto& lane:lanes_)lane->submitStaged();
    for(auto& lane:lanes_){
        lane->collect(true);
        // A pause/step checkpoint is a publication barrier even if it arrived
        // between replay batches. Never seal an intermediate watermark.
        while(lane->replaying&&!lane->poll())lane->collect(true);
    }
}
void VoxelEquipmentProcess::Impl::idle() {
    auto& p = *this;
    p.collect(false);
    {
        std::lock_guard lock(p.mutex);
        if (!p.allocated || p.outstanding || p.staged) return;
    }
    try{p.check();}catch(const std::exception& ex){p.resetLane(ex.what());return;}
    if (ms(p.used) <= 5000) return;
    for (const auto& e : p.config.equipment)
        if (enabled(e.sensor.id)) return;
    p.resetLane({});
}
json VoxelEquipmentProcess::Impl::diagnostics() const {
    const auto& p = *this;
    std::lock_guard lock(p.mutex);
    auto streams=json::object();
    for(const auto& [id,control]:controls){
        const auto subscribed=SimDataBroker::instance().isSubscribed(id);
        const auto& gate=gates.at(id);
        streams[std::to_string(id)]={{"acquisition",gate.label()},{"mode_tick",gate.tick},{"mode_revision",gate.revision},
            {"policy",control.policy()},{"task_revision",control.revision},
            {"effective_after_tick",control.changedAt},{"consumers",control.consumers},
            {"demand",gate.open()&&control.needed(subscribed)},{"subscribed",subscribed},
            {"awaiting_sample",validFrom.count(id)>0}};
        if(const auto t=tracks.find(id);t!=tracks.end()&&!t->second.report.empty()&&!validFrom.count(id))
            streams.at(std::to_string(id))["range_track"]=t->second.report;
        if(gate.firstFrame)streams.at(std::to_string(id))["first_frame"]=*gate.firstFrame;
    }
    const bool demanded=std::any_of(controls.begin(),controls.end(),[&](const auto& entry){return enabled(entry.first);});
    return {{"pid",p.workerPid()},{"remote",!hub.empty()},{"node",node},
        {"snapshot_bytes",snapshotBytes},{"result_bytes",resultBytes},
        {"state",retry.locked()?"fault":p.restarting||(!p.allocated&&retry.attempts&&demanded)?"recovering":
                p.allocated?(p.outstanding?"busy":"ready"):"idle"},
        {"streams",std::move(streams)},{"failures",retry.failures},{"retry_attempts",retry.attempts},
        {"last_error",lastError},{"failed_tick",failedTick},{"skipped_steps",lostSteps},{"replayed_steps",replayed},{"replay_pending",replaying},
        {"capacity",p.capacity},{"kind",coastal?"coastal_measurements":"gpu_measurements"},{"pending",p.outstanding},{"high_watermark",p.highWatermark},
        {"completed_tick",p.completedTick},{"jobs",p.jobs},{"rpc_batches",p.rpcBatches},{"staged_ticks",p.staged?1+p.staged->prefix.size():0},{"starts",p.starts},{"published",p.published},
        {"rejected_windows",p.rejected},{"sensor_ms",p.sensorMs},{"roundtrip_ms",p.roundtripMs},
        {"topology_drain_ms",p.topologyDrainMs},{"topology_prepare_ms",p.topologyPrepareMs},
        {"topology_stages",p.topologyStages},
        {"initialization_ms",p.initializationMs},{"last_products",p.lastProducts},{"scheduler",p.scheduler},
        {"slot",assignment.at("slot")},{"equipment_ids",assignment.at("equipment_ids")},
        {"generation",assignment.at("generation")},{"sample_items",sampleItems},
        {"local_cpu_slots",p.workerPid()&&hub.empty()?reservedCpu:0},
        {"reserved_ram_mib",p.workerPid()?reservation(coastal).ramMiB:0},
        {"reserved_gpu_mib",p.workerPid()?reservation(coastal).gpuMiB:0},
        {"backend",coastal?"CPU / coastal surface preview":"Vulkan GPU"}};
}
void VoxelEquipmentProcess::beforeTick(const std::string& archive) {
    for(auto& lane:lanes_)lane->beforeTick(archive);
}
void VoxelEquipmentProcess::advanceMeasurements(const std::string& archive) {
    // Freeze all poses and the archive reference exactly once per world step.
    const auto state=lanes_.front()->scene.snapshot();
    Impl::Descriptor descriptor;
    for(auto& lane:lanes_) {
        const bool unavailable=lane->restarting||(!lane->allocated&&lane->initial.is_null());
        if(unavailable&&!lane->retry.attempts)continue;
        if(!descriptor)descriptor=std::make_shared<const json>(voxelSceneDescriptor(state,archive));
        if(lane->capacity>1)lane->record(descriptor,unavailable?lane->demandIds():lane->active);
        if(unavailable)continue;
        lane->advanceMeasurements(descriptor,state);
    }
}
bool VoxelEquipmentProcess::poll() {
    bool ready=true;
    for(auto& lane:lanes_)ready=lane->poll()&&ready;
    return ready;
}
void VoxelEquipmentProcess::idle(const std::string& archive) {
    for (auto& lane : lanes_) {
        lane->idle();
        // The service gates the world clock independently of VoxelScene::paused().
        if (lane->allocated || archive.empty() || lane->capacity <= 1 ||
            !lane->retry.allowed(Clock::now()) ||
            (lane->scene.snapshot()->tick != 0 && !lane->retry.attempts && !lane->requestWarmup)) continue;
        const auto& devices = lane->config.equipment;
        if (std::none_of(devices.begin(), devices.end(),
                         [&](const auto& e) { return lane->enabled(e.sensor.id); })) continue;
        const auto state = lane->scene.snapshot();
        lane->previousRevision = state->contentRevision;
        lane->restarting=lane->retry.attempts!=0||lane->requestWarmup;
        lane->requestWarmup=false;
        lane->warmTick=state->tick;
        lane->used = Clock::now();
        auto first=voxelSceneDescriptor(state,archive);
        auto& journal=lane->journal;
        if(lane->retry.attempts&&!journal.empty()&&lane->resetStreams.empty()&&
           journal.back()->at("tick")==state->tick&&journal.back()->at("content_revision")==state->contentRevision&&
           journal.front()->at("tick")<=lane->completedTick&&lane->journalIds==lane->demandIds()){
            // Prime the exposure/CPI history before the last committed sample.
            uint64_t historySteps=2;
            for(const auto id:lane->journalIds){
                const auto seconds=core::toSeconds(lane->deadlines.at(id).at(1));
                historySteps=std::max(historySteps,uint64_t(std::ceil(seconds/state->fixedStep))+1);
            }
            while(journal.size()>1&&journal[1]->at("tick").get<uint64_t>()+historySteps<=lane->completedTick)journal.pop_front();
            first=*journal.front();
            lane->replaying=true;
            lane->replayBoundary=lane->completedTick;
            lane->submitted=lane->warmTick=first.at("tick").get<uint64_t>();
        }
        lane->staged = Impl::Work{nullptr, std::move(first),
                                  {}, state, state->contentRevision, lane->used};
        lane->submitStaged();
    }
}
json VoxelEquipmentProcess::takeTimings() {
    json result=json::array();
    for(auto& lane:lanes_){
        for(auto& sample:lane->timings){
            sample["slot"]=lane->assignment.at("slot");
            result.push_back(std::move(sample));
        }
        lane->timings.clear();
    }
    return result;
}
json VoxelEquipmentProcess::diagnostics() const {
    json pool,workers=json::array();
    uint64_t watermark=UINT64_MAX;
    for(const auto& lane:lanes_){
        auto row=lane->diagnostics();
        if(lane->allocated)watermark=std::min(watermark,lane->completedTick);
        if(pool.is_null())pool=row;
        else {
            for(const auto* key:{"pending","capacity","jobs","rpc_batches","staged_ticks","starts",
                                  "published","last_products","rejected_windows","sample_items"})
                pool[key]=pool.at(key).get<uint64_t>()+row.at(key).get<uint64_t>();
            for(const auto* key:{"snapshot_bytes","result_bytes"})
                pool[key]=pool.at(key).get<uint64_t>()+row.at(key).get<uint64_t>();
            for(const auto* key:{"roundtrip_ms","sensor_ms","initialization_ms","high_watermark"})
                if(row.at(key)>pool.at(key))pool[key]=row.at(key);
            if(pool["pid"]==0&&row["pid"]!=0)pool["pid"]=row["pid"];
        }
        workers.push_back(std::move(row));
    }
    if(watermark!=UINT64_MAX)pool["completed_tick"]=watermark;
    if(lanes_.size()>1) {
        pool.erase("node"); // A multi-lane pool has no single node identity.
        pool["state"]=pool["pending"]!=0?"busy":pool["pid"]!=0?"ready":"idle";
        // Keep the single-worker diagnostic contract for existing benchmarks.
        auto& combined=pool["scheduler"];
        combined=json::object();
        for(const auto& worker:workers)for(const auto& [key,value]:worker.at("scheduler").items()){
            if(key=="batching")combined[key]=combined.value(key,true)&&value.get<bool>();
            else if(key=="max_batch_size"||key=="active_queues_peak")combined[key]=std::max(combined.value(key,0u),value.get<unsigned>());
            else if(value.is_number_unsigned())combined[key]=combined.value(key,uint64_t(0))+value.get<uint64_t>();
        }
        for(const auto* key:{"slot","equipment_ids","reserved_ram_mib","reserved_gpu_mib","topology_stages"})
            pool.erase(key);
    }
    pool["workers"]=std::move(workers);
    return pool;
}

int runVoxelMeasurementWorker(int argc,char** argv){
    if(argc!=5)return 64;::prctl(PR_SET_PDEATHSIG,SIGKILL);if(::getppid()!=std::atoi(argv[4]))return 65;::signal(SIGPIPE,SIG_IGN);
    const int protocol=::dup(STDOUT_FILENO);::dup2(STDERR_FILENO,STDOUT_FILENO);auto logger=spdlog::stderr_color_mt("measurement-task");spdlog::set_default_logger(logger);
    uint64_t sequence=0;
    try{
        const auto bootstrap=readJson(argv[2],2*1024*1024);
        const auto& assignment=bootstrap.at("assignment");
        std::string gpuId;
        const bool coastal=assignment.at("backend")=="coastal_preview";
        if(assignment.at("version")!=1 || (!coastal&&assignment.at("backend")!="vulkan"))
            throw std::runtime_error("unsupported measurement assignment");
        auto config=earth::VoxelEquipmentConfig::parse(bootstrap.at("config"),argv[2]);
        const auto ids=assignment.at("equipment_ids").get<std::set<uint32_t>>();
        std::erase_if(config.equipment,[&](const auto& e){return !ids.count(e.sensor.id);});
        if(ids.empty()||ids.size()!=config.equipment.size()||ids.size()!=assignment.at("equipment_ids").size())
            throw std::runtime_error("invalid task assignment");
        const auto authored=config;
        json applied=json::object();
        VoxelSceneReadView view(coastal ? &vsgraysim::coastal::project : nullptr);std::vector<earth::VoxelSceneSnapshotPtr> history{view.update(readJson(argv[3],2*1024*1024))};std::map<std::string,std::function<void(earth::VoxelSceneSnapshotPtr)>> participants;
        earth::VoxelSceneReader source{[&]{return history.back();},[&](double t){return earth::sampleVoxelSceneHistory(history,t);},[&]{return history;},[&](const std::string& key,std::function<void(earth::VoxelSceneSnapshotPtr)> prepare){participants[key]=std::move(prepare);},[&](const std::string& key){participants.erase(key);}};
        SimDataBroker::instance().enableHostFrameCache(true);std::vector<std::vector<uint8_t>> payloads;
        auto& broker=SimDataBroker::instance();
        std::unique_ptr<earth::VoxelEquipmentRuntime> runtime;
        std::unique_ptr<CoastalRadarPreview> preview;
        const auto helper=std::getenv("VSGRAYSIM_COASTAL_HELPER");
        tasks::InstanceTasks executor(coastal&&helper&&std::string_view(helper)=="1"?1:0);
        if(coastal){
            if(!history.back()->ocean)throw std::runtime_error("preview requires ocean");
            preview=std::make_unique<CoastalRadarPreview>(config,history.back()->fixedStep);
            broker.serverOnline(true);
        } else {
            const bool radar=std::any_of(config.equipment.begin(),config.equipment.end(),
                [](auto& e){return bool(e.sensor.radar);});
            auto instance=render::VoxelDeviceContext::defaultInstance();
            gpuId=gpu_tasks::measurementDevices(instance->vk(),radar).front().uuid;
            if(::setenv("VSGRAYSIM_SENSOR_GPU",gpuId.c_str(),1))throw std::runtime_error("cannot bind measurement adapter");
            runtime=std::make_unique<earth::VoxelEquipmentRuntime>(source,std::move(config),nullptr,true);
            runtime->setTopologyBuildDemand([&](uint32_t id){return broker.isSubscribed(id);});
        }
#if defined(__GLIBC__)
        // Return temporary archive decode buffers before admitting a renderer
        // on the same host. Never trim the heap on a simulation step.
        ::malloc_trim(0);
#endif
        auto collect=[&](const auto& frame){payloads.push_back(wire::encodeSensorProduct(wire::SensorProduct(frame)));};broker.setFrameTap(collect,collect,collect,collect);
        writeJson(protocol,{{"ok",true},{"pid",::getpid()},{"assignment",assignment}});PipeReader commands;commands.fd=STDIN_FILENO;
        std::set<uint32_t> previousActive;
        json priorStep;
        auto decodeStep=[&](const json& data){
            if(!data.contains("changed_poses"))priorStep=data;
            else {
                if(priorStep.is_null()||data.at("base_tick")!=priorStep.at("tick")||
                   data.at("checkpoint_file")!=priorStep.at("checkpoint_file")||
                   data.at("content_revision")!=priorStep.at("content_revision")||
                   !data.at("changed_poses").is_object()||data.contains("objects"))
                    throw std::runtime_error("invalid equipment pose delta baseline");
                auto poses=std::move(priorStep.at("objects"));
                for(const auto& [id,pose]:data.at("changed_poses").items())poses.at(id)=pose;
                priorStep=data;
                priorStep.erase("changed_poses");
                priorStep.erase("base_tick");
                priorStep["objects"]=std::move(poses);
            }
            return view.update(priorStep);
        };
        for(;;){json request;try{request=commands.line(-1,8*1024*1024);}catch(const std::exception&){break;}if(request.at("sequence")!=sequence+1)throw std::runtime_error("out of order equipment task");
            ++sequence;
            const auto& task=request.at("task");
            const auto& descriptor=request.at("descriptor");
            for(const auto* key:{"generation","slot","epoch"})if(task.at(key)!=assignment.at(key))
                throw std::runtime_error("measurement assignment mismatch");
            for(const auto* key:{"tick","revision","content_revision"})if(task.at(key)!=descriptor.at(key))
                throw std::runtime_error("measurement snapshot mismatch");
            if(task.at("sequence")!=sequence||task.at("operation")!=request.at("operation"))
                throw std::runtime_error("measurement task mismatch");
            const auto op=request.at("operation").get<std::string>();
            const auto decode=Clock::now();
            auto append=[&](earth::VoxelSceneSnapshotPtr state){
                if(state->tick!=history.back()->tick+1||state->fixedStep!=history.back()->fixedStep)
                    throw std::runtime_error("GPU truth history gap");
                history.push_back(std::move(state));
                while(history.size()>2&&(history.size()>512||history[1]->timeSeconds()<history.back()->timeSeconds()-2.))
                    history.erase(history.begin());
            };
            earth::VoxelEquipmentRuntime::Statistics stats{};
            uint64_t sampleItems=0;
            if(op=="advance"){
                if(request.contains("resume")){
                    if(!priorStep.is_null()||!previousActive.empty())throw std::runtime_error("invalid warm resume");
                    const auto state=view.update(request.at("resume"));
                    if(state->tick<=history.back()->tick||state->contentRevision!=history.back()->contentRevision)
                        throw std::runtime_error("invalid resume boundary");
                    history.push_back(state);
                    if(runtime)runtime->advanceMeasurements(); // no subscriptions during the gap
                    history.erase(history.begin());
                }
                if(request.contains("tuning"))for(const auto& [key,args]:request.at("tuning").items()){
                    if(applied.contains(key)&&applied.at(key)==args)continue;
                    const auto spec=std::find_if(authored.equipment.begin(),authored.equipment.end(),
                        [&](const auto& e){return std::to_string(e.sensor.id)==key;});
                    if(spec==authored.equipment.end())throw std::invalid_argument("unassigned receiver tuning");
                    auto next=stations::tune(*spec,authored,args);
                    if(runtime)runtime->retune(next);
                    else for(auto& channel:config.equipment)if(channel.sensor.id==next.sensor.id)channel=next;
                    applied[key]=args;
                }
                if(request.contains("reset"))for(auto id:request.at("reset").get<std::set<uint32_t>>()){
                    if(!ids.count(id))throw std::runtime_error("unassigned reset");
                    if(preview)preview->reset(id);
                    if(previousActive.erase(id))broker.unsubscribe(id);
                }
                auto active=request.at("enabled").get<std::set<uint32_t>>();
                if(!std::includes(ids.begin(),ids.end(),active.begin(),active.end()))
                    throw std::runtime_error("unassigned measurement stream");
                if (active != previousActive) {
                    for (const auto id : previousActive) if (!active.count(id)) broker.unsubscribe(id);
                    for (const auto id : active) if (!previousActive.count(id)) broker.subscribe(id);
                    previousActive = std::move(active);
                }
                payloads.clear();
            }
            auto pulses=[&]{
                const auto begin=Clock::now();
                executor.beginStep();
                sampleItems+=preview->advance(config,source,executor);
                stats.sensorMs+=ms(begin);
            };
            if(request.contains("prefix")) {
                const auto& prefix=request.at("prefix");
                if(op!="advance"||!prefix.is_array()||prefix.size()>3)throw std::runtime_error("invalid truth batch");
                for(const auto& item:prefix) {
                    const auto prior=decodeStep(item);
                    if(prior->contentRevision!=history.back()->contentRevision)
                        throw std::runtime_error("truth batch crosses geometry change");
                    append(prior);
                    if(preview)pulses();
                }
            }
            const auto snapshot=op=="advance"?decodeStep(descriptor):view.update(descriptor);
            if(op=="prepare"){
                const auto decodeMs=ms(decode);
                for(const auto& [key,prepare]:participants)prepare(snapshot);
                if(preview){
                    writeJson(protocol,{{"ok",true},{"sequence",sequence},{"task",task},{"stages",{{"decode_ms",decodeMs}}}});
                    continue;
                }
                const auto build=runtime->latestTopologyBuild();
                const auto& gpu=build.gpu;
                const json stages={{"decode_ms",decodeMs},{"sensor_data_ms",build.dataMs},{"sensor_build_ms",build.totalMs},
                    {"gpu_resources_ms",gpu.resourcesMs},{"gpu_acceleration_submit_ms",gpu.accelerationSubmitMs},
                    {"gpu_graphs_ms",gpu.graphsMs},{"acceleration_built",gpu.resources.accelerationBuilt},
                    {"acceleration_reused",gpu.resources.accelerationReused},
                    {"triangles_built",gpu.resources.accelerationTrianglesBuilt}};
                writeJson(protocol,{{"ok",true},{"sequence",sequence},{"task",task},{"stages",stages}});
                continue;
            }
            if(op!="advance")throw std::runtime_error("unknown GPU task operation");
            append(snapshot);
            if(preview)pulses();
            else {
                runtime->advanceMeasurements();
                stats=runtime->statistics();
            }
            json sizes=json::array();for(const auto& bytes:payloads)sizes.push_back(bytes.size());
            const auto& gpu=stats.gpu;
            const json scheduler={{"device_uuid",gpuId},{"active_queues_peak",gpu.peakQueues},
                {"graph_tasks",gpu.graphTasks},{"queue_submissions",gpu.queueSubmissions},
                {"trace_strips",gpu.traceStrips},{"shared_refits",gpu.sharedRefits},{"batching",gpu.batching},{"graph_submissions",gpu.graphSubmissions},{"readback_batches",gpu.readbackBatches},{"measurements",gpu.measurements},{"stationary_cpis",gpu.stationaryCpis},{"dynamic_cpis",gpu.dynamicCpis},{"multi_equipment_batches",gpu.multiEquipmentBatches},{"max_batch_size",gpu.maxBatchSize}};
            writeJson(protocol,{{"ok",true},{"sequence",sequence},{"task",task},{"sample_items",sampleItems},{"payload_sizes",sizes},{"sensor_ms",stats.sensorMs},{"rejected_windows",stats.rejectedWindows},{"scheduler",scheduler}});for(const auto& bytes:payloads)writeAll(protocol,bytes.data(),bytes.size());
        }
        broker.setFrameTap(nullptr,nullptr,nullptr,nullptr);::close(protocol);return 0;
    }catch(const std::exception& e){try{writeJson(protocol,{{"ok",false},{"sequence",sequence},{"error",e.what()}});}catch(...){}spdlog::error("GPU task process: {}",e.what());::close(protocol);return 2;}
}
}
