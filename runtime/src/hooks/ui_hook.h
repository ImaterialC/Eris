#pragma once

namespace eris::hooks::ui {
bool Install();
void SetStoryLabels(void* textLabel, void* nameLabel);
void ClearStoryLabels();
}  // namespace eris::hooks::ui
