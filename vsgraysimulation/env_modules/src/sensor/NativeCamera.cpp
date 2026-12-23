#include "NativeReceiver.h"
#include <algorithm>
#include <cmath>

namespace rockyenv::sensor::native {
namespace {
void writeVisibleCameraUniform(float* ubo, const SensorProfile& profile) {
    const auto& camera = *profile.visibleCamera;
    const auto& lens = camera.lens;
    const auto& readout = camera.readout;
    const auto& isp = camera.isp;
    const std::array<double,40> values{
        lens.principalOffsetPx[0], lens.principalOffsetPx[1], lens.edgePsfSigmaPx,
        VisibleCameraModel::focalLengthMm(profile.width, profile.detector.pixel_pitch_um, profile.fov_deg),
        lens.distortion[0], lens.distortion[1], lens.distortion[2], lens.distortion[3],
        lens.focusDistanceM, double(lens.thinLensDefocus), 1.0/camera.exposureSamples, double(camera.monochrome),
        readout.analogGain, double(readout.blackLevelDn), readout.darkElectronsPerSecond, double(readout.fixedPatternSeed),
        readout.photoResponseStdDev, readout.darkOffsetStdDevElectrons, readout.defectivePixelFraction, isp.displayGain,
        readout.quantumEfficiency[0], readout.quantumEfficiency[1], readout.quantumEfficiency[2], isp.dualExposureRatio,
        isp.whiteBalance[0], isp.whiteBalance[1], isp.whiteBalance[2], isp.windowLow,
        isp.colorMatrix[0], isp.colorMatrix[1], isp.colorMatrix[2], isp.windowHigh,
        isp.colorMatrix[3], isp.colorMatrix[4], isp.colorMatrix[5], isp.logStrength,
        isp.colorMatrix[6], isp.colorMatrix[7], isp.colorMatrix[8], isp.gpuPercentileWindow?1.+isp.histogramContrast:0.,
    };
    std::copy(values.begin(), values.end(), ubo+56);
}
}
Camera::Camera(Trace& t,const GpuSensorSpec& spec,bool preview):trace(t),
    params(t.scene.context.host,400,true,true),env(t.scene.context.host,32,true,true),
    band(t.scene.context.host,4084*4,true,true),view(t.scene.context.host,112,true,true),
    radiance(t.scene.context.host,t.size),lut(t.scene.context.host,{512,1},VK_FORMAT_R32_SFLOAT),
    sky(t.scene.context.host,preview?VkExtent2D{256,128}:VkExtent2D{1,1},
        preview&&spec.profile.band.type==BandType::TV?VK_FORMAT_R32G32B32A32_SFLOAT:VK_FORMAT_R32_SFLOAT),focal(t.scene.context.host,t.size),
    raw(t.scene.context.host,t.size),output(t.scene.context.host,t.size) {
    auto& ctx=t.scene.context;
    auto& profile=spec.profile;
    BandRadianceLut response;
    if(!response.build(profile.band))throw std::invalid_argument("GPU band LUT failed");
    auto ubo=params.mapped<float>();
    auto data=band.mapped<float>();
    const bool camera = profile.visibleCamera.has_value();
    const bool gpuAgc=camera && profile.visibleCamera->isp.gpuPercentileWindow;
    const bool dual=camera && profile.visibleCamera->isp.dualExposureRatio>1.;

    if(camera && (!std::isfinite(profile.visibleCamera->isp.dualExposureRatio)||profile.visibleCamera->isp.dualExposureRatio<1||
        profile.visibleCamera->isp.dualExposureRatio>4096||!std::isfinite(profile.visibleCamera->isp.histogramContrast)||
        profile.visibleCamera->isp.histogramContrast<0||profile.visibleCamera->isp.histogramContrast>1||((gpuAgc||dual)&&!profile.visibleCamera->monochrome))) {
        throw std::invalid_argument("invalid camera percentile/HDR settings");
    }
    const bool integrate = camera && profile.visibleCamera->exposureSamples > 1;
    ubo[53] = float(profile.band.type == BandType::MWIR ? 2 : profile.band.type == BandType::LWIR ? 3 : 0);

    ubo[24] = response.tMin();
    ubo[25] = response.tMax();
    ubo[26] = float((profile.band.lambda_min + profile.band.lambda_max) * 0.5 * 1e6);
    ubo[27] = 300.0f;
    ubo[28] = float(profile.optics.f_number);
    ubo[29] = float(profile.optics.transmission);
    ubo[30] = float(profile.optics.psf_sigma_px);
    ubo[31] = float(profile.optics.vignetting);
    ubo[32] = float(profile.detector.qe);
    ubo[33] = float(profile.detector.integration_ms * 1e-3);
    ubo[34] = float(profile.detector.netd_mk * 1e-3);
    ubo[35] = float(profile.detector.well_ke);
    ubo[36] = float(profile.detector.read_noise_e);
    ubo[37] = float(profile.detector.pixel_pitch_um);
    ubo[38] = float(profile.detector.bits);
    ubo[39] = float(profile.electronics.agc_low_pct);
    ubo[40] = float(profile.electronics.agc_high_pct);
    ubo[41] = float(profile.electronics.gamma);
    ubo[42] = float(t.size.width);
    ubo[43] = float(t.size.height);
    if (camera) {
        writeVisibleCameraUniform(ubo, profile);
        const auto& lens = profile.visibleCamera->lens;
        ubo[96] = lens.emissivity * response.exitance(float(lens.temperatureK)) / M_PI;
        ubo[97] = lens.diffraction ? .4365 * ubo[26] * profile.optics.f_number / profile.detector.pixel_pitch_um : 0;
        ubo[98] = (response.exitance(301.f)-response.exitance(299.f)) / (2*M_PI) * ubo[34];
        ubo[99] = profile.band.type == BandType::TV ? 0.f : 1.f;
    }
    double responseSum=0;
    for(int i=0;i<6;++i) {
        const double wavelength=(profile.band.lambda_min+(i+.5)*(profile.band.lambda_max-profile.band.lambda_min)/6.)*1e6;
        data[3708+i]=float(irSpectralOn()?sensorResponse(profile.band.type,wavelength):1.);
        responseSum+=data[3708+i];
    }
    for(int i=0;i<6;++i)data[3708+i]*=float(6/std::max(responseSum,1e-12));
    data[1141]=float(profile.band.lambda_min*1e6);
    data[1142]=float(profile.band.lambda_max*1e6);
    data[0] = response.tMin();
    data[1] = response.tMax();
    data[2] = float((profile.band.lambda_min + profile.band.lambda_max) * 0.5 * 1e6);
    data[3] = float(int(profile.band.type));
    data[5]=.35f;
    setEnv(clearSkyEnv(profile.band,false));
    const float black=0;
    ctx.initializeImage(lut,response.table().data(),512*sizeof(float));
    if(preview)ctx.initializeImage(sky);
    else ctx.initializeImage(sky,&black,sizeof(float));
    for(Image* image:{&radiance,&focal,&raw,&output})ctx.initializeImage(*image);
    auto makeImage=[&](VkExtent2D extent) {
        auto image=std::make_unique<Image>(ctx.host,extent);
        ctx.initializeImage(*image);
        return image;
    };
    auto sampler=ctx.sampler;
    Inputs inputs{t.g[0]->bind(0),radiance.bind(1),env.bind(2,true),band.bind(3,true),
        lut.bind(4,sampler),t.scene.spectral->bind(5),t.eye.bind(6,true),t.g[1]->bind(7),
        t.g[2]->bind(8),sky.bind(9,sampler),t.g[3]->bind(10),t.scene.atlas->bind(11,sampler),t.scene.slots->bind(12)};
    if(auto& cloud=t.scene.cloud) {
        auto extra=cloud->bindings(ctx.host);
        inputs.insert(inputs.end(),extra.begin(),extra.end());
    }
    shade=std::make_unique<SensorDispatch>(ctx.host,kernel(t.scene.cloud?"cloud_band":"band_shade.comp"),inputs);
    const auto settings=params.bind(0,true);
    const auto lens=camera?"visible_camera_lens.frag":"sensor_optics.frag";
    Inputs lensInputs{settings,radiance.bind(1,sampler)};
    optics=std::make_unique<Fullscreen>(ctx,focal,lens,lensInputs,integrate);
    if(integrate)accumulate=std::make_unique<Fullscreen>(ctx,focal,lens,lensInputs,true,true);
    Inputs detectorInputs{settings,focal.bind(1,sampler),lut.bind(2,sampler),view.bind(0,true,1)};
    detector=std::make_unique<Fullscreen>(ctx,raw,camera?"visible_camera_detector.frag":"sensor_detector.frag",detectorInputs);
    if(dual) {
        exposure=makeImage(t.size);
        longDetector=std::make_unique<Fullscreen>(ctx,*exposure,"long_detector",detectorInputs);
    }
    auto& longRaw=dual?*exposure:raw;
    if(!camera||gpuAgc)bounds=makeImage({1,1});
    if(!camera)agc=std::make_unique<Fullscreen>(ctx,*bounds,"agc",Inputs{settings,raw.bind(1,sampler)});
    if(gpuAgc) {
        curve=makeImage({256,256});
        bins=std::make_unique<Buffer>(ctx.host,65536*4*4,false);
        Inputs binInputs{settings,raw.bind(1,sampler),bins->bind(2),bounds->bind(3),longRaw.bind(4,sampler),curve->bind(5)};
        for(unsigned i=0;i<3;++i)hist[i]=std::make_unique<SensorDispatch>(ctx.host,kernel("histogram"+std::to_string(i)),binInputs);
    }
    auto& window=bounds?*bounds:raw;
    isp=std::make_unique<Fullscreen>(ctx,output,camera?"visible_camera_isp.frag":"electronics",
        Inputs{settings,raw.bind(1,sampler),window.bind(2,sampler),longRaw.bind(3,sampler),(curve?*curve:window).bind(4,sampler)});
}
void Camera::setEnv(const EnvAnswer& env) {
    auto data=band.mapped<float>();
    auto environment=this->env.mapped<float>();
    auto ubo=params.mapped<float>();
    const bool day = env.is_day > 0.5;
    const double az = std::fmod(env.sun_az_deg + 360.0, 360.0);
    const double tDayH = day ? std::max(az - 90.0, 0.0) / 15.0 : 0.0;
    const double tNightH = day ? 0.0 : std::fmod(az + 90.0, 360.0) / 15.0;
    const double sunHeat = env.is_day * std::max(std::sin(env.sun_el_deg * M_PI / 180.0), 0.0)
                 * (1.0 - 0.8 * std::clamp(env.cloud_coverage, 0.0, 1.0));
    data[4] = 14.0f * float(std::clamp(sunHeat, 0.0, 1.0));
    data[84] = day ? float(1.0 - std::exp(-tDayH * 60.0 / 90.0)) : 0.0f;
    data[85] = day ? 0.0f : float(1.0 - std::exp(-tNightH * 60.0 / 180.0));
    data[86] = 4.0f;
    data[89] = float(env.cloud_coverage);
    data[92] = float(env.thermal_local_hour);
    std::copy(env.spectral_path.begin(),env.spectral_path.end(),data+3984);
    data[93] = float(env.thermal_air_delta_k);
    data[94] = float(env.thermal_wetness);
    data[95] = float(env.thermal_scene_seconds);
    data[87] = 6.0f;
    // Only world equipment publishes a medium. Scene preview owns these
    // uniforms independently and must retain its native cloud bindings.
    if(const auto& m=env.medium;m.enabled) {
        data[6]=m.base;data[7]=.8f;data[8]=m.top;data[9]=float(env.cloud_coverage);
        data[10]=m.density;data[11]=m.speed;data[12]=m.windX;data[13]=m.windZ;
        data[14]=data[95];data[88]=3;
        data[82]=m.pixelAngle;
        // NETD conversion uses the current surface reference in the
        // detector's band LUT, independent of the P4 histogram window.
        ubo[27]=std::clamp(293.15f+data[93],data[0]+1.f,data[1]-1.f);
        if(m.clouds.size()>64)throw std::invalid_argument("native sensor cloud capacity exceeded");
        std::copy_n(m.sceneToCloud.begin(),16,data+96);
        data[112]=float(m.clouds.size());data[115]=1;
        for(size_t i=0;i<m.clouds.size();++i)
            std::copy_n(m.clouds[i].begin(),16,data+116+16*i);
        for(unsigned i=0;i<m.harmonics.size();++i){
            const auto& h=m.harmonics[i];
            std::copy_n(h.begin(),4,data+16+i*4);
            std::copy_n(h.begin()+4,2,data+3716+i*4);
        }
        data[3718]=float(std::min<unsigned>(m.wakes,m.wakePackets.size()));
        for(unsigned i=0;i<data[3718];++i)
            std::copy_n(m.wakePackets[i].begin(),8,data+3792+8*i);
        data[3780]=float(std::min<unsigned>(m.waves,m.harmonics.size()));
        data[3781]=data[95];data[3782]=m.seaWind;data[3783]=m.ocean?1.f:0.f;
        data[3784]=m.airK;data[3785]=.0065f;data[3786]=float(.001*env.sigma_per_km);
        data[3787]=8000.f;data[3788]=1;data[3789]=.85f;
    }
    environment[0] = float(env.sigma_per_km);
    environment[1] = float(env.sky_radiance);
    environment[2] = float(env.sun_irradiance);
    double dir[3];
    dirFromAzEl(env.sun_az_deg, env.sun_el_deg, dir);
    environment[4] = float(dir[0]);
    environment[5] = float(dir[1]);
    environment[6] = float(dir[2]);
    std::copy_n(environment,4,ubo+20);
    std::copy_n(environment+4,4,ubo+44);
    std::copy_n(data+92,4,ubo+48);
    ubo[52]=float(env.cloud_coverage);
    ubo[54]=float(env.is_day);
}
void Camera::setSensorView(const glm::dmat4& projection,const glm::dmat4& matrix,const glm::dvec3& eye,
                           double nearZ,double farZ,double fov,double aspect) {
    auto p=view.mapped<float>();
    const glm::mat4 vp(projection*matrix);
    std::memcpy(p,&vp,sizeof(vp));
    p[16]=nearZ;p[17]=farZ;p[18]=std::tan(glm::radians(fov)*.5);p[19]=aspect;
    // The optics pass reads the projection from SensorUBO, while the
    // detector has a separate view buffer with its own noise seed.
    std::copy_n(p,20,params.mapped<float>());
    p[24]=eye.x;p[25]=eye.y;p[26]=eye.z;p[27]=1;
}
void Camera::record(VkCommandBuffer cb,ProductStage stage,bool next,bool readout,VkQueryPool timings,bool traced) {
    if(timings)vkCmdResetQueryPool(cb,timings,0,10);
    auto mark=[&](unsigned slot) {
        if(timings)vkCmdWriteTimestamp(cb,(slot&1)?VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,timings,slot);
    };
    const auto [w,h]=trace.size;
    if(!readout) {
        mark(0);if(!traced)trace.record(cb);mark(1);
        mark(2);
        if(trace.scene.cloud)trace.scene.cloud->prepare(cb);
        shade->record(cb,{(w+7)/8,(h+7)/8,1});
        synchronize(cb);
        mark(3);
        if(stage==ProductStage::Scene)return;
        mark(4);
        (next?accumulate:optics)->record(cb);
        mark(5);
        if(stage==ProductStage::Focal)return;
    }
    mark(6);detector->record(cb);
    if(stage==ProductStage::Raw)return;
    if(longDetector)longDetector->record(cb);
    mark(7);mark(8);
    if(agc)agc->record(cb);
    if(bins)for(unsigned i=0;i<3;++i) {
        hist[i]->record(cb,{i==0?1024u:i==1?(w*h+1023)/1024:1u,1,1});
        synchronize(cb);
    }
    isp->record(cb);mark(9);
}
const Image& Camera::stage(ProductStage s)const {
    switch(s) {
        case ProductStage::Scene:return radiance;
        case ProductStage::Focal:return focal;
        case ProductStage::Raw:return raw;
        case ProductStage::Image:return output;
        default:throw std::invalid_argument("unavailable camera output stage");
    }
}
}
