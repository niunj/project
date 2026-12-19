#include <vsgraysim/broker/VoxelEquipmentProcess.h>
#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include <vsgraysim/broker/SensorProductCodec.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>
#include <cmath>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <vsgraysim/process/Process.h>
#include <sys/wait.h>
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
using json=nlohmann::json;namespace fs=std::filesystem;using Clock=std::chrono::steady_clock;
double ms(Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
void writeAll(int fd,const void* value,size_t size){auto* bytes=static_cast<const char*>(value);while(size){const auto n=::write(fd,bytes,size);if(n<0&&errno==EINTR)continue;if(n<=0)throw std::runtime_error("task pipe write failed");bytes+=n;size-=size_t(n);}}
void writeJson(int fd,const json& j){const auto line=j.dump()+"\n";if(line.size()>2*1024*1024)throw std::runtime_error("task descriptor exceeds 2 MiB");writeAll(fd,line.data(),line.size());}
struct PipeReader {
    int fd=-1;std::string buffer;size_t offset=0;
    bool fill(int timeout=30000){if(offset){buffer.erase(0,offset);offset=0;}pollfd descriptor{fd,POLLIN,0};int ready;do{ready=::poll(&descriptor,1,timeout);}while(ready<0&&errno==EINTR);if(ready<=0)throw std::runtime_error("measurement task timeout");char data[65536];ssize_t n;do{n=::read(fd,data,sizeof(data));}while(n<0&&errno==EINTR);if(n<=0)return false;buffer.append(data,size_t(n));return true;}
    json line(int timeout=30000){for(;;){const auto end=buffer.find('\n',offset);if(end!=std::string::npos){auto out=json::parse(buffer.begin()+offset,buffer.begin()+end);offset=end+1;return out;}if(buffer.size()-offset>2*1024*1024)throw std::runtime_error("oversized task line");if(!fill(timeout))throw std::runtime_error("measurement worker pipe closed");}}
    std::vector<uint8_t> bytes(size_t count){if(count>16*1024*1024)throw std::runtime_error("oversized measurement payload");std::vector<uint8_t> out;out.reserve(count);while(count){const size_t available=std::min(count,buffer.size()-offset);if(available){out.insert(out.end(),buffer.data()+offset,buffer.data()+offset+available);offset+=available;count-=available;}else if(!fill())throw std::runtime_error("truncated measurement payload");}return out;}
};
json readJson(const std::string& path,uint64_t limit){if(!fs::is_regular_file(path)||fs::file_size(path)>limit)throw std::runtime_error("invalid task resource: "+path);std::ifstream input(path);return json::parse(input);}
void atomicJson(const fs::path& path,const json& value){const auto tmp=path.string()+".pending";std::ofstream output(tmp);output<<value;output.close();if(!output)throw std::runtime_error("cannot write task resource");fs::rename(tmp,path);}
bool enabled(uint32_t id){auto e=EquipmentRegistry::instance().findById(id);return e&&e->powered&&SimDataBroker::instance().isSubscribed(id);}
}
struct VoxelEquipmentProcess::Impl {
    struct Work {
        json descriptor;
        json initial;
        std::vector<uint32_t> active;
        earth::VoxelSceneSnapshotPtr truth;
        uint64_t previousRevision;
        Clock::time_point queued;
    };
    struct Completion {
        std::vector<wire::SensorProduct> products;
        json scheduler;
        uint64_t rejected = 0;
        double measurementMs = 0, queueMs = 0, rpcMs = 0, startupMs = 0;
        Work work;
    };

    earth::VoxelScene& scene;
    earth::VoxelEquipmentConfig config;
    json document;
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
    size_t outstanding = 0;
    int input = -1, output = -1;
    PipeReader reader;
    uint64_t sequence = 0;

    // Owner-thread state. Capture subscription demand and the exact input
    // snapshot at submission rather than looking at a newer world on the lane.
    json initial;
    std::vector<uint32_t> active;
    uint64_t previousRevision = 0;
    bool allocated = false;
    size_t highWatermark = 0;
    uint64_t published = 0, rejected = 0, jobs = 0, starts = 0, completedTick = 0;
    double sensorMs = 0, roundtripMs = 0, initializationMs = 0;
    double topologyDrainMs = 0, topologyPrepareMs = 0;
    Clock::time_point used = Clock::now();
    json scheduler = json::object(), timings = json::array();
    uint32_t lastProducts = 0;

    Impl(earth::VoxelScene& s, earth::VoxelEquipmentConfig c, json d,
         std::string e, std::string root, size_t slots, earth::VoxelLiveArchiveWriter* publication)
        : scene(s), config(std::move(c)), document(std::move(d)), executable(std::move(e)),
          directory(std::move(root)), capacity(slots),archive(publication) {
        if (capacity < 1 || capacity > 4) throw std::invalid_argument("invalid GPU measurement queue capacity");
    }

    ~Impl() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
            waiting.clear();
            if (executor.joinable() && outstanding ) child.kill();
        }
        wake.notify_all();
        if (executor.joinable()) executor.join();
        stop();
    }

    void check() {
        std::lock_guard lock(mutex);
        if(child.pid()&&!child.running()) {
            input=output=-1;
            reader={};
            throw std::runtime_error("GPU task process exited unexpectedly, status="+std::to_string(child.exitCode()));
        }
    }

    json rpc(json request) {
        request["sequence"] = ++sequence;
        writeJson(input, request);
        auto response = reader.line();
        if (response.value("sequence", uint64_t(0)) != sequence || !response.value("ok", false))
            throw std::runtime_error(response.value("error", std::string("measurement task acknowledgement mismatch")));
        return response;
    }

    void stop() {
        std::lock_guard lock(mutex);
        child.stop();
        input=output=-1;
        reader={};
    }

    double start(const json& descriptor) {
        const auto begin = Clock::now();
        ::signal(SIGPIPE, SIG_IGN);
        const auto configPath = (fs::path(directory) / "equipment.json").string();
        const auto initialPath = (fs::path(directory) / "initial.json").string();
        atomicJson(configPath, document);
        atomicJson(initialPath, descriptor);

        process::Launch launch;
        launch.executable=executable;
        launch.arguments={"--measurement-worker",configPath,initialPath,std::to_string(::getpid())};
        launch.captureOutput=true;
        launch.cost={1,512,512};
        {
            std::lock_guard lock(mutex);
            if(stopping)throw std::runtime_error("measurement worker stopping");
            child.start(launch);
            input=child.input();
            output=child.output();
        }
        reader.fd = output;
        sequence = 0;
        try {
            const auto ready = reader.line(120000);
            if (!ready.value("ok", false))
                throw std::runtime_error(ready.value("error", std::string("GPU process initialization failed")));
        } catch (...) {
            stop();
            throw;
        }
        return ms(begin);
    }

    Completion measure(Work work) {
        Completion result;
        result.queueMs = ms(work.queued);
        if (!work.initial.is_null()) result.startupMs = start(work.initial);
        const auto begin = Clock::now();
        const auto reply = rpc({{"operation","advance"},{"descriptor",work.descriptor},{"enabled",work.active}});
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
                const bool version = frame.surface_revision == work.truth->contentRevision ||
                                     frame.surface_revision == work.previousRevision;
                const bool scheduled = std::find(work.active.begin(), work.active.end(), frame.sensor_id) != work.active.end();
                if (!scheduled || !version || !std::isfinite(frame.sim_time) ||
                    frame.sim_time > work.truth->timeSeconds() + 1e-9)
                    throw std::runtime_error("GPU product does not match submitted truth");
            }, product);
            result.products.push_back(std::move(product));
        }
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
        const auto begin = Clock::now();
        for (const auto& product : result.products) std::visit([&](const auto& frame) {
            if (!enabled(frame.sensor_id)) return;
            auto& broker = SimDataBroker::instance();
            using T = std::decay_t<decltype(frame)>;
            bool accepted;
            if constexpr (std::is_same_v<T, RadarFrame>) accepted = broker.publishRadar(frame);
            else if constexpr (std::is_same_v<T, SarFrame>) accepted = broker.publishSar(frame);
            else if constexpr (std::is_same_v<T, IrFrame>) accepted = broker.publishIr(frame);
            else accepted = broker.publishVis(frame);
            if (accepted) {
                ++published;
                EquipmentRegistry::instance().setActive(frame.sensor_id, true);
            } else if (enabled(frame.sensor_id)) {
                throw std::runtime_error("world broker rejected GPU task product");
            }
        }, product);
        for (const auto& e : config.equipment)
            if (!enabled(e.sensor.id)) EquipmentRegistry::instance().setActive(e.sensor.id, false);
        if (result.startupMs > 0) {
            initializationMs = result.startupMs;
            ++starts;
        }
        sensorMs = result.measurementMs;
        roundtripMs = result.rpcMs;
        rejected = result.rejected;
        scheduler = std::move(result.scheduler);
        lastProducts = uint32_t(result.products.size());
        completedTick = result.work.truth->tick;
        ++jobs;
        if (lastProducts) {
            if (timings.size() == 600) timings.erase(timings.begin());
            timings.push_back({{"sensor_ms",sensorMs},{"roundtrip_ms",roundtripMs},{"queue_ms",result.queueMs},
                {"completion_ms",ms(result.work.queued)},{"publish_ms",ms(begin)}});
        }
    }

    void collect(bool drain) {
        for (;;) {
            std::optional<Completion> result;
            {
                std::unique_lock lock(mutex);
                if (drain)
                    wake.wait(lock, [&]{ return failure || !outstanding || !completed.empty(); });
                if (failure) std::rethrow_exception(failure);
                if (completed.empty()) return;
                result.emplace(std::move(completed.front()));
                completed.pop_front();
                --outstanding;
            }
            publish(std::move(*result));
        }
    }

    void prepare(earth::VoxelSceneSnapshotPtr candidate) {
        if (candidate->contentRevision == scene.snapshot()->contentRevision) return;
        if (!allocated) {
            if (initial.is_null()) return;
            // If the very first tick changes topology, the old scene must
            // exist in the child before it can stage the new one.
            initializationMs = start(initial);
            ++starts;
            initial = nullptr;
            allocated = true;
        }
        // Older exposures and the startup descriptor still reference the old
        // archive. Drain before replacing it and before staging the next AS.
        const auto drainStart = Clock::now();
        collect(true);
        topologyDrainMs = ms(drainStart);
        const auto prepareStart = Clock::now();
        const auto temporary = fs::path(directory) / ("prepare-" + std::to_string(candidate->contentRevision) + ".json");
        auto path=temporary.string();
        try {
            if(archive)path=archive->publish(candidate);
            else atomicJson(temporary,earth::encodeVoxelSceneSnapshot(candidate));
            const auto archiveMs=ms(prepareStart);
            const auto reply=rpc({{"operation","prepare"},{"descriptor",voxelSceneDescriptor(candidate,path)}});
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
        json document, std::string exe, std::string directory, size_t capacity,earth::VoxelLiveArchiveWriter* archive)
    : impl_(std::make_unique<Impl>(scene, std::move(config), std::move(document),
                                   std::move(exe), std::move(directory), capacity,archive)) {
    if (scene.snapshot()->ocean) throw std::invalid_argument("voxel GPU measurements do not yet support ocean refraction/underwater spectral transport");
    if (!fs::create_directory(impl_->directory)) throw std::runtime_error("GPU task directory must be new");
    for (const auto& e : impl_->config.equipment) {
        if (EquipmentRegistry::instance().findById(e.sensor.id)) throw std::invalid_argument("equipment id already registered");
        if (!e.mountObject.empty() && !scene.snapshot()->objects.count(e.mountObject)) throw std::invalid_argument("equipment mount object missing");
    }
    for (const auto& p : impl_->config.platforms)
        if (!scene.snapshot()->objects.count(p.object)) throw std::invalid_argument("platform object missing");
    for (const auto& e : impl_->config.equipment) {
        SimDataBroker::instance().resetEquipmentChannel(e.sensor.id);
        EquipmentRegistry::instance().registerEquipment(e.equipment);
    }
    SimDataBroker::instance().enableHostFrameCache(true);
    scene.addPublicationParticipant("gpu-measurement-pool", [this](auto candidate){ impl_->prepare(std::move(candidate)); });
}
VoxelEquipmentProcess::~VoxelEquipmentProcess() {
    auto& scene = impl_->scene;
    scene.removePublicationParticipant("gpu-measurement-pool");
    const auto equipment = std::move(impl_->config.equipment);
    impl_.reset();
    for (const auto& e : equipment) {
        EquipmentRegistry::instance().unregisterEquipment(e.sensor.id);
        SimDataBroker::instance().unsubscribe(e.sensor.id);
    }
}

void VoxelEquipmentProcess::beforeTick(const std::string& archive) {
    auto& p = *impl_;
    if (!poll()) p.collect(true); // Other source users may call tick directly.
    p.active.clear();
    for (const auto& e : p.config.equipment)
        if (enabled(e.sensor.id)) p.active.push_back(e.sensor.id);
    if (!p.active.empty()) {
        p.used = Clock::now();
        if (!p.allocated) {
            const auto state = p.scene.snapshot();
            p.initial = voxelSceneDescriptor(state, archive);
            p.previousRevision = state->contentRevision;
        }
    } else idle();
}

void VoxelEquipmentProcess::advanceMeasurements(const std::string& archive) {
    auto& p = *impl_;
    if (!p.allocated && p.initial.is_null()) return;
    const auto state = p.scene.snapshot();
    Impl::Work work{voxelSceneDescriptor(state, archive), std::exchange(p.initial, nullptr),
                    p.active, state, p.previousRevision, Clock::now()};
    p.previousRevision = state->contentRevision;
    {
        std::lock_guard lock(p.mutex);
        if (p.outstanding >= p.capacity) throw std::logic_error("GPU measurement queue filled before submission");
        if (!p.executor.joinable()) p.executor = std::thread([impl=impl_.get()]{ impl->run(); });
        p.waiting.push_back(std::move(work));
        p.highWatermark = std::max(p.highWatermark, ++p.outstanding);
        p.allocated = true;
    }
    p.wake.notify_one();
    if (p.capacity == 1) p.collect(true);
}

bool VoxelEquipmentProcess::poll() {
    auto& p = *impl_;
    p.collect(false);
    std::lock_guard lock(p.mutex);
    return p.outstanding < p.capacity;
}
void VoxelEquipmentProcess::flush() { impl_->collect(true); }
void VoxelEquipmentProcess::idle() {
    auto& p = *impl_;
    p.collect(false);
    {
        std::lock_guard lock(p.mutex);
        if (!p.allocated || p.outstanding) return;
    }
    p.check();
    if (ms(p.used) <= 5000) return;
    for (const auto& e : p.config.equipment)
        if (enabled(e.sensor.id)) return;
    p.stop();
    p.allocated = false;
    p.lastProducts = 0;
}
json VoxelEquipmentProcess::diagnostics() const {
    const auto& p = *impl_;
    std::lock_guard lock(p.mutex);
    return {{"pid",p.child.pid()},{"state",p.failure?"fault":p.allocated?(p.outstanding?"busy":"ready"):"idle"},
        {"capacity",p.capacity},{"kind","gpu_measurements"},{"pending",p.outstanding},{"high_watermark",p.highWatermark},
        {"completed_tick",p.completedTick},{"jobs",p.jobs},{"starts",p.starts},{"published",p.published},
        {"rejected_windows",p.rejected},{"sensor_ms",p.sensorMs},{"roundtrip_ms",p.roundtripMs},
        {"topology_drain_ms",p.topologyDrainMs},{"topology_prepare_ms",p.topologyPrepareMs},
        {"topology_stages",p.topologyStages},
        {"initialization_ms",p.initializationMs},{"last_products",p.lastProducts},{"scheduler",p.scheduler},
        {"backend",p.allocated?"Vulkan GPU":"not allocated"}};
}
json VoxelEquipmentProcess::takeTimings() { return std::exchange(impl_->timings, json::array()); }

int runVoxelMeasurementWorker(int argc,char** argv){
    if(argc!=5)return 64;::prctl(PR_SET_PDEATHSIG,SIGKILL);if(::getppid()!=std::atoi(argv[4]))return 65;::signal(SIGPIPE,SIG_IGN);
    const int protocol=::dup(STDOUT_FILENO);::dup2(STDERR_FILENO,STDOUT_FILENO);auto logger=spdlog::stderr_color_mt("gpu-task");spdlog::set_default_logger(logger);
    uint64_t sequence=0;
    try{
        auto config=earth::VoxelEquipmentConfig::parse(readJson(argv[2],1024*1024),argv[2]);VoxelSceneReadView view;std::vector<earth::VoxelSceneSnapshotPtr> history{view.update(readJson(argv[3],2*1024*1024))};std::map<std::string,std::function<void(earth::VoxelSceneSnapshotPtr)>> participants;
        earth::VoxelSceneReader source{[&]{return history.back();},[&](double t){return earth::sampleVoxelSceneHistory(history,t);},[&]{return history;},[&](const std::string& key,std::function<void(earth::VoxelSceneSnapshotPtr)> prepare){participants[key]=std::move(prepare);},[&](const std::string& key){participants.erase(key);}};
        SimDataBroker::instance().enableHostFrameCache(true);std::vector<std::vector<uint8_t>> payloads;
        earth::VoxelEquipmentRuntime runtime(source,std::move(config),nullptr,true);auto& broker=SimDataBroker::instance();
        runtime.setTopologyBuildDemand([&](uint32_t id){return broker.isSubscribed(id);});
        auto collect=[&](const auto& frame){payloads.push_back(wire::encodeSensorProduct(wire::SensorProduct(frame)));};broker.setFrameTap(collect,collect,collect,collect);
        writeJson(protocol,{{"ok",true},{"pid",::getpid()}});PipeReader commands;commands.fd=STDIN_FILENO;
        std::set<uint32_t> previousActive;
        for(;;){json request;try{request=commands.line(-1);}catch(const std::exception&){break;}sequence=request.at("sequence").get<uint64_t>();const auto op=request.at("operation").get<std::string>();
            const auto decode=Clock::now();
            const auto snapshot=view.update(request.at("descriptor"));
            if(op=="prepare"){
                const auto decodeMs=ms(decode);
                for(const auto& [key,prepare]:participants)prepare(snapshot);
                const auto build=runtime.latestTopologyBuild();
                const auto& gpu=build.gpu;
                const json stages={{"decode_ms",decodeMs},{"sensor_data_ms",build.dataMs},{"sensor_build_ms",build.totalMs},
                    {"gpu_resources_ms",gpu.resourcesMs},{"gpu_acceleration_submit_ms",gpu.accelerationSubmitMs},
                    {"gpu_graphs_ms",gpu.graphsMs},{"acceleration_built",gpu.resources.accelerationBuilt},
                    {"acceleration_reused",gpu.resources.accelerationReused},
                    {"triangles_built",gpu.resources.accelerationTrianglesBuilt}};
                writeJson(protocol,{{"ok",true},{"sequence",sequence},{"stages",stages}});
                continue;
            }
            if(op!="advance")throw std::runtime_error("unknown GPU task operation");
            if(snapshot->tick!=history.back()->tick+1||snapshot->fixedStep!=history.back()->fixedStep)throw std::runtime_error("GPU truth history gap");history.push_back(snapshot);while(history.size()>2&&(history.size()>512||history[1]->timeSeconds()<snapshot->timeSeconds()-2.))history.erase(history.begin());
            auto active=request.at("enabled").get<std::set<uint32_t>>();
            if (active != previousActive) {
                for (const auto id : previousActive) if (!active.count(id)) broker.unsubscribe(id);
                for (const auto id : active) if (!previousActive.count(id)) broker.subscribe(id);
                previousActive = std::move(active);
            }
            payloads.clear();runtime.advanceMeasurements();json sizes=json::array();for(const auto& bytes:payloads)sizes.push_back(bytes.size());
            const auto stats=runtime.statistics();const auto& gpu=stats.gpu;
            const json scheduler={{"batching",gpu.batching},{"graph_submissions",gpu.graphSubmissions},{"readback_batches",gpu.readbackBatches},{"measurements",gpu.measurements},{"stationary_cpis",gpu.stationaryCpis},{"dynamic_cpis",gpu.dynamicCpis},{"multi_equipment_batches",gpu.multiEquipmentBatches},{"max_batch_size",gpu.maxBatchSize}};
            writeJson(protocol,{{"ok",true},{"sequence",sequence},{"payload_sizes",sizes},{"sensor_ms",stats.sensorMs},{"rejected_windows",stats.rejectedWindows},{"scheduler",scheduler}});for(const auto& bytes:payloads)writeAll(protocol,bytes.data(),bytes.size());
        }
        broker.setFrameTap(nullptr,nullptr,nullptr,nullptr);::close(protocol);return 0;
    }catch(const std::exception& e){try{writeJson(protocol,{{"ok",false},{"sequence",sequence},{"error",e.what()}});}catch(...){}spdlog::error("GPU task process: {}",e.what());::close(protocol);return 2;}
}
}
