#pragma once

#include "core/config.h"
#include "modules/mod_story_instant_auto.h"

namespace eris::modules {

// Built-ins own policy only. Hook installation and managed lifetimes stay in hooks/.
class Registry {
public:
    bool Install(Capabilities available, const config::RuntimeConfig& config);
    void ApplyConfig(const config::RuntimeConfig& config);
    Health Status(std::string_view id) const;
    StoryInstantAuto& Story() { return story_; }
    const StoryInstantAuto& Story() const { return story_; }
    void Reset();

private:
    bool installed_ = false;
    Capabilities available_;
    StoryInstantAuto story_;
};
}  // namespace eris::modules
