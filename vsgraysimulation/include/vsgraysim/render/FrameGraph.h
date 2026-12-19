#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace vsgraysim::render {

enum class FrameResource : uint32_t {
    Snapshot = 1 << 0,
    PreparedScene = 1 << 1,
    RasterColor = 1 << 2,
    RasterDepth = 1 << 3,
    OpaqueColor = 1 << 4,
    OpaqueDepth = 1 << 5,
    DepthPyramid = 1 << 6,
    SceneColor = 1 << 7,
    SceneDepth = 1 << 8,
    Motion = 1 << 9,
    PreviousHistory = 1 << 10,
    CurrentHistory = 1 << 11,
    HistoryWeight = 1 << 12,
    OutputBaseColor = 1 << 13,
    OutputColor = 1 << 14,
    HostPixels = 1 << 15,
    PresentedImage = 1 << 16,
    OutputTransferSource = 1 << 17,
    OutputAttachments = 1 << 18,
    ShadowMaps = 1 << 19,
    LocalLighting = 1 << 20,
    WetSurface = 1 << 21,
    ReflectedColor = 1 << 22,
    PreviousReflectionHistory = 1 << 23,
    CurrentReflectionHistory = 1 << 24,
    EnvironmentFields = 1 << 25,
};

constexpr uint32_t operator|(FrameResource a, FrameResource b) { return uint32_t(a) | uint32_t(b); }
constexpr uint32_t operator|(uint32_t a, FrameResource b) { return a | uint32_t(b); }

enum class FramePassId : uint8_t {
    PrepareScene, Opaque, ExportOpaque, DepthPyramid, Transparent, Motion,
    TemporalResolve, ToneMap, DirectScene, OutputOverlay, Readback, Present, PrepareOutput, ShadowDepth, LocalLighting,
    ScreenReflection, EnvironmentCompute, Count
};

constexpr uint32_t passBit(FramePassId pass) { return 1u << unsigned(pass); }
std::string_view framePassName(FramePassId);

struct FramePass {
    FramePassId id;
    uint32_t reads;
    uint32_t writes;
};

struct ScheduledPass {
    FramePass pass;
    uint32_t predecessors = 0;
};

/// Each logical resource has one producer. A later write to the same physical
/// image is a new logical resource version with an explicit dependency.
std::vector<ScheduledPass> compileFrameSchedule(std::span<const FramePass>, uint32_t importedResources);

struct FrameInput {
    float exposure = 1.f;
    double simulationTime = 0.;
    uint64_t contentRevision = 0;
    bool materialDiagnostic = false;
    uint64_t snapshotRevision = 0;
    uint64_t simulationTick = 0;
};

struct FramePlan {
    FrameInput scene;
    uint64_t serial = 0;
    unsigned historyWriteSlot = 0;
    std::span<const ScheduledPass> passes;

    bool contains(FramePassId) const;
    unsigned historyReadSlot() const { return 1 - historyWriteSlot; }
};

/// The plan owns a copy of the accepted frame's scene identity. Window output
/// adds a presentation step after the final draw or optional readback.
FramePlan makeFramePlan(const FrameInput&, uint64_t serial, unsigned historyWriteSlot, bool hdr, bool readback,
                        bool present = false,bool wetReflection = false);

}
