#pragma once
#include "db_hook.h"
#include "ui_hook.h"
#include "story_hook.h"
#include "graphics_hook.h"
#include "texture_hook.h"
#include "bundle_hook.h"

namespace Hooks {
    inline bool InstallAll() {
        bool db = DBHook::Install();
        bool ui = UIHook::Install();
        bool story = StoryHook::Install();
        bool gfx = GraphicsHook::Install();
        bool tex = TextureHook::Install();
        bool bundle = BundleHook::Install();
        return (db || ui || story || gfx || tex || bundle);
    }
}
