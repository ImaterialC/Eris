/**
 * DaringTact Example Plugin
 *
 * Demonstrates:
 *  - C ABI Plugin initialization and metadata registration
 *  - Lifecycle callbacks (on_update, on_gui, on_unload)
 *  - Il2Cpp class and method lookup
 *  - Detour function hooking
 *  - Custom ImGui GUI tab registration
 *  - High-level C++ helper usage via daringtact_plugin.hpp
 */

#define DARINGTACT_PLUGIN_EXPORT
#include "daringtact_plugin.hpp"

static uint32_t g_frameCount = 0;

// Example state
static bool g_exampleFeatureEnabled = true;

// ----------------------------------------------------------------------------
// Custom GUI Tab Callback (Windows ImGui)
// ----------------------------------------------------------------------------
static void DrawCustomTab(void* userdata) {
    (void)userdata;
    // Plugins can use DaringTact::Log or draw custom ImGui widgets
}

// ----------------------------------------------------------------------------
// Lifecycle Callbacks
// ----------------------------------------------------------------------------
static void Plugin_OnUpdate(void) {
    g_frameCount++;
    if (g_frameCount % 600 == 0) { // Heartbeat every ~10 seconds at 60fps
        DaringTact::Log("[ExamplePlugin] Frame update heartbeat #%u (Enabled: %s)",
                        g_frameCount, g_exampleFeatureEnabled ? "YES" : "NO");
    }
}

static void Plugin_OnGui(void) {
    // Called inside DaringTact's ImGui overlay on Windows inside the Plugins tab
}

static void Plugin_OnUnload(void) {
    DaringTact::Log("[ExamplePlugin] Plugin is unloading, cleaning up resources...");
}

// ----------------------------------------------------------------------------
// Exported Plugin Entry Point
// ----------------------------------------------------------------------------
extern "C" DTP_API bool daringtact_plugin_init(const DaringTactApi* api, DaringTactPluginInfo* out_info) {
    if (!api || !out_info) {
        return false;
    }

    // Verify API version compatibility
    if (api->api_version != DARINGTACT_PLUGIN_API_VERSION) {
        return false;
    }

    // Initialize C++ wrapper helpers
    DaringTact::Init(api);

    // Populate plugin metadata
    out_info->struct_size = sizeof(DaringTactPluginInfo);
    out_info->name = "Example Plugin";
    out_info->version = "1.0.0";
    out_info->author = "HachiFridge Team";
    out_info->description = "Demonstration plugin showing DaringTact's C-ABI and C++ plugin API.";

    // Register lifecycle callbacks
    out_info->on_update = Plugin_OnUpdate;
    out_info->on_gui = Plugin_OnGui;
    out_info->on_unload = Plugin_OnUnload;

    // Log initialization message
    DaringTact::Log("[ExamplePlugin] Initialized successfully in directory: %s", DaringTact::GetModDirectory().c_str());

    // Example: Resolve an Il2Cpp class
    Il2CppClass* storyMgrClass = DaringTact::GetClass("Assembly-CSharp.dll", "Elements", "StoryManager");
    if (storyMgrClass) {
        DaringTact::Log("[ExamplePlugin] Successfully resolved Elements.StoryManager class!");
    }

    // Register a custom tab in the DaringTact menu
    DaringTact::RegisterGuiTab("Example Controls", DrawCustomTab, nullptr);

    return true;
}
