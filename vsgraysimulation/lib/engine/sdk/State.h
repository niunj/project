#pragma once
#include <vsgraysim/engine/WorldSession.h>
#include <vsgraysim/engine/World.h>
#include <vsgraysim/world/WorldRuntime.h>
#include <stdexcept>
#include <mutex>

namespace vsgraysim::engine {struct ViewCache;}
namespace vsgraysim::sdk {
void configureSurveyData();
struct Environment {
    std::string catalog;
    engine::Json sky,clouds,ocean;
};
struct WorldViews {
    std::shared_ptr<const Environment> environment;
    std::once_flag initializeCache;
    std::shared_ptr<engine::ViewCache> cache;
};
BusinessFrame describeBusiness(const world::ReadFrame&,Version);
struct World::State {
    std::unique_ptr<engine::IWorldSession> session=engine::createWorld();
    nature::Landscape layers;
    std::vector<water::Impact> impacts;
    std::shared_ptr<const world::WorldRuntime> stream;
    world::ReadFrame pinned;
    // Owner-thread presentation cache. The physics producer never sees this.
    std::shared_ptr<WorldViews> views=std::make_shared<WorldViews>();
    world::ReadFrame current() const {return stream?stream->read():pinned;}
    engine::Snapshot read() const {
        const auto p=current();
        auto snapshot=p?p->frame->scene:session->snapshot();
        if(!snapshot)throw std::logic_error("open a world first");
        return snapshot;
    }
    void requireLocal() const {
        if(stream||pinned)throw std::logic_error("simulation observers are read-only");
    }
    void writable(std::uint64_t revision) const {
        requireLocal();
        if(!session->paused()||read()->revision!=revision)
            throw std::logic_error("expected a paused local world with a matching revision");
    }
};
}
