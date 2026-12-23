#pragma once

#include "SceneModel.h"
#include <optional>
#include <string>
#include <variant>
#include <type_traits>

namespace vsgraysim::model_sdk {

// Run-local identity. Replacing a device or its parent increments incarnation,
// even if the same numeric ids and mount name are subsequently reused.
struct MountBinding {
    std::string run, generation;
    uint32_t platform = 0, equipment = 0;
    std::string mount;
    uint64_t incarnation = 0;
    bool valid() const {
        return !run.empty() && !generation.empty() && platform && equipment && !mount.empty() && incarnation;
    }
    bool operator==(const MountBinding& other) const {
        return platform==other.platform && equipment==other.equipment && incarnation==other.incarnation &&
               mount==other.mount && generation==other.generation && run==other.run;
    }
};

// Host-owned input, sampled once from a committed snapshot. The transform
// already includes hull/body motion and any articulation at this mount.
struct MountSample {
    std::optional<RigidMount> worldFromMount;
    Vec3 velocityMps{}, angularVelocityRadS{};
    bool powered = false;
};

// Requests have already passed the service seat, lease and model field checks.
// The request key is stable across retries. The SDK grants no authority.
struct DeviceRequest {
    std::string requestId;
    std::string operation;
    std::string validatedArgumentsJson;
};
struct DeviceReceipt {
    enum class Phase { Accepted, Applied, Completed, Rejected, Cancelled };
    std::string requestId;
    Phase phase = Phase::Rejected;
    std::string reason;
};
struct DeviceState {
    std::string mode;
    uint64_t modeRevision = 0;
    bool available = false;
};
// A reference into the existing measurement broker, never the heavy payload.
// A raw signal, measured image and detection are distinct products.
struct ProductRef {
    enum class Kind { RawSignal, Image, Observation, NavigationTruth };
    Kind kind = Kind::RawSignal;
    uint64_t frameId = 0;
    double sampleSeconds = 0;
    std::string channel;
};
// A scene fact after the simulation has committed it. No command payload.
struct PresentationEvent {
    std::string eventId, requestId, name;
    std::optional<ModelEndpoint> related;
};
using DeviceOutput = std::variant<DeviceReceipt,DeviceState,ProductRef,PresentationEvent>;

template<class Payload>
struct MountedMessage {
    MountBinding binding;
    SceneTime origin;
    uint64_t sequence = 0; // monotonic per binding and channel
    uint64_t deliveryTick = 0;
    uint64_t validThroughTick = 0;
    Payload payload;

    // This gates new deliveries only. Previously latched data retains its
    // original time; a held sample is never published as a new measurement.
    bool deliverable(const MountBinding& current, const SceneTime& now, uint64_t lastSequence) const {
        if (!current.valid() || !(binding == current) || sequence <= lastSequence ||
            origin.tick > deliveryTick || deliveryTick > now.tick || now.tick > validThroughTick)
            return false;
        // Receipts and device health survive unrelated geometry changes.
        // Spatial products still need the matching scene content.
        if constexpr (std::is_same_v<Payload,DeviceOutput>) {
            if (std::holds_alternative<DeviceReceipt>(payload) || std::holds_alternative<DeviceState>(payload))
                return true;
        }
        return origin.contentRevision == now.contentRevision;
    }
};

// The host model samples its articulated mount and receives reports through
// separate calls. There is intentionally no steering method on this port.
struct IMountedPlatform {
    virtual ~IMountedPlatform() = default;
    virtual MountSample sampleMount(const MountBinding&, const SceneTime&) const = 0;
    virtual void onDeviceReport(const MountedMessage<DeviceOutput>&) = 0;
};

struct PlatformAddress {
    std::string run, generation;
    uint32_t platform = 0;
    uint64_t incarnation = 0;
};

// Explicit, one-way subscription compiled from scenario permissions. A
// measurement subscription must never forward a command or truth channel.
struct ObservationLink {
    MountBinding source;
    PlatformAddress destination;
    std::string channel;

    bool accepts(const MountedMessage<DeviceOutput>& msg, const MountBinding& activeSource,
                 const PlatformAddress& receiver, const SceneTime& now, uint64_t lastSequence) const {
        const auto* product = std::get_if<ProductRef>(&msg.payload);
        return destination.platform && destination.platform == receiver.platform &&
               destination.incarnation && destination.incarnation == receiver.incarnation &&
               destination.run == source.run && receiver.run == source.run &&
               destination.generation == source.generation && receiver.generation == source.generation &&
               source.platform != destination.platform && source == activeSource &&
               product && product->kind == ProductRef::Kind::Observation &&
               !channel.empty() && channel == product->channel && now.tick > msg.origin.tick &&
               msg.deliverable(activeSource, now, lastSequence);
    }
};

struct IMountedOutput {
    virtual ~IMountedOutput() = default;
    virtual void publish(const MountedMessage<DeviceOutput>&) = 0;
};

// One instance per attachment. Never call another model recursively or call
// into a viewport. The world owns the timeline, transport and output routing.
struct IMountedEquipment {
    virtual ~IMountedEquipment() = default;
    virtual void onCommand(const MountedMessage<DeviceRequest>&, IMountedOutput&) = 0;
    virtual void onSample(const MountedMessage<MountSample>&, IMountedOutput&) = 0;
    virtual void onDetach(const MountBinding&, const SceneTime&, IMountedOutput&) = 0;
};
} // namespace vsgraysim::model_sdk
