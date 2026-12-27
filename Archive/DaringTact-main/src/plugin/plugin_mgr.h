#pragma once

#include <string>
#include <vector>
#include <mutex>
#include "daringtact_plugin.h"

struct PluginEntry {
    std::string filePath;
    std::string fileName;
    void* handle = nullptr;
    bool enabled = true;
    DaringTactPluginInfo info{};

    struct GuiTab {
        std::string name;
        void (*callback)(void* userdata) = nullptr;
        void* userdata = nullptr;
    };
    std::vector<GuiTab> guiTabs;
};

namespace PluginManager {
    void Init();
    void Update();
    void Shutdown();
    void Reload();

    size_t GetPluginCount();
    std::vector<std::string> GetPluginNames();
    const std::vector<PluginEntry>& GetPlugins();

    bool RegisterGuiTab(const char* tab_name, void (*callback)(void* userdata), void* userdata);

    // GUI Renderers
    void RenderImGui();
}
