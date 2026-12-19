#pragma once
#include <vsgraysim/environment/EnvironmentControl.h>

namespace vsgraysim::environment {
// Offline authoring adapter; runtime hosts must read their live scene instead.
inline Snapshot readDocument(const Json& scene,std::string sceneId,std::string instanceId,
                             uint64_t revision=0,uint64_t tick=0) {
    if(!scene.is_object())throw Error("invalid_request","Scene document must be an object");
    Snapshot s;s.sceneId=std::move(sceneId);s.instanceId=std::move(instanceId);
    s.revision=revision;s.tick=tick;s.fixedStepSeconds=scene.value("fixed_step_seconds",.02);
    s.utcOrigin=scene.value("utc_origin",s.utcOrigin);s.weather=scene.value("weather",Json(nullptr));
    s.ocean=scene.value("ocean",Json(nullptr));
    describe(s);return s;
}

// A copy preserving every unrelated scene field. Existing scene storage owns
// atomic writing, undo/history, project revisions and publication.
inline Json editDocument(const Json& scene,const Json& commands) {
    auto result=scene;
    if(!commands.is_array())throw Error("invalid_request","Expected environment command array");
    for(const auto& c:commands) {
        if(c.at("kind")=="environment") {
            detail::keys(c,{"kind","utc_origin","weather"});
            if(c.contains("utc_origin"))result["utc_origin"]=detail::utc(c.at("utc_origin"));
            if(c.contains("weather"))result["weather"]=detail::normalizedWeather(c.at("weather"));
        } else if(c.at("kind")=="ocean") {
            detail::keys(c,{"kind","ocean"});result["ocean"]=c.at("ocean");
        } else throw Error("unsupported_operation","Only environment edits are accepted by this adapter");
    }
    return result;
}
}
