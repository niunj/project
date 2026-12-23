#include <vsgraysim/engine/VideoEncoder.h>
#include <nvEncodeAPI.h>
#include <cuda.h>
#include <dlfcn.h>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

namespace vsgraysim::engine {
namespace {
void check(int code,const char* operation) {
    if(code) throw std::runtime_error(std::string(operation)+" failed ("+std::to_string(code)+")");
}
struct ContextScope {
    explicit ContextScope(CUcontext context){check(cuCtxPushCurrent(context),"cuCtxPushCurrent");}
    ~ContextScope(){CUcontext ignored;cuCtxPopCurrent(&ignored);}
};
struct ExternalInput {
    CUexternalMemory memory{};
    CUexternalSemaphore ready{},returned{};
    CUdeviceptr pixels{};
    CUstream stream{};
    CUevent acquired{};
    NV_ENC_REGISTERED_PTR registered{};
};
struct Encoder final : IVideoEncoder, private ExternalInput {
    void* library=nullptr;
    NV_ENCODE_API_FUNCTION_LIST api{};
    CUdevice device{};
    CUcontext context{};
    void* session=nullptr;
    NV_ENC_INPUT_PTR input{};
    NV_ENC_OUTPUT_PTR output{};
    unsigned width{},height{};
    uint64_t sequence=0;
    ExternalInput spare;
    unsigned selected=0;
    void selectExternal(unsigned slot) override {
        if(slot>1)throw std::out_of_range("invalid NVENC input slot");
        if(selected==slot)return;
        std::swap(static_cast<ExternalInput&>(*this),spare);
        selected=slot;
    }

    void releaseExternal() noexcept {
        if(stream)cuStreamSynchronize(stream);
        if(registered)api.nvEncUnregisterResource(session,registered);
        if(pixels)cuMemFree(pixels);
        if(memory)cuDestroyExternalMemory(memory);
        if(ready)cuDestroyExternalSemaphore(ready);
        if(returned)cuDestroyExternalSemaphore(returned);
        if(acquired)cuEventDestroy(acquired);
        acquired=nullptr;
        if(stream)cuStreamDestroy(stream);
        registered=nullptr;pixels=0;memory=nullptr;ready=nullptr;returned=nullptr;stream=nullptr;
    }

    void bindExternal(std::array<int,3>& fds,uint64_t allocationBytes) override {
        ContextScope scope(context);
        releaseExternal();
        const auto pitch=width*4;
        const auto bytes=uint64_t(pitch)*height;
        if(allocationBytes<bytes)throw std::invalid_argument("truncated external RGBA surface");
        CUDA_EXTERNAL_MEMORY_HANDLE_DESC desc{};
        desc.type=CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD;
        desc.handle.fd=fds[0];
        desc.size=allocationBytes;
        desc.flags=CUDA_EXTERNAL_MEMORY_DEDICATED;
        check(cuImportExternalMemory(&memory,&desc),"import Vulkan memory");
        fds[0]=-1;
        CUDA_EXTERNAL_MEMORY_BUFFER_DESC mapping{};
        mapping.size=bytes;
        check(cuExternalMemoryGetMappedBuffer(&pixels,memory,&mapping),"map Vulkan RGBA");
        auto import=[&](int& fd,CUexternalSemaphore& semaphore) {
            CUDA_EXTERNAL_SEMAPHORE_HANDLE_DESC sem{};
            sem.type=CU_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD;
            sem.handle.fd=fd;
            check(cuImportExternalSemaphore(&semaphore,&sem),"import Vulkan semaphore");
            fd=-1;
        };
        import(fds[1],ready);
        import(fds[2],returned);
        check(cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING),"create video stream");
        check(cuEventCreate(&acquired,CU_EVENT_BLOCKING_SYNC|CU_EVENT_DISABLE_TIMING),"create NVENC readiness event");
        NV_ENC_REGISTER_RESOURCE resource{};
        resource.version=NV_ENC_REGISTER_RESOURCE_VER;
        resource.resourceType=NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR;
        resource.resourceToRegister=reinterpret_cast<void*>(pixels);
        resource.width=width;resource.height=height;resource.pitch=pitch;
        resource.bufferFormat=NV_ENC_BUFFER_FORMAT_ABGR;
        resource.bufferUsage=NV_ENC_INPUT_IMAGE;
        check(api.nvEncRegisterResource(session,&resource),"register Vulkan buffer with NVENC");
        registered=resource.registeredResource;
    }

    void acquireExternal() override {
        if(!registered)throw std::logic_error("external surface not bound");
        ContextScope scope(context);
        CUDA_EXTERNAL_SEMAPHORE_WAIT_PARAMS wait{};
        check(cuWaitExternalSemaphoresAsync(&ready,&wait,1,stream),"wait for Vulkan");
        check(cuEventRecord(acquired,stream),"record NVENC readiness");
        check(cuEventSynchronize(acquired),"acquire NVENC input");
    }

    std::vector<uint8_t> encodeExternal() override {
        ContextScope scope(context);
        NV_ENC_MAP_INPUT_RESOURCE map{};
        map.version=NV_ENC_MAP_INPUT_RESOURCE_VER;
        map.registeredResource=registered;
        check(api.nvEncMapInputResource(session,&map),"map NVENC external input");
        std::vector<uint8_t> result;
        try {result=encode(map.mappedResource,width*4,map.mappedBufferFmt);}
        catch(...){api.nvEncUnmapInputResource(session,map.mappedResource);throw;}
        check(api.nvEncUnmapInputResource(session,map.mappedResource),"unmap NVENC input");
        CUDA_EXTERNAL_SEMAPHORE_SIGNAL_PARAMS signal{};
        check(cuSignalExternalSemaphoresAsync(&returned,&signal,1,stream),"signal Vulkan reuse");
        return result;
    }
    void confirmReturn() override {
        ContextScope scope(context);
        // ACK only after the return signal completed. No graphics queue can
        // become stuck waiting for a process killed halfway through encoding.
        check(cuStreamSynchronize(stream),"release NVENC input");
    }

    ~Encoder() override {
        if(session) {
            const bool pushed=cuCtxPushCurrent(context)==CUDA_SUCCESS;
            releaseExternal();
            selectExternal(selected^1u);
            releaseExternal();
            if(output)api.nvEncDestroyBitstreamBuffer(session,output);
            if(input)api.nvEncDestroyInputBuffer(session,input);
            api.nvEncDestroyEncoder(session);
            if(pushed){CUcontext ignored;cuCtxPopCurrent(&ignored);}
        }
        if(context)cuDevicePrimaryCtxRelease(device);
        if(library)dlclose(library);
    }
    void init(foundation::DeviceId adapter,unsigned w,unsigned h){
        if(!w||!h||w%2||h%2||w>4096||h>4096)throw std::invalid_argument("invalid AVC extent");
        width=w;height=h;
        library=dlopen("libnvidia-encode.so.1",RTLD_NOW|RTLD_LOCAL);
        if(!library)throw std::runtime_error("NVENC driver unavailable");
        auto create=reinterpret_cast<decltype(&NvEncodeAPICreateInstance)>(dlsym(library,"NvEncodeAPICreateInstance"));
        if(!create)throw std::runtime_error("NVENC API unavailable");
        api.version=NV_ENCODE_API_FUNCTION_LIST_VER;
        check(create(&api),"NvEncodeAPICreateInstance");
        check(cuInit(0),"cuInit");
        if(!adapter.valid())throw std::runtime_error("missing Vulkan adapter UUID");
        int count=0;
        check(cuDeviceGetCount(&count),"cuDeviceGetCount");
        bool found=false;
        for(int i=0;i<count;++i) {
            CUuuid uuid{};
            if(cuDeviceGet(&device,i)!=CUDA_SUCCESS||cuDeviceGetUuid(&uuid,device)!=CUDA_SUCCESS)continue;
            static_assert(sizeof(uuid.bytes)==sizeof(adapter.uuid));
            if(!std::memcmp(uuid.bytes,adapter.uuid.data(),sizeof(uuid.bytes))) {found=true;break;}
        }
        if(!found)throw std::runtime_error("Vulkan adapter unavailable to CUDA");
        check(cuDevicePrimaryCtxRetain(&context,device),"cuDevicePrimaryCtxRetain");
        ContextScope scope(context);
        NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS open{};
        open.version=NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
        open.deviceType=NV_ENC_DEVICE_TYPE_CUDA;
        open.device=context;
        open.apiVersion=NVENCAPI_VERSION;
        check(api.nvEncOpenEncodeSessionEx(&open,&session),"nvEncOpenEncodeSessionEx");
        NV_ENC_INITIALIZE_PARAMS init{};
        init.version=NV_ENC_INITIALIZE_PARAMS_VER;
        init.encodeGUID=NV_ENC_CODEC_H264_GUID;
        init.presetGUID=NV_ENC_PRESET_P1_GUID;
        init.tuningInfo=NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
        init.encodeWidth=init.darWidth=w;
        init.encodeHeight=init.darHeight=h;
        init.frameRateNum=30;init.frameRateDen=1;init.enablePTD=1;
        NV_ENC_PRESET_CONFIG preset{};
        preset.version=NV_ENC_PRESET_CONFIG_VER;
        preset.presetCfg.version=NV_ENC_CONFIG_VER;
        check(api.nvEncGetEncodePresetConfigEx(session,init.encodeGUID,init.presetGUID,init.tuningInfo,&preset),"NVENC preset");
        auto& cfg=preset.presetCfg;
        cfg.profileGUID=NV_ENC_H264_PROFILE_HIGH_GUID;
        cfg.gopLength=1;cfg.frameIntervalP=1;
        cfg.rcParams.rateControlMode=NV_ENC_PARAMS_RC_CONSTQP;
        cfg.rcParams.constQP={24,24,24};
        cfg.rcParams.enableLookahead=0;
        cfg.rcParams.zeroReorderDelay=1;
        auto& avc=cfg.encodeCodecConfig.h264Config;
        avc.idrPeriod=1;avc.repeatSPSPPS=1;
        // Independently decodable slices let software decoders distribute
        // the IDR over multiple workers without buffering following frames.
        if(w>=960&&h>=540){avc.sliceMode=3;avc.sliceModeData=4;}
        avc.level=NV_ENC_LEVEL_H264_42;
        init.encodeConfig=&cfg;
        check(api.nvEncInitializeEncoder(session,&init),"nvEncInitializeEncoder");
        NV_ENC_CREATE_BITSTREAM_BUFFER out{};
        out.version=NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
        check(api.nvEncCreateBitstreamBuffer(session,&out),"NVENC bitstream");
        output=out.bitstreamBuffer;
    }

    std::vector<uint8_t> encodeRgba(std::span<const uint8_t> pixels,size_t stride) override {
        if(stride<width*4u||pixels.size()/stride<height)throw std::invalid_argument("invalid RGBA stride");
        ContextScope scope(context);
        if(!input){
            NV_ENC_CREATE_INPUT_BUFFER in{};
            in.version=NV_ENC_CREATE_INPUT_BUFFER_VER;in.width=width;in.height=height;
            in.bufferFmt=NV_ENC_BUFFER_FORMAT_ABGR;
            check(api.nvEncCreateInputBuffer(session,&in),"NVENC input");
            input=in.inputBuffer;
        }
        NV_ENC_LOCK_INPUT_BUFFER in{};
        in.version=NV_ENC_LOCK_INPUT_BUFFER_VER;in.inputBuffer=input;
        check(api.nvEncLockInputBuffer(session,&in),"NVENC lock input");
        for(unsigned y=0;y<height;++y)
            std::memcpy(static_cast<uint8_t*>(in.bufferDataPtr)+y*in.pitch,pixels.data()+y*stride,width*4u);
        check(api.nvEncUnlockInputBuffer(session,input),"NVENC unlock input");
        return encode(input,in.pitch,NV_ENC_BUFFER_FORMAT_ABGR);
    }
    std::vector<uint8_t> encode(NV_ENC_INPUT_PTR surface,unsigned pitch,NV_ENC_BUFFER_FORMAT format){
        NV_ENC_PIC_PARAMS pic{};
        pic.version=NV_ENC_PIC_PARAMS_VER;
        pic.inputBuffer=surface;pic.outputBitstream=output;
        pic.bufferFmt=format;
        pic.pictureStruct=NV_ENC_PIC_STRUCT_FRAME;
        pic.inputWidth=width;pic.inputHeight=height;pic.inputPitch=pitch;
        pic.inputTimeStamp=++sequence;
        pic.encodePicFlags=NV_ENC_PIC_FLAG_FORCEIDR|NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;
        check(api.nvEncEncodePicture(session,&pic),"nvEncEncodePicture");
        NV_ENC_LOCK_BITSTREAM lock{};
        lock.version=NV_ENC_LOCK_BITSTREAM_VER;lock.outputBitstream=output;
        check(api.nvEncLockBitstream(session,&lock),"NVENC lock output");
        struct Unlock {
            Encoder& e;
            ~Unlock(){e.api.nvEncUnlockBitstream(e.session,e.output);}
        } unlock{*this};
        auto* start=static_cast<uint8_t*>(lock.bitstreamBufferPtr);
        return {start,start+lock.bitstreamSizeInBytes};
    }
};
}
std::unique_ptr<IVideoEncoder> createNvencAvc(foundation::DeviceId adapter,unsigned width,unsigned height){
    auto encoder=std::make_unique<Encoder>();
    encoder->init(adapter,width,height);
    return encoder;
}
}
