#include "CloudLightField.h"
#include "EarthShader.h"
#include <cstdlib>
namespace rockyenv {
namespace {
constexpr int fullSide=24,previewSide=6,refineBudget=8;
struct FieldInit : vsg::Inherit<vsg::Command,FieldInit> {
    vsg::ref_ptr<vsg::PipelineBarrier> barrier;mutable bool done=false;
    void record(vsg::CommandBuffer& c)const override{if(!done){done=true;barrier->record(c);}}
};
struct FieldRecorded : vsg::Inherit<vsg::Command,FieldRecorded> {
    std::shared_ptr<std::atomic<uint64_t>> count;
    void record(vsg::CommandBuffer&)const override{count->fetch_add(1);}
};

bool lightGeometryChanged(const vsg::vec4Array& current,const std::vector<vsg::vec4>& previous,int count) {
    if(!std::equal(previous.begin()+12,previous.begin()+16,current.data()+12))return true;
    for(int i=0;i<count;++i) {
        const auto at=16+3*i;
        const auto dc=current[at]-previous[at];
        const auto dr=current[at+1]-previous[at+1];
        const auto ds=current[at+2]-previous[at+2];
        // Sub-cell wind motion can use the existing object-local light field.
        if(vsg::length(vsg::vec3(dc.xyz))>18.f||std::abs(dc.w)>.005f||
           vsg::length(vsg::vec3(dr.xyz))>18.f||std::abs(ds.x)>.01f||std::abs(ds.y)>.01f||
           ds.z!=0.f||ds.w!=0.f)return true;
    }
    return false;
}
}
CloudLightField::CloudLightField(vsg::Device* device,vsg::ref_ptr<vsg::vec4Array> source,
    vsg::ref_ptr<vsg::vec4Array> weather,CloudLightCache& bulk):source_(source) {
    state=vsg::vec4Array::create(39,vsg::vec4{});state->properties.dataVariance=vsg::DYNAMIC_DATA;
    commands=vsg::Switch::create();
    auto sampler=vsg::Sampler::create();sampler->maxLod=0;
    sampler->addressModeU=sampler->addressModeV=sampler->addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    const auto* option=std::getenv("VSGRAYSIM_CLOUD_LIGHT_FIELD");
    if(!device||(*bulk.state)[0].x<=0||(option&&std::string(option)=="0")) {
        auto zero=vsg::vec4Array3D::create(1,1,1,vsg::vec4{});zero->properties.format=VK_FORMAT_R32G32B32A32_SFLOAT;
        image=vsg::ImageInfo::create(sampler,zero);return;
    }
    constexpr int tile=fullSide+2,axis=6;
    (*state)[1]=vsg::vec4(fullSide,tile,axis,0);
    auto texture=vsg::Image::create();texture->imageType=VK_IMAGE_TYPE_3D;texture->format=VK_FORMAT_R16G16B16A16_SFLOAT;
    texture->extent={tile*axis,tile*axis,tile*4};texture->mipLevels=texture->arrayLayers=1;
    texture->samples=VK_SAMPLE_COUNT_1_BIT;texture->tiling=VK_IMAGE_TILING_OPTIMAL;
    texture->usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto view=vsg::createImageView(device,texture,VK_IMAGE_ASPECT_COLOR_BIT);
    image=vsg::ImageInfo::create(sampler,view,VK_IMAGE_LAYOUT_GENERAL);
    auto dsl=vsg::DescriptorSetLayout::create(vsg::DescriptorSetLayoutBindings{
        {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {6,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {11,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {12,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {13,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {14,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {15,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}});
    auto layout=vsg::PipelineLayout::create(vsg::DescriptorSetLayouts{dsl},vsg::PushConstantRanges{});
    auto store=vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>{},view,VK_IMAGE_LAYOUT_GENERAL);
    auto descriptors=vsg::DescriptorSet::create(dsl,vsg::Descriptors{
        vsg::DescriptorBuffer::create(weather,0),vsg::DescriptorBuffer::create(source_,6),
        vsg::DescriptorImage::create(bulk.image,11),vsg::DescriptorBuffer::create(bulk.state,12),
        vsg::DescriptorBuffer::create(vsg::BufferInfoList{bulk.bakedKeyBuffer},13,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorImage::create(store,14,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),vsg::DescriptorBuffer::create(state,15)});
    auto init=FieldInit::create();init->barrier=vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0);
    init->barrier->imageMemoryBarriers.push_back(vsg::ImageMemoryBarrier::create(0,VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,
        VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,texture,VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}));
    commands->addChild(true,init);
    auto work=vsg::Commands::create();work->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,vsg::MemoryBarrier::create(VK_ACCESS_SHADER_READ_BIT,VK_ACCESS_SHADER_WRITE_BIT)));
    work->addChild(vsg::BindComputePipeline::create(vsg::ComputePipeline::create(layout,vsgraysim::earth::earthShader("cloud_light_field.comp"))));
    work->addChild(vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,descriptors));
    dispatch_=vsg::Dispatch::create();
    work->addChild(dispatch_);
    work->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,
        vsg::MemoryBarrier::create(VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT)));
    auto mark=FieldRecorded::create();mark->count=recorded_;work->addChild(mark);
    work_=vsg::Switch::create();work_->addChild(false,work);commands->addChild(true,work_);
}
void CloudLightField::update(const VoxelWeatherFrame& f,bool refine) {
    const auto record=recorded_->load();
    if(record!=lastRecord_) {
        if(pendingEpoch_==epoch_)for(int index:submittedBatch_)resolution_[index]=submittedSide_;
        lastRecord_=record;
    }
    submittedBatch_.clear();
    const bool active=work_&&f.cloudObjects&&f.clouds&&f.cover>0;
    (*state)[1].w=active?1.f:0.f;
    if(!active){if(work_)work_->setAllChildren(false);state->dirty();return;}
    const size_t size=std::min(size_t(448),source_->size());
    const int count=std::clamp(int((*source_)[12].w),0,144);
    const bool reference=std::getenv("VSGRAYSIM_REFERENCE_WEATHER_TRANSITION")!=nullptr;
    const bool cold=!initialized_||std::abs(f.cover-frame_.cover)>.22f||
        std::abs(f.overcastAmount-frame_.overcastAmount)>.35f||std::abs(f.opticalDepth-frame_.opticalDepth)>4.f;
    const bool changed=!initialized_||previous_.size()!=size||
        (reference?(!std::equal(previous_.begin(),previous_.end(),source_->begin())||
            f.sun!=frame_.sun||f.moon!=frame_.moon||f.moonPhase!=frame_.moonPhase||f.opticalDepth!=frame_.opticalDepth):
            (lightGeometryChanged(*source_,previous_,count)||vsg::length(f.sun-frame_.sun)>.001f||
             vsg::length(f.moon-frame_.moon)>.001f||std::abs(f.moonPhase-frame_.moonPhase)>.003f||
             std::abs(f.opticalDepth-frame_.opticalDepth)>.20f));
    if(changed){
        ++epoch_;(*state)[0]=vsg::vec4(float(epoch_&65535),float((epoch_>>16)&65535),float((epoch_>>32)&65535),0.f);
        resolution_.fill(0);
        previous_.assign(source_->data(),source_->data()+size);frame_=f;initialized_=true;
    }
    submittedSide_=!reference&&count>refineBudget?previewSide:fullSide;
    for(int index=0;index<count;++index)
        if(resolution_[index]==0)submittedBatch_.push_back(index);
    // Keep the preview usable while filling a bounded set of full-size tiles.
    if(submittedBatch_.empty()&&refine) {
        submittedSide_=fullSide;
        for(int index=0;index<count&&submittedBatch_.size()<refineBudget;++index)
            if(resolution_[index]<fullSide)submittedBatch_.push_back(index);
    }
    const int jobs=int(submittedBatch_.size());
    const auto resolved=std::count(resolution_.begin(),resolution_.begin()+count,fullSide);
    const float coarse=reference||count<=refineBudget?0.f:float(count-resolved)/float(count);
    (*state)[2]=vsg::vec4(float(jobs),float(submittedSide_),jobs&&cold&&submittedSide_!=fullSide?1.f:0.f,coarse);
    for(int i=0;i<jobs;++i)(*state)[3+i/4][i%4]=float(submittedBatch_[i]);
    if(jobs) {
        const auto tile=uint32_t(submittedSide_+2);
        dispatch_->groupCountX=(tile+7)/8;
        dispatch_->groupCountY=(tile+7)/8;
        dispatch_->groupCountZ=(tile*jobs+3)/4;
        pendingEpoch_=epoch_;
    }
    work_->setAllChildren(jobs!=0);
    state->dirty();
}
}
