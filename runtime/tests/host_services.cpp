#include "platform/services.h"
#include "hook/hook_engine.h"
#include <filesystem>

namespace eris::platform {
std::string DefaultDirectory() { return (std::filesystem::temp_directory_path() / "Eris").string(); }
std::string NormalizeStorageAlias(std::string path) { return path; }
void SystemLog(log::Level, const char*) {}
void* FindSymbol(void*, const char*) { return nullptr; }
bool Executable(void*) { return false; }
size_t FunctionSpan(void*) { return 0; }
}

namespace eris::hook {
bool Init() { return true; }
bool Install(void*, void*, void**, const char*) { return false; }
bool Remove(void*) { return false; }
size_t InstalledCount() { return 0; }
const char* BackendName() { return "host"; }
}
