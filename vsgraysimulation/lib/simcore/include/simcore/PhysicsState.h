#pragma once

#include <simcore/Time.h>
#include <simcore/GeoAnchor.h>
#include <vsgraysim/spatial/Orientation.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <memory>
#include <string>

namespace simcore {
using vsgraysim::spatial::finiteBodyVector;
using vsgraysim::spatial::unitBodyQuat;
using vsgraysim::spatial::interpolateBodyRotation;
using vsgraysim::spatial::bodyHeading;
using vsgraysim::spatial::bodyAngularVelocity;


/// All vectors in the snapshot's anchored, right-handed Y-up frame.
/// Position and linear velocity refer to the model origin, not the body COM.
struct RigidState {
    TimePoint time = 0;
    glm::dvec3 position{0,0,0};
    glm::dquat orientation{1,0,0,0};
    glm::dvec3 velocity{0,0,0};
    glm::dvec3 angular_velocity{0,0,0}; // world-frame rad/s

    glm::dmat4 matrix() const { return glm::translate(glm::dmat4(1.),position) * glm::mat4_cast(orientation); }
    glm::dvec3 point(const glm::dvec3& local) const { return position + orientation * local; }
    glm::dvec3 pointVelocity(const glm::dvec3& local) const {
        return velocity + glm::cross(angular_velocity, orientation * local);
    }
};

/// Bounded interpolation history. Never extrapolates measurement truth.
class RigidStateHistory {
public:
    explicit RigidStateHistory(TimePoint horizon = 10 * nanosecondsPerSecond) : horizon_(horizon) {
        if (horizon <= 0) throw std::invalid_argument("truth history horizon must be positive");
    }
    void clear() { states_.clear(); }
    bool push(RigidState state) {
        if (state.time < 0 || !finiteBodyVector(state.position) || !finiteBodyVector(state.velocity) ||
            !finiteBodyVector(state.angular_velocity) || (!states_.empty() && state.time < states_.back().time)) return false;
        try { state.orientation = unitBodyQuat(state.orientation); } catch (const std::invalid_argument&) { return false; }
        if (!states_.empty() && state.time == states_.back().time) states_.back() = state;
        else states_.push_back(state);
        // Retain one bracketing sample before the horizon.
        while (states_.size() > 2 && states_[1].time < state.time - horizon_) states_.pop_front();
        return true;
    }
    bool sample(TimePoint time, RigidState& out) const {
        if (states_.empty() || time < states_.front().time || time > states_.back().time) return false;
        auto b = std::lower_bound(states_.begin(), states_.end(), time,
            [](const RigidState& s, TimePoint t) { return s.time < t; });
        if (b->time == time) { out = *b; return true; }
        const auto& a = *std::prev(b);
        const double h = toSeconds(b->time - a.time), u = double(time-a.time)/double(b->time-a.time);
        const double u2=u*u, u3=u2*u;
        RigidState result;
        result.time = time;
        result.position = a.position*(2*u3-3*u2+1) + a.velocity*(h*(u3-2*u2+u))
                        + b->position*(-2*u3+3*u2) + b->velocity*(h*(u3-u2));
        result.velocity = a.position*((6*u2-6*u)/h) + a.velocity*(3*u2-4*u+1)
                        + b->position*((-6*u2+6*u)/h) + b->velocity*(3*u2-2*u);
        result.orientation = interpolateBodyRotation(a.orientation, b->orientation, u);
        result.angular_velocity = a.angular_velocity*(1-u) + b->angular_velocity*u;
        out = result;
        return true;
    }
    std::size_t size() const { return states_.size(); }
private:
    TimePoint horizon_;
    std::deque<RigidState> states_;
};

/// Published immutable value; readers never retain pointers into mutable physics.
struct WorldSnapshot {
    TimePoint time = 0;
    uint64_t revision = 0;
    uint64_t surface_revision=0;
    geo::GeoAnchor anchor;
    std::string epoch_utc="2026-09-10T04:00:00Z";
    std::map<std::string, RigidState> bodies;
};
using WorldSnapshotPtr = std::shared_ptr<const WorldSnapshot>;

} // namespace simcore
