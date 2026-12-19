#pragma once
// Engine adapter only. Qt/HTTP code can depend on EnvironmentControl.h alone.
#include <vsgraysim/environment/EnvironmentControl.h>
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/earth/VoxelOcean.h>

namespace vsgraysim::environment {
template<class World>
inline Host voxelEnvironmentHost(World& world,std::string sceneId,std::string instanceId) {
    auto read=[&world,sceneId=std::move(sceneId),instanceId=std::move(instanceId)] {
        const auto scene=world.snapshot();
        if(!scene)throw std::logic_error("Environment requires a loaded scene");
        Snapshot result;result.sceneId=sceneId;result.instanceId=instanceId;
        result.revision=scene->revision;result.tick=scene->tick;result.fixedStepSeconds=scene->fixedStep;
        result.paused=world.paused();result.utcOrigin=scene->utcOrigin;
        result.weather=scene->weather.encode();result.ocean=scene->ocean?scene->ocean->encode():Json(nullptr);
        return result;
    };
    return {read,[&world,read](const Json& commands,uint64_t revision,uint64_t tick) {
        const auto before=read();
        if(!before.paused||before.revision!=revision||before.tick!=tick)
            throw std::logic_error("Environment edit publication boundary changed");
        world.edit(commands,revision);
        return read();
    }};
}
}
