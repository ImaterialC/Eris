#pragma once

#include "data/text_settings.h"

#include <functional>

namespace eris::hooks::ui {
bool Install();
bool TranslateSkill(const std::string& key, std::string& translated);
struct DetailRow {
    data::TextSetting setting;
    void* face = nullptr;
    void* stock = nullptr;
    unsigned generation = 0;
    int nativeSize = 0, fontStyle = 0;
    float nativeX = 0, nativeY = 0;
    const char* role = "stock";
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
struct RowResult {
    int finalSize = 0;
    float printedWidth = 0;
    bool superseded = false;
};

// Guard only this label. A nested rebind invalidates the older transaction.
class LabelScope {
public:
    explicit LabelScope(void* label, bool rebind = false);
    ~LabelScope();
    LabelScope(const LabelScope&) = delete;
    bool Current() const;
    static bool Guarded(void* label);
private:
    LabelScope* previous;
    void* label;
    void* identity;
    bool current = true;
};
void* OriginalFace(void* label);
void ReleaseDetailRow(void* label);
RowResult CommitDetailRow(void* label, const LabelScope& scope, const std::string& expected,
                          const DetailRow& style, const std::function<bool()>& owns);
void SetStoryLabels(void* textLabel, void* nameLabel);
void ClearStoryLabels();
}  // namespace eris::hooks::ui
