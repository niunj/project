#pragma once
#include "StationFields.h"
#include <vsgraysim/spatial/Orientation.h>
#include <algorithm>

namespace vsgraysim::stations {
struct Body {
    glm::dvec3 velocity;
    glm::dquat orientation;
};
struct Environment {
    glm::dvec3 wind{};
    double altitudeM=0;
};
inline double approach(double from,double to,double limit){return from+std::clamp(to-from,-limit,limit);}

// One immutable model per type. All mutable state belongs to the world,
// even with several vehicles of the same type or a restored checkpoint.
struct DriveModel {
    const char* revision;
    const char* station;
    double courseLimit, climbLimit;
    DriveModel(const char* id,const char* type,double speed,double climb=0)
        :revision(id),station(type),courseLimit(speed),climbLimit(climb){}
    virtual ~DriveModel()=default;
    virtual Json fields() const=0;
    // Update body in place and return integrated local displacement (metres).
    virtual glm::dvec3 advance(Body&,Json&,const Json&,double,const Environment&)const=0;
protected:
    template<class F> static glm::dvec3 integrate(Body& b,double dt,F step){
        if(!std::isfinite(dt)||dt<=0||dt>10.)throw std::invalid_argument("invalid drive interval");
        const auto count=std::max(1,int(std::ceil(dt/.005)));
        const double h=dt/count;
        glm::dvec3 delta{};
        for(int i=0;i<count;++i){
            const auto previous=b.velocity;
            step(h);
            delta+=(previous+b.velocity)*(.5*h);
        }
        if(!spatial::finiteBodyVector(delta))throw std::runtime_error("nonfinite vehicle motion");
        return delta;
    }
};
}
