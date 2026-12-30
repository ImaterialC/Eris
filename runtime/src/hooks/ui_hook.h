#pragma once

#include "data/text_settings.h"

namespace eris::hooks::ui {
bool Install();
struct MonsterRow {
    data::TextSetting setting;
    bool stockFont = true;
};
std::string HierarchyPath(void* label);
bool CanPositionRows();
bool DetailPositionValid(void* label);
void BindMonsterRow(void* label, const std::string& value, const MonsterRow* style);
void FinishMonsterRow(void* label, bool active);
void SetStoryLabels(void* textLabel, void* nameLabel);
void ClearStoryLabels();
}  // namespace eris::hooks::ui
