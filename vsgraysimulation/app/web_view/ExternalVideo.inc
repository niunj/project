// One surface per view. A completion ACK gates reuse, so a dead encoder
// cannot leave a Vulkan submission waiting on an unsignalled semaphore.
struct ExternalVideo {
    std::shared_ptr<render::ExternalDisplayBuffer> surface;
    std::string outstanding;
    QElapsedTimer sent;
    bool disabled=false,imported=false,queued=false;

    void fallback(const char* reason){
        std::cerr<<"External video falling back to host: "<<reason<<'\n';
        surface.reset();
        disabled=true;
        outstanding.clear();
    }
    bool available(int socket){
        if(outstanding.empty())return true;
        char ack[160];
        for(;;){
            const auto n=::recv(socket,ack,sizeof(ack),MSG_DONTWAIT);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)break;
            if(std::string_view(ack+1,size_t(n-1))!=outstanding)continue;
            if(ack[0]!='+')fallback("encoder rejected external input");
            else {imported=true;outstanding.clear();}
            return true;
        }
        if(sent.elapsed()<3000)return false;
        fallback("encoder acknowledgement timeout");
        return true;
    }
    void prepare(engine::OffscreenQueue& queue){
        if(disabled||surface||std::getenv("VSGRAYSIM_HOST_VIDEO"))return;
        try {surface=queue.createExternalDisplay();}
        catch(const std::exception& error){fallback(error.what());}
    }
    // The Vulkan submission already exists. Arm the CUDA wait while the
    // graphics queue runs. Only the later completion carries frame metadata.
    void submitted(int socket,const std::string& epoch,uint64_t sequence,foundation::DeviceId device){
        Json setup={{"arm",true},{"epoch",epoch},{"sequence",std::to_string(sequence)}};
        if(!imported){
            setup["external_bytes"]=surface->allocation();
            setup["adapter"]=device.uuid;
        }
        queued=engine::stream::sendSurface(socket,setup.dump(),imported?nullptr:&surface->descriptors());
    }
    bool publish(int socket,Json& stamp){
        stamp["external_bytes"]=surface->allocation();
        stamp["video_path"]="vulkan-fd";
        outstanding=stamp.at("epoch").get<std::string>()+"/"+stamp.at("sequence").get<std::string>();
        if(!queued||!engine::stream::sendSurface(socket,stamp.dump(),nullptr)){
            fallback("cannot send surface");
            return false;
        }
        sent.start();
        return true;
    }
};
