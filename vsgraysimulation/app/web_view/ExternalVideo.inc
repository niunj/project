// One GPU submission per camera, plus at most one previous frame still owned
// by NVENC. Never queue a Vulkan wait on an unacknowledged return semaphore.
struct ExternalVideo {
    struct Slot {
        std::shared_ptr<render::ExternalDisplayBuffer> surface;
        std::string outstanding;
        QElapsedTimer sent;
        bool imported=false,queued=false;
    };
    std::array<Slot,2> slots_;
    unsigned current=0;
    bool disabled=false;
    bool pending()const{return !slots_[0].outstanding.empty()||!slots_[1].outstanding.empty();}
    const auto& surface()const{return slots_[current].surface;}

    void fallback(const char* reason){
        std::cerr<<"External video falling back to host: "<<reason<<'\n';
        slots_={};
        disabled=true;
    }
    bool available(int socket){
        char ack[160];
        for(;;){
            const auto n=::recv(socket,ack,sizeof(ack),MSG_DONTWAIT);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)break;
            for(auto& slot:slots_){
                if(slot.outstanding.empty()||std::string_view(ack+1,size_t(n-1))!=slot.outstanding)continue;
                if(ack[0]!='+'){fallback("encoder rejected external input");return true;}
                slot.imported=true;
                slot.outstanding.clear();
                break;
            }
        }
        for(const auto& slot:slots_)if(!slot.outstanding.empty()&&slot.sent.elapsed()>=3000){
            fallback("encoder acknowledgement timeout");
            return true;
        }
        if(!slots_[current].outstanding.empty())current^=1;
        return slots_[current].outstanding.empty();
    }
    void prepare(engine::OffscreenQueue& queue){
        if(disabled||surface()||std::getenv("VSGRAYSIM_HOST_VIDEO"))return;
        try {slots_[current].surface=queue.createExternalDisplay();}
        catch(const std::exception& error){fallback(error.what());}
    }
    // The owner writes ARM, metadata, ARM, metadata in socket order. A single
    // encoder session is sufficient even when ACKs trail the next submission.
    void submitted(int socket,const std::string& epoch,uint64_t sequence,foundation::DeviceId device){
        auto& slot=slots_[current];
        Json setup={{"arm",true},{"epoch",epoch},{"sequence",std::to_string(sequence)},{"surface_slot",current}};
        if(!slot.imported){
            setup["external_bytes"]=surface()->allocation();
            setup["adapter"]=device.uuid;
        }
        slot.queued=engine::stream::sendSurface(socket,setup.dump(),slot.imported?nullptr:&surface()->descriptors());
    }
    bool publish(int socket,Json& stamp){
        auto& slot=slots_[current];
        stamp["external_bytes"]=surface()->allocation();
        stamp["video_path"]="vulkan-fd";
        stamp["surface_slot"]=current;
        slot.outstanding=stamp.at("epoch").get<std::string>()+"/"+stamp.at("sequence").get<std::string>();
        if(!slot.queued||!engine::stream::sendSurface(socket,stamp.dump(),nullptr)){
            fallback("cannot send surface");
            return false;
        }
        slot.sent.start();
        return true;
    }
};
