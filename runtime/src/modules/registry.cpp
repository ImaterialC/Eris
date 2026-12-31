#include "modules/registry.h"
#include "core/logger.h"

namespace eris::modules {
namespace {
void ConfigureStory(Registry& registry, const config::RuntimeConfig& config, Capabilities available) {
    const auto& s = config.story;
    registry.Story().ApplyConfig(s, config.story_valid, available);
    auto active = registry.Story().Active();
    log::Info("[Modules] %s enabled=%d reveal=%d timer=%d base=%d per_char=%d min=%d max=%d pad=%d timeout=%d",
              StoryId, s.enabled, active.reveal, active.timer, s.auto_base_wait_ms, s.auto_ms_per_char,
              s.auto_min_wait_ms, s.auto_max_wait_ms, s.auto_post_voice_pad_ms, s.auto_voice_timeout_ms);
    if (registry.Story().Status() == Health::Invalid) log::Warn("[Modules] Invalid story settings, using stock behavior");
    else if (s.enabled && (!active.timer || (s.instant_text_reveal && !active.reveal)))
        log::Warn("[Modules] Missing story bindings, stock fallback for unavailable capabilities");
}

struct Builtin {
    std::string_view id;
    void (*configure)(Registry&, const config::RuntimeConfig&, Capabilities);
    Health (*status)(const Registry&);
    void (*reset)(Registry&);
};
constexpr Builtin builtins[] = {
    {RegexId, [](Registry& r, const config::RuntimeConfig& c, Capabilities) {
         r.Regex().enabled = c.ui_regex && c.ui_regex_valid;
     }, [](const Registry& r) { return r.TextStatus(false); },
     [](Registry& r) { r.Regex().Reset(); }},
    {AliasId, [](Registry& r, const config::RuntimeConfig& c, Capabilities) {
         r.Aliases().enabled = c.unit_search_alias && c.unit_search_alias_valid;
     }, [](const Registry& r) { return r.TextStatus(true); }, [](Registry&) {}},
    {SkillId, [](Registry& r, const config::RuntimeConfig& c, Capabilities) { r.ConfigureSkill(c); },
     [](const Registry& r) { return r.SkillStatus(); }, [](Registry&) {}},
    {MonsterId, [](Registry& r, const config::RuntimeConfig& c, Capabilities) {
         r.Monster() = c.monster;
         log::Info("[Modules] %s enabled=%d ready=%d", MonsterId, c.monster.enabled,
                   r.MonsterStatus() == Health::Ready);
     },
     [](const Registry& r) { return r.MonsterStatus(); },
     [](Registry&) {}},  // Stateless policy. Plate bindings belong to the UI hooks.
    {StoryInstantAuto::id, ConfigureStory,
     [](const Registry& r) { return r.Story().Status(); },
     [](Registry& r) { r.Story().Reset(); }},
};

static_assert([] {
    for (const auto& a : builtins)
        for (const auto& b : builtins)
            if (a.id.empty() || (&a != &b && a.id == b.id)) return false;
    return true;
}(), "Built-in module IDs must be unique and non-empty");
}  // namespace

Registry& Builtins() {
    static Registry registry;
    return registry;
}

bool Registry::Install(Capabilities available, const config::RuntimeConfig& config) {
    if (installed_) return false;
    available_ = available;
    installed_ = true;
    ApplyConfig(config);
    return true;
}

void Registry::ApplyConfig(const config::RuntimeConfig& config) {
    if (!installed_) return;
    for (const auto& entry : builtins) entry.configure(*this,config,available_);
}

void Registry::Reset() {
    for (const auto& entry : builtins) entry.reset(*this);
}

Health Registry::Status(std::string_view id) const {
    for (const auto& entry : builtins)
        if (entry.id == id) return entry.status(*this);
    return Health::Uninstalled;
}
}  // namespace eris::modules
