#pragma once

#include "il2cpp/il2cpp_api.h"

#include <string_view>

namespace eris::hooks::monster {

// QA only. No hooks or per-dialog state until the Android startup gates pass.
void InstallProbe();
void PanelTick();
enum class Return { Translated, Miss, Disabled, AllocationFailed };
void ObserveReturn(std::string_view table, int id, int column,
                   const il2cpp::Il2CppString* value, Return outcome);

}  // namespace eris::hooks::monster
