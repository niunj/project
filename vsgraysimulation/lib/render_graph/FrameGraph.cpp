#include <vsgraysim/render/FrameGraph.h>

#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
using Id = FramePassId;
using R = FrameResource;
constexpr uint32_t bit(R resource) { return uint32_t(resource); }

constexpr FramePass prepare{Id::PrepareScene, bit(R::Snapshot), bit(R::PreparedScene)};
constexpr FramePass environment{Id::EnvironmentCompute,R::Snapshot|R::PreparedScene,bit(R::EnvironmentFields)};
constexpr FramePass localLighting{Id::LocalLighting,R::Snapshot|R::PreparedScene|R::EnvironmentFields,bit(R::LocalLighting)};
constexpr FramePass shadowDepth{Id::ShadowDepth, R::Snapshot | R::PreparedScene | R::LocalLighting, bit(R::ShadowMaps)};
constexpr FramePass overlay{Id::OutputOverlay, bit(R::OutputBaseColor), bit(R::OutputColor)};
constexpr FramePass readback{Id::Readback, bit(R::OutputColor), R::OutputTransferSource | R::HostPixels};
constexpr FramePass present{Id::Present, bit(R::OutputColor), bit(R::PresentedImage)};
// Declaration order deliberately differs from execution order.
constexpr std::array hdrPasses{
    prepare, environment, localLighting, shadowDepth,
    FramePass{Id::Opaque, R::Snapshot | R::PreparedScene | R::ShadowMaps | R::LocalLighting | R::EnvironmentFields,
              R::RasterColor | R::RasterDepth},
    FramePass{Id::Transparent, R::RasterColor | R::RasterDepth | R::OpaqueColor | R::OpaqueDepth | R::DepthPyramid |
              R::ShadowMaps | R::LocalLighting | R::EnvironmentFields,
              R::SceneColor | R::SceneDepth},
    FramePass{Id::DepthPyramid, bit(R::OpaqueDepth), bit(R::DepthPyramid)},
    FramePass{Id::ExportOpaque, R::RasterColor | R::RasterDepth, R::OpaqueColor | R::OpaqueDepth},
    FramePass{Id::Motion, R::SceneColor | R::SceneDepth | R::OpaqueColor | R::OpaqueDepth, bit(R::Motion)},
    FramePass{Id::TemporalResolve, R::SceneColor | R::SceneDepth | R::OpaqueColor | R::OpaqueDepth |
              R::Motion | R::PreviousHistory, R::CurrentHistory | R::HistoryWeight},
    FramePass{Id::PrepareOutput, bit(R::CurrentHistory), bit(R::OutputAttachments)},
    FramePass{Id::ToneMap, R::CurrentHistory | R::OutputAttachments, bit(R::OutputBaseColor)},
    overlay
};
constexpr std::array directPasses{
    prepare, environment, localLighting, shadowDepth, FramePass{Id::PrepareOutput, bit(R::PreparedScene), bit(R::OutputAttachments)},
    FramePass{Id::DirectScene, R::Snapshot | R::PreparedScene | R::ShadowMaps |
        R::OutputAttachments | R::LocalLighting | R::EnvironmentFields,
        bit(R::OutputBaseColor)}, overlay
};

auto outputSchedules(std::span<const FramePass> passes, uint32_t imported) {
    std::array<std::array<std::vector<ScheduledPass>,2>,2> schedules;
    for(unsigned window=0;window<2;++window) {
        for(unsigned capture=0;capture<2;++capture) {
            std::vector<FramePass> declarations(passes.begin(),passes.end());
            if(capture)declarations.push_back(readback);
            if(window) {
                auto afterOutput=present;
                if(capture)afterOutput.reads=bit(R::OutputTransferSource);
                declarations.push_back(afterOutput);
            }
            schedules[window][capture]=compileFrameSchedule(declarations,imported);
        }
    }
    return schedules;
}
}

std::string_view framePassName(FramePassId pass) {
    constexpr std::array<std::string_view, unsigned(Id::Count)> names{
        "prepare_scene", "opaque", "export_opaque", "depth_pyramid", "transparent", "motion",
        "temporal_resolve", "tone_map", "direct_scene", "output_overlay", "readback", "present", "prepare_output",
        "shadow_depth", "local_lighting", "screen_reflection", "environment_compute"
    };
    return names.at(unsigned(pass));
}

std::vector<ScheduledPass> compileFrameSchedule(std::span<const FramePass> declarations, uint32_t imported) {
    std::array<uint32_t,32> producers{};
    uint32_t registered=0, available=imported;
    for(const auto& pass:declarations) {
        if(pass.id>=Id::Count||!pass.writes||(passBit(pass.id)&registered)||(pass.writes&available))
            throw std::invalid_argument("frame pass identity or resource producer is ambiguous");
        registered|=passBit(pass.id);
        available|=pass.writes;
        for(uint32_t resources=pass.writes;resources;resources&=resources-1)
            producers[std::countr_zero(resources)]=passBit(pass.id);
    }
    std::vector<ScheduledPass> pending;
    pending.reserve(declarations.size());
    for(const auto& pass:declarations) {
        if(pass.reads&~available)throw std::invalid_argument("frame pass reads a resource with no producer");
        uint32_t dependencies=0;
        for(uint32_t resources=pass.reads;resources;resources&=resources-1)
            dependencies|=producers[std::countr_zero(resources)];
        pending.push_back({pass,dependencies});
    }
    std::vector<ScheduledPass> schedule;
    schedule.reserve(pending.size());
    uint32_t scheduled=0;
    while(scheduled!=registered) {
        const auto next=std::find_if(pending.begin(),pending.end(),[&](const auto& candidate) {
            return !(scheduled&passBit(candidate.pass.id))&&!(candidate.predecessors&~scheduled);
        });
        if(next==pending.end())throw std::invalid_argument("frame pass dependencies contain a cycle");
        schedule.push_back(*next);
        scheduled|=passBit(next->pass.id);
    }
    return schedule;
}

bool FramePlan::contains(FramePassId pass) const {
    return std::any_of(passes.begin(),passes.end(),[&](const auto& entry){return entry.pass.id==pass;});
}

FramePlan makeFramePlan(const FrameInput& input,uint64_t serial,unsigned slot,bool hdr,bool capture,bool window,bool wetReflection) {
    static const auto hdrSchedules=outputSchedules(hdrPasses,R::Snapshot|R::PreviousHistory);
    static const auto wetSchedules=[] {
        std::vector<FramePass> passes(hdrPasses.begin(),hdrPasses.end());
        passes.push_back({Id::ScreenReflection,R::OpaqueColor|R::OpaqueDepth|R::DepthPyramid|R::WetSurface|
                          R::PreviousReflectionHistory,R::ReflectedColor|R::CurrentReflectionHistory});
        for(auto& pass:passes) {
            if(pass.id==Id::Opaque)pass.writes|=bit(R::WetSurface);
            if(pass.id==Id::Transparent||pass.id==Id::Motion||pass.id==Id::TemporalResolve) {
                pass.reads&=~bit(R::OpaqueColor);
                pass.reads|=bit(R::ReflectedColor);
            }
        }
        return outputSchedules(passes,R::Snapshot|R::PreviousHistory|R::PreviousReflectionHistory);
    }();
    static const auto directSchedules=outputSchedules(directPasses,bit(R::Snapshot));
    return {input,serial,slot%2,(hdr?(wetReflection?wetSchedules:hdrSchedules):directSchedules)[window][capture]};
}
}
