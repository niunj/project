#pragma once
#include "native_voxel_view_assets.h"

#include <iomanip>
#include <vector>

namespace vsgraysim::capture {

// Presentation keyframes from an animation package. Coordinates are in the
// current scene chart. The model file is local-space, without authored terrain.
struct NativeDisplaySample {
    double time;
    render::NativeMatrix pose;
    std::vector<std::array<float,16>> media;
};

struct NativeDisplayTrack {
    render::NativeVoxelScene model;
    bool waterHull=false;
    std::vector<NativeDisplaySample> samples;

    void append(render::NativeVoxelScene& scene, render::NativeVoxelView& view,
                const render::NativeVec3& wind) const {
        if(scene.timeSeconds<samples.front().time-1.e-6 || scene.timeSeconds>samples.back().time+1.e-6)return;
        const auto sample=std::lower_bound(samples.begin(),samples.end(),scene.timeSeconds-1.e-6,
            [](const NativeDisplaySample& s,double t){return s.time<t;});
        if(sample==samples.end()||std::abs(sample->time-scene.timeSeconds)>1.e-6)
            throw std::invalid_argument("display and camera samples are not synchronized");
        if(view.exhaustMedia.size()+sample->media.size()>16)
            throw std::invalid_argument("too many display media in one frame");
        if(waterHull&&scene.ocean&&!model.solids.empty()&&samples.size()>1) {
            auto a=sample==samples.begin()?sample:sample-1;
            auto b=sample+1==samples.end()?sample:sample+1;
            const auto& m=sample->pose;
            auto& solid=model.solids.front();
            auto velocity=[&](int i){return float((b->pose[i]-a->pose[i])/(b->time-a->time));};
            scene.ocean->hulls.push_back({std::hash<std::string>{}(solid.object),{m[12],m[14]},{m[8],m[10]},
                {velocity(12),velocity(14)},solid.dimensions[2]*solid.cellSize,solid.dimensions[0]*solid.cellSize,
                scene.ocean->meanHeightM-m[13]-solid.origin[1]});
        }
        auto instance=model;
        instance.anchor=scene.anchor;
        for(auto& draw:instance.draws)draw.pose=render::multiplyNativeMatrices(sample->pose,draw.pose);
        for(auto& solid:instance.solids)solid.pose=render::multiplyNativeMatrices(sample->pose,solid.pose);
        appendObjectOverlay(scene,std::move(instance));
        for(auto medium:sample->media) {
            // Optional display smoke payload: endpoint ages in seconds, flag in w.
            if(medium[11]<0 && medium[15]==1.f) {
                const auto travel=[](float age){return age+.28f*std::expm1(-age/.28f);};
                const float start=travel(medium[13]),end=travel(medium[14]);
                float lengthSquared=0.f;
                for(int j=0;j<3;++j) {
                    medium[j]+=wind[j]*start;
                    medium[4+j]=medium[4+j]*medium[7]+wind[j]*(end-start);
                    lengthSquared+=medium[4+j]*medium[4+j];
                }
                medium[7]=std::sqrt(lengthSquared);
                if(medium[7]<1.e-5f)continue;
                for(int j=0;j<3;++j)medium[4+j]/=medium[7];
            }
            view.exhaustMedia.push_back(medium);
        }
    }
};

inline NativeDisplayTrack readNativeDisplayTrack(const std::filesystem::path& path) {
    std::ifstream input(path);
    std::string version,archive,object;
    if(!(input>>version>>std::quoted(archive)>>std::quoted(object))||version!="native-display-track-v1"||object.empty())
        throw std::invalid_argument("invalid display track header");
    NativeDisplayTrack track;
    track.model=render::readNativeVoxelScene(path.parent_path()/archive);
    if(track.model.ocean || (track.model.draws.empty() && track.model.solids.empty()))
        throw std::invalid_argument("display track requires a model");
    auto name=[&](auto& item){
        if(item.terrain)throw std::invalid_argument("display track requires a local-space model");
        item.object=object;
    };
    for(auto& item:track.model.draws)name(item);
    for(auto& item:track.model.solids)name(item);
    auto values=[&](auto& row){
        for(auto& v:row)if(!(input>>v)||!std::isfinite(v))throw std::invalid_argument("invalid display sample value");
    };
    while(input>>std::ws && input.peek()!=std::char_traits<char>::eof()) {
        NativeDisplaySample sample{};
        unsigned count=0;
        if(!(input>>sample.time)||!std::isfinite(sample.time)||
           (!track.samples.empty()&&sample.time<=track.samples.back().time))
            throw std::invalid_argument("invalid display track time");
        values(sample.pose);
        if(!(input>>count)||count>16)throw std::invalid_argument("invalid display medium count");
        sample.media.resize(count);
        for(auto& medium:sample.media)values(medium);
        track.samples.push_back(std::move(sample));
    }
    if(input.bad()||track.samples.empty())throw std::invalid_argument("incomplete display track");
    return track;
}
}
