#pragma once

namespace eris::hooks::graphics {
bool Install(bool applyImmediately = true);
bool IsInBattle();
void Apply();
void MaintainMenuFps();
}  // namespace eris::hooks::graphics
