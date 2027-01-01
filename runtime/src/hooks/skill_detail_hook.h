#pragma once

namespace eris::hooks::skill {
void Install();
bool Installed();
bool IsDetailLabel(void* label);
void PanelTick();
}  // namespace eris::hooks::skill
