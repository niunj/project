// Included beside Capture so this adapter uses the same native rendering and
// encoding paths as the standalone worker. The parent's socket owns lifetime.
class ParentWatch {
    QSocketNotifier end{STDIN_FILENO,QSocketNotifier::Read};
    QTimer beat;
public:
    ParentWatch(QApplication& app,process::Mailbox& status) {
        QObject::connect(&end,&QSocketNotifier::activated,&app,&QCoreApplication::quit);
        QObject::connect(&beat,&QTimer::timeout,&app,[&status]{
            const uint64_t one=1;
            while(::write(status.notification(),&one,sizeof(one))<0&&errno==EINTR){}
        });
        beat.start(2000);
    }
};

int runEncoder(QApplication& app) {
    using namespace engine::stream;
    process::Mailbox output(3,4,maxPayload+maxMetadata),input(5,6,rawCapacity);
    process::Mailbox::Record record;
    ParentWatch watch(app,output);
    QSocketNotifier frames(input.notification(),QSocketNotifier::Read);
    FrameCodec codec;
    constexpr int videoFd=7;
    QSocketNotifier surfaces(videoFd,QSocketNotifier::Read);
    std::array<std::string,2> bindings;
    std::string armed;
    std::vector<uint8_t> bytes;
    double encodeMs=0;
    QObject::connect(&surfaces,&QSocketNotifier::activated,&app,[&] {
        SurfacePacket packet;
        std::string token;
        bool ok=false;
        try {
            if(!packet.receive(videoFd))return;
            auto stamp=Json::parse(packet.metadata);
            const auto epoch=stamp.at("epoch").get<std::string>();
            if(stamp.value("arm",false)){
                const auto index=stamp.value("surface_slot",0u);
                auto& binding=bindings.at(index);
                if(!armed.empty())throw std::logic_error("missing video completion");
                if(packet.handles[0]>=0){
                    foundation::DeviceId adapter;
                    stamp.at("adapter").get_to(adapter.uuid);
                    if(!codec.encoder_)codec.encoder_=engine::createNvencAvc(adapter,groupWidth,groupHeight);
                    codec.encoder_->selectExternal(index);
                    codec.encoder_->bindExternal(packet.handles,stamp.at("external_bytes").get<uint64_t>());
                    binding=epoch;
                }
                // A restarting worker can receive a trailing packet for the
                // old epoch. Only a descriptor-bearing setup can rebind it.
                if(binding==epoch&&codec.encoder_){
                    codec.encoder_->selectExternal(index);
                    // Start encoding as
                    // soon as Vulkan signals, independently of CPU retirement
                    // and the next camera's scene preparation.
                    codec.encoder_->acquireExternal();
                    QElapsedTimer clock;
                    clock.start();
                    bytes=codec.encoder_->encodeExternal();
                    encodeMs=clock.nsecsElapsed()/1e6;
                    armed=epoch+"/"+stamp.at("sequence").get<std::string>();
                }
                return;
            }
            token=epoch+"/"+stamp.at("sequence").get<std::string>();
            if(armed!=token||!codec.encoder_){
                const auto nack="-"+token;
                ::send(videoFd,nack.data(),nack.size(),MSG_DONTWAIT|MSG_NOSIGNAL);
                return;
            }
            armed.clear();
            stamp["encode_ms"]=encodeMs;
            stamp["codec"]="h264";
            stamp.erase("adapter");
            stamp.erase("video");
            const auto header=stamp.dump();
            if(!validRecord(header.size(),bytes.size()))throw std::length_error("encoded frame too large");
            output.publish(header,{reinterpret_cast<const char*>(bytes.data()),bytes.size()});
            codec.encoder_->confirmReturn();
            ok=true;
        }catch(const std::exception& error){
            std::cerr<<"External encoder: "<<error.what()<<'\n';
            codec.encoder_.reset();
            bindings={};
            armed.clear();
            if(token.empty())return;
        }
        const auto reply=(ok?"+":"-")+token;
        while(::send(videoFd,reply.data(),reply.size(),MSG_DONTWAIT|MSG_NOSIGNAL)<0&&errno==EINTR){}
    });

    QTimer retry;
    retry.setSingleShot(true);
    auto consume=[&] {
        try {
            input.acknowledge();
            if(!input.read(record))return;
            if(record.payload.size()!=rgbaBytes)throw std::runtime_error("invalid GPU output size");
            auto stamp=Json::parse(record.header);
            foundation::DeviceId adapter;
            stamp.at("adapter").get_to(adapter.uuid);
            const QImage frame(reinterpret_cast<const uchar*>(record.payload.data()),
                               groupWidth,groupHeight,groupWidth*4,QImage::Format_RGBA8888);
            QElapsedTimer clock;
            clock.start();
            const auto bytes=codec.encode(frame,stamp.at("video").get<bool>(),adapter,stamp.value("rtc_only",false));
            stamp["encode_ms"]=clock.nsecsElapsed()/1e6;
            stamp["codec"]=codec.avc?"h264":"jpeg";
            stamp.erase("adapter");
            stamp.erase("video");
            const auto header=stamp.dump();
            if(!validRecord(header.size(),bytes.size()))throw std::length_error("encoded frame too large");
            output.publish(header,{bytes.constData(),size_t(bytes.size())});
        } catch(const std::exception& e){
            std::cerr<<"viewport encoder: "<<e.what()<<'\n';
            app.exit(2);
        }
    };
    QObject::connect(&frames,&QSocketNotifier::activated,&app,consume);
    QObject::connect(&retry,&QTimer::timeout,&app,consume);
    retry.start(1);
    return app.exec();
}

int runGpuOwner(QApplication& app) {
    using namespace engine::stream;
    process::Mailbox status(3,4,1024);
    ParentWatch watch(app,status);
    // Keep the wake target alive until the renderer joins its fence worker.
    QTimer schedule;
    SceneOwner scene;
    scene.queue.setWakeup([&schedule]{
        QMetaObject::invokeMethod(&schedule,[&schedule]{schedule.start(0);},Qt::QueuedConnection);
    });
    struct Slot {
        process::Mailbox input,output;
        process::Mailbox::Record latest;
        QSocketNotifier ready,returned;
        Json request;
        std::unique_ptr<Capture> capture;
        Slot(int fd,int ack):input(fd,fd+1,maxViewRequest),output(fd+2,fd+3,rawCapacity),
            ready(input.notification(),QSocketNotifier::Read),returned(ack,QSocketNotifier::Read){
            returned.setEnabled(false);
        }
    };
    std::array<std::unique_ptr<Slot>,groupSlots> channels;
    ViewScheduler scheduler;
    schedule.setSingleShot(true);
    schedule.setTimerType(Qt::PreciseTimer);
    for(unsigned i=0;i<groupSlots;++i){
        auto& slot=channels[i];
        slot=std::make_unique<Slot>(5+4*i,5+4*groupSlots+i);
        QObject::connect(&slot->returned,&QSocketNotifier::activated,&app,[&,i] {
            // One-shot notification. Capture consumes and validates the ACK
            // on its next turn, including late replies from a previous lease.
            channels[i]->returned.setEnabled(false);
            if(schedule.remainingTime()!=0)schedule.start(0);
        });
        QObject::connect(&slot->ready,&QSocketNotifier::activated,&app,[&,i] {
            channels[i]->input.acknowledge();
            if(schedule.remainingTime()!=0)schedule.start(0);
        });
    }
    QObject::connect(&schedule,&QTimer::timeout,&app,[&] {
        try {
            scene.queue.retireReady();
            unsigned active=0;
            auto refresh=[&](unsigned candidates) {
              for(unsigned i=0;i<groupSlots;++i){
                if(!(candidates&(1u<<i)))continue;
                active&=~(1u<<i);
                auto& slot=*channels[i];
                if(slot.input.read(slot.latest)){
                    slot.returned.setEnabled(false);
                    if(slot.latest.header=="close"){
                        if(slot.capture)scene.queue.release(i);
                        slot.capture.reset();
                        slot.request=nullptr;
                        scheduler.close(i);
                        continue;
                    }
                    if(slot.latest.header!="view-v1")throw std::runtime_error("invalid GPU request");
                    slot.request=Json::parse(slot.latest.payload);
                    if(!slot.capture)slot.capture=std::make_unique<Capture>(QString{},&slot.output,&scene,i);
                    if(!slot.capture->matchesCamera(slot.request))scheduler.request(i);
                }
                if(slot.capture&&!slot.request.value("parked",false))active|=1u<<i;
              }
            };
            refresh((1u<<groupSlots)-1);
            // Prepare a second camera while the first GPU slot runs. Each
            // camera enters the FIFO at most once before delivery. Never wait
            // for more work to fill the second slot.
            scene.sampled=false;
            scene.active=std::popcount(active);
            // Do not mutate a Capture or its pick history while its delivery
            // closure is pending. Preserve the latest input for its next turn.
            unsigned busy=0;
            for(unsigned i=0;i<groupSlots;++i)if(scene.queue.busy(i))busy|=1u<<i;
            const auto decision=scheduler.begin(active,busy,scene.queue.empty(),[&](unsigned first,unsigned second){
                const auto& a=channels[first]->request;
                const auto& b=channels[second]->request;
                return a.at("camera")==b.at("camera")&&a.at("topic")==b.at("topic")&&
                    a.value("shared_earth",false)==b.value("shared_earth",false)&&
                    a.value("video",false)==b.value("video",false);
            });
            active=decision.available;
            scene.matching=decision.pair;
            if(decision.deferMs){schedule.start(int(decision.deferMs));return;}
            while(scheduler.eligible(active)&&!scene.queue.full()){
                const auto i=unsigned(scheduler.next(scheduler.eligible(active)));
                auto& slot=*channels[i];
                slot.capture->update(slot.request,[&]{
                    // Peek without advancing slot.latest. The normal refresh
                    // path owns parsing, session replacement and closing.
                    process::Mailbox::Record fresh;
                    fresh.sequence=slot.latest.sequence;
                    if(!slot.input.read(fresh))return false;
                    schedule.start(0);
                    return true;
                });
                slot.returned.setEnabled(slot.capture->awaitingReturn());
                if(scene.queue.busy(i))scheduler.submitted(i);

                active&=~(1u<<i);
                // Another client may have published while preparing the first
                // camera. Consume its latest pose before blocking on the fence.
                if(active&&!scene.queue.full()&&!scene.matching)refresh(active);
            }
            scene.queue.flush();
            // A fresh camera or a completed fence wakes immediately. Keep
            // polling live worlds and refinements only when there is capacity.
            if(!scene.queue.full()&&scene.active&&!schedule.isActive()) schedule.start(8);
        } catch(const std::exception& e){
            std::cerr<<"GPU owner: "<<e.what()<<'\n';
            app.exit(2);
        }
    });
    schedule.start(0);
    return app.exec();
}
