#include "NativeReceiver.h"
#include <rocky_env/RadarSampling.h>
#include <algorithm>
#include <cmath>

namespace rockyenv::sensor::native {
namespace {
constexpr uint32_t kMaxAnt=256,kEchoSeg=8;

struct FftPush {
    glm::uvec4 u;
    glm::vec4 f;
};
struct ProdPush {
    glm::uvec4 u;
    glm::vec4 f;
};
void fftRef(std::vector<std::complex<double>>& a, bool inverse) {
    const size_t n = a.size();
    if (n < 2) return;
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = (inverse ? 2.0 : -2.0) * M_PI / double(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k];
                const auto v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
    if (inverse)
        for (auto& x : a) x /= double(n);
}
}
Radar::Radar(Trace& t,const RadarChainParams& settings):trace(t),config(settings),
    paramsBuffer(t.scene.context.host,(kMaxAnt*12+16)*4,true,true) {
    auto host=t.scene.context.host;
    config.sample_rate_hz=RadarSampling::make(config.bandwidth_hz,config.sample_rate_hz).rate_hz;
    if (!std::isfinite(config.transmit_power_w) || config.transmit_power_w<0 ||
        !std::isfinite(config.receiver_noise_iq_rms) || config.receiver_noise_iq_rms<0 ||
        !std::isfinite(config.prf) || config.prf <= 0.0 ||
        !std::isfinite(config.lambda) || config.lambda <= 0.0 ||
        !std::isfinite(config.pulse_width_s) || config.pulse_width_s <= 0.0 ||
        config.cpi_pulses < 2 || (config.cpi_pulses & (config.cpi_pulses - 1)) != 0) {
        throw std::invalid_argument("invalid radar timing, wavelength or CPI (requires power of two >= 2)");
    }
    const bool direct = config.propagation == RadarPropagationModel::CoherentSurface;
    if (direct && (!std::isfinite(config.range_max_m) || config.range_max_m > 100000.0 ||
        !std::isfinite(config.beam_width_rad) || config.beam_width_rad < .001 || config.beam_width_rad >= M_PI_2 ||
        !std::isfinite(config.fov_h_deg) || config.fov_h_deg <= 0.0 || config.fov_h_deg >= 179.0 ||
        !std::isfinite(config.fov_v_deg) || config.fov_v_deg <= 0.0 || config.fov_v_deg >= 179.0 ||
        !std::isfinite(config.one_way_loss_db_per_km) || config.one_way_loss_db_per_km < 0.0 ||
        !std::isfinite(config.receiver_voltage_gain) || config.receiver_voltage_gain <= 0.0 ||
        !std::isfinite(float(config.transmit_power_w * config.receiver_voltage_gain * config.receiver_voltage_gain)))) {
        throw std::invalid_argument("invalid coherent-surface propagation parameters");
    }
    const uint32_t w = config.width, h = config.height;
    const uint32_t nFast = config.n_fast;
    if (config.cpi_pulses > kMaxAnt) {
        throw std::invalid_argument("cpi_pulses > 256 (UBO 容量)");
    }
    if (nFast < 2 || (nFast & (nFast - 1)) != 0 || nFast > 4096) {
        throw std::invalid_argument("n_fast 须为 2..4096 的 2 的幂 (P2.2 扩容上限)");
    }
    if (nFast > 512 && (nFast % 512) != 0) {
        throw std::invalid_argument("n_fast>512 须为 512·F (F=2/4/8) —— 行变换分段约束");
    }
    const uint32_t nScat = w * h;
    const uint32_t nCells = config.cpi_pulses * config.n_fast;
    const VkDeviceSize cpxBytes = VkDeviceSize(2) * nCells * sizeof(float);
    if(w!=t.size.width||h!=t.size.height)throw std::invalid_argument("radar aperture size mismatch");
    const auto scatBytes=VkDeviceSize(nScat)*sizeof(glm::vec4);
    auto storage=[&](const char* name,VkDeviceSize bytes,bool mapped=false)->Buffer& {
        auto& buffer=buffers[name];
        buffer=std::make_unique<Buffer>(host,bytes,mapped);
        return *buffer;
    };
    storage("scatterPosInfo_",scatBytes);
    storage("scatterSigInfo_",scatBytes);
    storage("echoInfo",cpxBytes);
    storage("tmpInfo",cpxBytes);
    storage("rangeInfo",cpxBytes);
    storage("rdInfo",cpxBytes);
    const VkDeviceSize prodBytes = VkDeviceSize(nCells) * sizeof(float);
    storage("prodInfo",prodBytes);
    const uint32_t nGroupsProd = (nCells + 255) / 256;
    storage("gmaxInfo",VkDeviceSize(nGroupsProd) * sizeof(float));
    storage("countInfo",VkDeviceSize(nFast) * 4);
    storage("cursorInfo",VkDeviceSize(nFast) * 4);
    storage("offsInfo",(VkDeviceSize(nFast) + 1) * 4);
    storage("spanInfo",4);
    storage("metaInfo",VkDeviceSize(nScat) * 4);
    storage("idxInfo",VkDeviceSize(nScat) * 4);
    storage("posSortInfo",scatBytes);
    storage("sigSortInfo",scatBytes);
    storage("metaSortInfo",VkDeviceSize(nScat) * 4);
    storage("partSumInfo",cpxBytes * kEchoSeg);
    const uint32_t groundTileWidth=(w+63)/64,groundTileHeight=(h+63)/64;
    terrainCells=config.terrain_footprint?
        ((w+groundTileWidth-1)/groundTileWidth)*((h+groundTileHeight-1)/groundTileHeight):0;
    const VkDeviceSize groundBytes=VkDeviceSize(terrainCells)*sizeof(glm::vec4);
    if(terrainCells)storage("groundInfo",groundBytes);

    if (nFast > 512) {
        storage("tmpAInfo",cpxBytes);
        storage("tmpBInfo",cpxBytes);
        storage("tmp2Info",cpxBytes);
        storage("rdTInfo",cpxBytes);
    }
    {
        const double fs = config.sample_rate_hz;
        const double K = config.bandwidth_hz / std::max(config.pulse_width_s, 1e-12);
        const uint32_t nChirp = std::min<uint32_t>(
            config.n_fast, uint32_t(std::round(config.pulse_width_s * fs)));
        std::vector<std::complex<double>> ref(config.n_fast);
        for (uint32_t n = 0; n < nChirp; ++n) {
            const double t = double(n) / fs;
            ref[n] = std::polar(1.0, M_PI * K * t * t);
        }
        fftRef(ref, false);
        const VkDeviceSize refBytes = VkDeviceSize(config.n_fast) * sizeof(glm::vec2);
        auto rf=storage("refSpecInfo",refBytes,true).mapped<float>();
        for (uint32_t i = 0; i < config.n_fast; ++i) {
            rf[2 * i + 0] = float(ref[i].real());
            rf[2 * i + 1] = float(-ref[i].imag());
        }
    }
    auto p=paramsBuffer.mapped<float>()+kMaxAnt*8;
    p[0] = float(config.lambda);
    p[1] = 2.99792458e8f;
    p[2] = float(config.range_min_m);
    p[3] = float(1.0 / config.sample_rate_hz);
    p[4] = float(config.cpi_pulses);
    p[5] = float(config.n_fast);
    p[6] = 0.0f;
    p[7] = float(nScat);
    p[8] = float(config.beam_width_rad);
    const float gExp = radarBeamExponent(config.beam_width_rad,config.propagation);
    p[9] = gExp;
    p[10] = 0.0f;
    p[12] = float(config.receiver_noise_iq_rms);
    p[14] = direct ? 1.0f : 0.0f;
    p[15] = float(config.one_way_loss_db_per_km);
    const double gain = direct ? config.receiver_voltage_gain : 1.0;
    auto scatPush = (
        glm::vec4(float(RadarSampling::lightSpeed / config.lambda), float(config.transmit_power_w * gain * gain),
            float(std::tan(config.fov_h_deg * M_PI / 360.0)), float(std::tan(config.fov_v_deg * M_PI / 360.0))));
    auto clearPush = (
        glm::uvec4(2u * nCells, 2u * nCells * kEchoSeg, 0u, 0u));
    auto fftPushA = (FftPush{
        glm::uvec4(config.n_fast, config.cpi_pulses, config.n_fast, 0u),
        glm::vec4(1.0f, -1.0f, 0.0f, 0.0f)});
    auto fftPushB = (FftPush{
        glm::uvec4(config.n_fast, config.cpi_pulses, config.n_fast, 1u),
        glm::vec4(1.0f / float(config.n_fast), 1.0f, 0.0f, 0.0f)});
    auto fftPushC = (FftPush{
        glm::uvec4(config.cpi_pulses, config.n_fast, config.n_fast, 0u),
        glm::vec4(1.0f, -1.0f, 1.0f, 0.0f)});
    auto prodPush1 = (ProdPush{
        glm::uvec4(nCells, nGroupsProd, 0u, 0u), glm::vec4(0.0f, 0.0f, 0.0f, 0.0f)});
    auto prodPush2 = (ProdPush{
        glm::uvec4(nCells, nGroupsProd, 0u, 0u), glm::vec4(1.0f, 0.0f, 0.0f, 0.0f)});
    auto zeroPush = (glm::uvec4(nFast, 1u, 0u, 0u));
    auto scanPush = (glm::uvec4(nFast, 0u, 0u, 0u));
    auto csrPush = (glm::uvec4(nScat, 0u, 0u, 0u));
    reduce={nCells,config.cpi_pulses,nFast,kEchoSeg};
    FftPush fftPushR1A{},tailPushA{},fftPushR1B{},tailPushB{},fftPushC2v{};
    glm::uvec4 transPush1{},transPush2{};
    if (nFast > 512) {
        const uint32_t F = nFast / 512;
        fftPushR1A = (FftPush{
            glm::uvec4(512u, config.cpi_pulses * F, F, 0u),
            glm::vec4(1.0f, -1.0f, 2.0f, float(nFast))});
        tailPushA = (FftPush{
            glm::uvec4(nFast, 512u, F, 0u),
            glm::vec4(1.0f, -1.0f, 0.0f, 0.0f)});
        fftPushR1B = (FftPush{
            glm::uvec4(512u, config.cpi_pulses * F, F, 1u),
            glm::vec4(1.0f, 1.0f, 2.0f, float(nFast))});
        tailPushB = (FftPush{
            glm::uvec4(nFast, 512u, F, 0u),
            glm::vec4(1.0f / float(nFast), 1.0f, 0.0f, 0.0f)});
        fftPushC2v = (FftPush{
            glm::uvec4(config.cpi_pulses, nFast, config.cpi_pulses, 0u),
            glm::vec4(1.0f, -1.0f, 0.0f, 0.0f)});
        transPush1 = (glm::uvec4(nFast, config.cpi_pulses, 0u, 0u));
        transPush2 = (glm::uvec4(config.cpi_pulses, nFast, 0u, 0u));
    }
    const uint32_t clearElems = 2u * nCells * kEchoSeg;
    const uint32_t clearGroups = (clearElems + 255) / 256;
    const uint32_t nScatGroups = (nScat + 255) / 256;
    const uint32_t scatGroups = (nScat + 255) / 256;
    const uint32_t fastGroups = (nFast + 255) / 256;
    const uint32_t echoGroupsX = (nFast + 127) / 128;
    const uint32_t reduceGroups = (nCells + 255) / 256;
    // Build the immutable dispatch sequences once. Only the pulse selector
    // in the reduction constants changes while acquiring a moving aperture.
    std::vector<Commands> reset,acquire,resolve;
    auto step=[&](auto& list,std::string_view name,Inputs inputs,VkExtent3D groups,auto push) {
        constexpr bool empty=std::is_same_v<decltype(push),std::nullptr_t>;
        auto pass=std::make_unique<SensorDispatch>(host,kernel(name),inputs,empty?0:sizeof(std::remove_pointer_t<decltype(push)>));
        list.emplace_back([this,op=pass.get(),groups,push](VkCommandBuffer cb) {
            if constexpr(empty)op->record(cb,groups);
            else if constexpr(std::is_pointer_v<decltype(push)>)op->record(cb,groups,std::as_bytes(std::span(push,1)));
            else op->record(cb,groups,std::as_bytes(std::span(&push,1)));
            synchronize(cb);
        });
        kernels.emplace_back(std::move(pass));
    };
    auto buf=[&](const char* name)->Buffer& {return *buffers.at(name);};
    step(reset,"radar_clear.comp",{buf("echoInfo").bind(0), buf("partSumInfo").bind(1)},
            {clearGroups, 1, 1}, clearPush);
    step(acquire,"radar_scatter.comp",{trace.g[0]->bind(0), trace.g[1]->bind(1), buf("scatterPosInfo_").bind(2), buf("scatterSigInfo_").bind(3), trace.scene.radar->bind(4), trace.g[2]->bind(5), paramsBuffer.bind(6,true)},
            {nScatGroups, 1, 1}, scatPush);
    if(terrainCells) {
        glm::uvec4 push(w,h,groundTileWidth,groundTileHeight);
        step(acquire,"radar_ground_plot.comp",{buf("scatterPosInfo_").bind(0), buf("scatterSigInfo_").bind(1), buf("groundInfo").bind(2), paramsBuffer.bind(3,true)},
            {(terrainCells+63)/64,1,1}, push);
    }
    step(acquire,"radar_zero.comp",{buf("countInfo").bind(0), buf("spanInfo").bind(1)},
            {fastGroups, 1, 1}, zeroPush);
    step(acquire,"radar_bin.comp",{buf("scatterPosInfo_").bind(0), buf("scatterSigInfo_").bind(1), buf("countInfo").bind(2), buf("spanInfo").bind(3), buf("metaInfo").bind(4), paramsBuffer.bind(5,true)},
            {scatGroups, 1, 1}, nullptr);
    step(acquire,"radar_scan.comp",{buf("countInfo").bind(0), buf("offsInfo").bind(1), buf("cursorInfo").bind(2)},
            {1, 1, 1}, scanPush);
    step(acquire,"radar_csr.comp",{buf("metaInfo").bind(0), buf("cursorInfo").bind(1), buf("idxInfo").bind(2), buf("scatterPosInfo_").bind(3), buf("scatterSigInfo_").bind(4), buf("posSortInfo").bind(5), buf("sigSortInfo").bind(6), buf("metaSortInfo").bind(7)},
            {scatGroups, 1, 1}, csrPush);
    step(acquire,"radar_echo.comp",{buf("posSortInfo").bind(0), buf("sigSortInfo").bind(1), buf("partSumInfo").bind(2), paramsBuffer.bind(3,true), buf("metaSortInfo").bind(4), buf("offsInfo").bind(5), buf("spanInfo").bind(6)},
            {echoGroupsX, config.cpi_pulses, kEchoSeg}, nullptr);
    step(acquire,"radar_echo_reduce.comp",{buf("partSumInfo").bind(0), buf("echoInfo").bind(1), paramsBuffer.bind(2,true)},
            {reduceGroups, 1, 1}, &reduce);
    if(nFast<=512) {
        step(resolve,"radar_fft.comp",{buf("echoInfo").bind(0), buf("tmpInfo").bind(1), buf("refSpecInfo").bind(2)},
            {config.cpi_pulses, 1, 1}, fftPushA);
        step(resolve,"radar_fft.comp",{buf("tmpInfo").bind(0), buf("rangeInfo").bind(1), buf("refSpecInfo").bind(2)},
            {config.cpi_pulses, 1, 1}, fftPushB);
        step(resolve,"radar_fft.comp",{buf("rangeInfo").bind(0), buf("rdInfo").bind(1), buf("refSpecInfo").bind(2)},
            {config.n_fast, 1, 1}, fftPushC);
    } else {
        step(resolve,"radar_fft.comp",{buf("echoInfo").bind(0), buf("tmpAInfo").bind(1), buf("refSpecInfo").bind(2)},
            {config.cpi_pulses * (nFast / 512), 1, 1}, fftPushR1A);
        step(resolve,"radar_fft_tail.comp",{buf("tmpAInfo").bind(0), buf("tmpInfo").bind(1)},
            {(config.cpi_pulses * 512 + 255) / 256, 1, 1}, tailPushA);
        step(resolve,"radar_fft.comp",{buf("tmpInfo").bind(0), buf("tmpBInfo").bind(1), buf("refSpecInfo").bind(2)},
            {config.cpi_pulses * (nFast / 512), 1, 1}, fftPushR1B);
        step(resolve,"radar_fft_tail.comp",{buf("tmpBInfo").bind(0), buf("rangeInfo").bind(1)},
            {(config.cpi_pulses * 512 + 255) / 256, 1, 1}, tailPushB);
        step(resolve,"radar_transpose.comp",{buf("rangeInfo").bind(0), buf("tmp2Info").bind(1)},
            {(nFast + 31) / 32, (config.cpi_pulses + 31) / 32, 1}, transPush1);
        step(resolve,"radar_fft.comp",{buf("tmp2Info").bind(0), buf("rdTInfo").bind(1), buf("refSpecInfo").bind(2)},
            {nFast, 1, 1}, fftPushC2v);
        step(resolve,"radar_transpose.comp",{buf("rdTInfo").bind(0), buf("rdInfo").bind(1)},
            {(config.cpi_pulses + 31) / 32, (nFast + 31) / 32, 1}, transPush2);
    }
    step(resolve,"radar_product.comp",{buf("rdInfo").bind(0), buf("prodInfo").bind(1), buf("gmaxInfo").bind(2)},
            {nGroupsProd, 1, 1}, prodPush1);
    step(resolve,"radar_product.comp",{buf("rdInfo").bind(0), buf("prodInfo").bind(1), buf("gmaxInfo").bind(2)},
            {nGroupsProd, 1, 1}, prodPush2);
    clear=[ops=std::move(reset)](auto cb){for(auto& op:ops)op(cb);};
    acquireOnly=[ops=std::move(acquire)](auto cb){for(auto& op:ops)op(cb);};
    pulse=[this](auto cb){trace.record(cb);acquireOnly(cb);};
    process=[ops=std::move(resolve)](auto cb){for(auto& op:ops)op(cb);};
}
void Radar::selectPulse(int pulse) {
    if(pulse < -1||pulse>=int(config.cpi_pulses))throw std::invalid_argument("radar pulse outside CPI");
    paramsBuffer.mapped<float>()[kMaxAnt*8+11]=float(pulse+1);
    reduce.w=kEchoSeg|(uint32_t(pulse+1)<<16);
}
void Radar::setPulseWeather(uint32_t i,const PulseWeather& w) {
    if(i>=kMaxAnt)throw std::out_of_range("invalid weather pulse");
    auto* f=paramsBuffer.mapped<float>();
    auto* p=f+kMaxAnt*8+16+i*4;
    p[0]=w.startM;p[1]=w.endM;p[2]=w.dbKm;p[3]=w.rmsAtOneM;
    f[kMaxAnt*4+i*4+3]=w.phase;
}
void Radar::setPulses(const std::vector<glm::dvec3>& antPos, bool enable,
                           const std::vector<glm::dvec3>& beamDirs, float beam_width_rad, uint32_t receiver_seed) {

    float* f = paramsBuffer.mapped<float>();
    const uint32_t n = std::min<uint32_t>(uint32_t(antPos.size()), kMaxAnt);
    for (uint32_t i = 0; i < n; ++i) {
        f[i * 4 + 0] = float(antPos[i].x);
        f[i * 4 + 1] = float(antPos[i].y);
        f[i * 4 + 2] = float(antPos[i].z);
        f[i * 4 + 3] = float(config.range_max_m);
    }
    const uint32_t nb = std::min<uint32_t>(uint32_t(beamDirs.size()), kMaxAnt);
    for (uint32_t i = 0; i < nb; ++i) {
        const glm::dvec3 d = glm::normalize(beamDirs[i]);
        float* b = f + kMaxAnt * 4 + i * 4;
        b[0] = float(d.x); b[1] = float(d.y); b[2] = float(d.z); b[3] = 0.0f;setPulseWeather(i,{});
    }
    f[kMaxAnt * 8 + 6] = enable ? 1.0f : 0.0f;
    const double width = beam_width_rad > 0.0f ? beam_width_rad : config.beam_width_rad;
    if (config.propagation==RadarPropagationModel::CoherentSurface && (width<.001 || width>=M_PI_2))
        throw std::invalid_argument("invalid half-power angle for coherent-surface radar");
    f[kMaxAnt * 8 + 8] = float(width);
    f[kMaxAnt * 8 + 9] = radarBeamExponent(width,config.propagation);
    f[kMaxAnt * 8 + 10] = nb > 0 ? 1.0f : 0.0f;
    f[kMaxAnt * 8 + 13] = float(receiver_seed & 0xffffffu);

}
void Radar::queue(GpuMeasurementProduct& product,std::vector<Readback>& reads) {
    product.iq.resize(size_t(product.width)*product.height);
    reads.push_back(buffers.at(product.echo_only?"echoInfo":"rdInfo")->read(product.iq.data(),product.iq.size()*sizeof(std::complex<float>)));
    if(terrainCells) {
        product.terrain_footprint.resize(terrainCells);
        reads.push_back(buffers.at("groundInfo")->read(product.terrain_footprint.data(),terrainCells*sizeof(glm::vec4)));
    }
}
}
