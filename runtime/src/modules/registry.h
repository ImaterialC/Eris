#pragma once

#include "core/config.h"
#include "modules/mod_ui_regex.h"
#include "modules/mod_unit_search_alias.h"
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
    void ConfigureSkill(const config::RuntimeConfig& cfg) {
        skill_ = !cfg.skill_valid ? Health::Invalid : !cfg.skill.enabled ? Health::Disabled :
                 available_.skill ? Health::Ready : Health::Unavailable;
    }
    Health SkillStatus() const { return skill_; }
    MonsterConfig& Monster() { return monster_; }
    Health MonsterStatus() const {
        if (!installed_) return Health::Uninstalled;
        if (!monster_.enabled) return Health::Disabled;
        return available_.monster ? Health::Ready : Health::Unavailable;
    }
    UiRegex& Regex() { return regex_; }
    UnitSearchAlias& Aliases() { return aliases_; }
    Health TextStatus(bool alias) const {
        if (!installed_) return Health::Uninstalled;
        if (!(alias ? aliases_.enabled : regex_.enabled)) return Health::Disabled;
        return (alias ? aliases_.bound && aliases_.Loaded() : regex_.Loaded())
            ? Health::Ready : Health::Unavailable;
    }
    void Reset();

private:
    UiRegex regex_;
    UnitSearchAlias aliases_;
    bool installed_ = false;
    Capabilities available_;
    StoryInstantAuto story_;
    MonsterConfig monster_;
    Health skill_ = Health::Uninstalled;
};
Registry& Builtins();
}  // namespace eris::modules
