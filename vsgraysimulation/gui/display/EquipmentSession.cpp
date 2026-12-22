#include "EquipmentSession.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <atomic>

namespace vsgraysim { namespace gui { namespace display {
EquipmentSession::EquipmentSession(EquipmentChannelSpec spec):spec_(std::move(spec)) {}
EquipmentSession::~EquipmentSession() { unbind(); }
bool EquipmentSession::bind(uint32_t id,const std::string& name) {
    unbind();
    binding_=engine::equipment().subscribe(id,spec_.sensor_type);
    if(!binding_)return false;
    static std::atomic<uint64_t> nextBinding{1};
    binding_generation_=nextBinding.fetch_add(1,std::memory_order_relaxed);
    bound_remote_=binding_->remote();
    equipment_id_=id; name_=name; return true;
}
void EquipmentSession::unbind() {
    binding_.reset();
    acquisition_.clear();first_mode_frame_.reset();sample_available_=true;
    radar_view_.reset();sar_view_.reset();ir_view_.reset();vis_view_.reset();sonar_view_.reset();
    equipment_id_=0; binding_generation_=0; name_.clear(); frames_=0; last_frame_id_=0; last_sim_time_=0;
    has_frame_=false; connected_=false; active_=false; paused_=false; powered_=false;
    bound_remote_=false; expected_surface_.reset(); waiting_surface_=false;
    radar_on_gpu_=false; radar_gpu_handle_={}; radar_={}; ir_={}; sar_={}; vis_={};
    frame_timer_.invalidate(); control_timer_.invalidate(); power_request_.reset();
    control_status_.clear(); last_stage_=255;
}
double EquipmentSession::frameAgeSeconds() const { return frame_timer_.isValid() ? frame_timer_.elapsed()*.001 : -1.; }
void EquipmentSession::updateAcquisition(const std::string& mode,bool available,std::optional<uint64_t> first){
    acquisition_=mode;
    sample_available_=available;
    first_mode_frame_=first;
    if(has_frame_&&(!available||(first&&last_frame_id_<*first))){
        ++binding_generation_;
        has_frame_=false;
        radar_view_.reset();sar_view_.reset();ir_view_.reset();vis_view_.reset();
    }
}
bool EquipmentSession::stale() const {
    return has_frame_ && (!connected_ || (acquisition_!="held" && !paused_ && powered_ && frameAgeSeconds()>stale_after_s_));
}
QString EquipmentSession::statusText() const {
    if(!bound()) return QStringLiteral("未绑定");
    if(!connected_) return has_frame_?QStringLiteral("链路离线 · 保留最后帧"):QStringLiteral("链路离线");
    if(power_request_) return QStringLiteral("等待仿真端电源回报");
    if(!powered_) return QStringLiteral("设备已关机");
    if(acquisition_=="standby")return QStringLiteral("装备待机 · 未采集");
    if(acquisition_=="single")return QStringLiteral("已触发 · 等待完整采样");
    if(!sample_available_)return QStringLiteral("等待当前任务的新采样");
    if(acquisition_=="held"&&has_frame_)return QStringLiteral("单次采集完成 · 保留测量帧");
    if(waiting_surface_) return QStringLiteral("等待同版本地表与测量");
    if(paused_) return has_frame_?QStringLiteral("仿真已暂停 · 保留最后帧"):QStringLiteral("仿真已暂停 · 等待首次采样");
    if(!has_frame_) return QStringLiteral("已连接 · 等待测量数据");
    if(stale()) return QStringLiteral("数据超时 · %1 s 未更新").arg(frameAgeSeconds(),0,'f',1);
    return QStringLiteral("实时数据 · 帧龄 %1 s").arg(frameAgeSeconds(),0,'f',2);
}
void EquipmentSession::noteFrame(uint64_t id,double time,uint8_t stage) {
    if(!has_frame_ || id!=last_frame_id_ || time!=last_sim_time_ || stage!=last_stage_) {
        last_frame_id_=id; last_sim_time_=time; last_stage_=stage; ++frames_; frame_timer_.restart();
    }
    has_frame_=true;
}
void EquipmentSession::tick(std::optional<uint64_t> surface,bool surfaceReady,bool localPaused) {
    if(!bound()) return;
    const auto link=binding_->status(localPaused);
    const auto& info=link.info;
    const bool remote=bound_remote_;
    connected_=link.connected;
    paused_=link.paused;
    if(info && std::isfinite(info->frame_rate) && info->frame_rate>0)
        stale_after_s_=std::max(3.,4./info->frame_rate);
    if(power_request_) {
        // Remote broker optimistically mirrors submitted controls. Only a newer
        // simulation heartbeat can confirm its actual state.
        if(info && ((!remote) || info->last_seen_ms>request_seen_ms_)) {
            powered_=info->powered;
            if(powered_==*power_request_) { power_request_.reset(); control_status_=QStringLiteral("仿真端已回报电源状态"); }
        }
        if(power_request_ && control_timer_.elapsed()>5000) {
            power_request_.reset(); control_status_=QStringLiteral("控制请求未确认，请检查链路后重试");
        }
    } else powered_=link.powered;
    active_=false;
    if(expected_surface_!=surface || (!surfaceReady && has_frame_)) {
        ++binding_generation_; // clear the panel's cached image on the same refresh
        has_frame_=false;
        expected_surface_=surface;
    }
    waiting_surface_=!surfaceReady;
    if(!connected_ || !powered_) return;
    if(!surfaceReady||!sample_available_) return;
    auto result=binding_->latest(surface);
    if(result.surfaceMismatch){
        waiting_surface_=true;
        if(has_frame_)++binding_generation_;
        has_frame_=false;
        radar_on_gpu_=false;
        radar_gpu_handle_={};
        return;
    }
    const auto receive=[&](auto& view,auto& frame){
        if(!frame||(first_mode_frame_&&frame->frame_id<*first_mode_frame_))return;
        noteFrame(frame->frame_id,frame->sim_time,frame->stage);
        view=std::move(frame);
    };
    if(result.radar){
        radar_gpu_handle_=result.gpu;
        radar_on_gpu_=result.gpu.device_ptr!=nullptr;
    }
    receive(radar_view_,result.radar);
    receive(ir_view_,result.ir);
    receive(vis_view_,result.vis);
    receive(sar_view_,result.sar);
    receive(sonar_view_,result.sonar);
    active_=has_frame_ && !paused_ && !stale();
}
bool EquipmentSession::setPowered(bool on) {
    if(!bound() || !connected_ || power_request_) { control_status_=QStringLiteral("设备未连接或请求仍待确认"); return false; }
    request_seen_ms_=binding_->requestPower(on);
    power_request_=on; control_timer_.restart(); control_status_=QStringLiteral("已发送电源请求，等待仿真端回报");
    return true;
}
bool EquipmentSession::setRadarMode(int) {
    control_status_=QStringLiteral("该旧版索引接口已禁用，请使用雷达扫描与波形设置"); return false;
}
}}}
