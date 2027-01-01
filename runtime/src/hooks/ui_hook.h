#pragma once

#include "data/text_settings.h"

namespace eris::hooks::ui {
bool Install();
bool TranslateSkill(const std::string& key, std::string& translated);
struct DetailRow {
    data::TextSetting setting;
    bool stockFont = true;
    bool skill = false;
    int measuredWidth = 0;
};
class ScopedConstTextSuppression {
public:
    ScopedConstTextSuppression();
    ~ScopedConstTextSuppression();
    ScopedConstTextSuppression(const ScopedConstTextSuppression&) = delete;
    ScopedConstTextSuppression& operator=(const ScopedConstTextSuppression&) = delete;
};
std::string HierarchyPath(void* label);
bool CanPositionRows();
bool DetailPositionValid(void* label);
void BindDetailRow(void* label, const std::string& value, const DetailRow* style);
void FinishDetailRow(void* label, bool active);
void SetStoryLabels(void* textLabel, void* nameLabel);
void ClearStoryLabels();
}  // namespace eris::hooks::ui
