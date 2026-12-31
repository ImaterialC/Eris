#include "platform/services.h"
#include "core/config.h"
#include "modules/mod_ui_regex.h"
#include "modules/mod_unit_search_alias.h"

#include "core/logger.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "yyjson.h"

namespace eris::config {

namespace {

constexpr int32_t kMinFps = 30;
constexpr int32_t kMaxFps = 60;

std::mutex g_mutex;
RuntimeConfig g_current;
std::string g_preferredPrimary;
std::string g_preferredFallback;
std::string g_resolvedModDir;

bool IsDirectory(const std::string& path) {
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::is_directory(path, ec) && !ec;
}

bool EnsureDirectory(const std::string& path) {
    if (path.empty()) return false;
    if (IsDirectory(path)) return true;
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return IsDirectory(path);
}

constexpr auto readFlags = YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS;

// Refuse ambiguous owned fields without discarding unrelated modules.
bool Unique(yyjson_val* obj, const char* name) {
    size_t i, count;
    yyjson_val *key, *value;
    bool seen = false;
    yyjson_obj_foreach(obj, i, count, key, value) {
        if (yyjson_equals_str(key, name)) {
            if (seen) return false;
            seen = true;
        }
    }
    return true;
}

constexpr auto overrideKey = "texture_scope_overrides";

std::shared_ptr<const TextureOverrides> ReadOverrides(yyjson_val* root) {
    auto block = yyjson_obj_get(root,overrideKey);
    if (!block || !Unique(root,overrideKey) || !yyjson_is_obj(block)) return {};
    auto parsed = std::make_shared<TextureOverrides>();
    for (auto key : {"add","remove"}) {
        auto list = yyjson_obj_get(block,key);
        if (!Unique(block,key) || !yyjson_is_arr(list) || yyjson_arr_size(list)>256) return {};
        auto& target = std::string_view(key)=="add" ? parsed->add : parsed->remove;
        size_t i,n;
        yyjson_val* v;
        yyjson_arr_foreach(list,i,n,v) {
            if (!yyjson_is_str(v)) return {};
            std::string s(yyjson_get_str(v),yyjson_get_len(v));
            if (s.empty() || s.size()>256 || s.front()==' ' || s.back()==' ' || s=="." || s==".." ||
                s.find_first_of("/\\:*?[];")!=s.npos ||
                std::any_of(s.begin(),s.end(),[](unsigned char c){ return c<32 || c==127; }) ||
                std::find(parsed->add.begin(),parsed->add.end(),s)!=parsed->add.end() ||
                std::find(parsed->remove.begin(),parsed->remove.end(),s)!=parsed->remove.end()) return {};
            target.push_back(std::move(s));
        }
    }
    return parsed;
}

bool WriteOverrides(yyjson_mut_doc* doc, yyjson_mut_val* root, const TextureOverrides& value) {
    auto block = yyjson_mut_obj_get(root,overrideKey);
    if (!block) block = yyjson_mut_obj_add_obj(doc,root,overrideKey);
    if (!block) return false;
    for (auto key : {"add","remove"}) {
        auto list = yyjson_mut_arr(doc);
        if (!list || !yyjson_mut_obj_put(block,yyjson_mut_str(doc,key),list)) return false;
        for (auto& name : (std::string_view(key)=="add" ? value.add : value.remove))
            if (!yyjson_mut_arr_add_strcpy(doc,list,name.c_str())) return false;
    }
    return true;
}

bool ReadSwitch(yyjson_val* root, const char* id, bool& enabled) {
    auto block=yyjson_obj_get(root,"modules");
    auto obj=yyjson_obj_get(block,id);
    auto flag=yyjson_obj_get(obj,"enabled");
    bool valid=(!block || (yyjson_is_obj(block) && Unique(root,"modules"))) &&
               (!obj || (yyjson_is_obj(obj) && Unique(block,id))) &&
               (!flag || (yyjson_is_bool(flag) && Unique(obj,"enabled")));
    enabled=valid && (!flag || yyjson_is_true(flag));
    return valid;
}

bool WriteSwitch(yyjson_mut_doc* doc, yyjson_mut_val* root, const char* id, bool enabled) {
    auto block=yyjson_mut_obj_get(root,"modules");
    if (!block) block=yyjson_mut_obj_add_obj(doc,root,"modules");
    if (!block) return false;
    auto obj=yyjson_mut_obj_get(block,id);
    if (!obj) obj=yyjson_mut_obj_add_obj(doc,block,id);
    return obj && yyjson_mut_obj_put(obj,yyjson_mut_str(doc,"enabled"),yyjson_mut_bool(doc,enabled));
}

bool ReadMonster(yyjson_val* root, modules::MonsterConfig& out) {
    out = {};
    auto block = yyjson_obj_get(root, "modules");
    if (!block) return true;
    auto obj = yyjson_obj_get(block, modules::MonsterId);
    if (!yyjson_is_obj(block) || !Unique(root, "modules") ||
        (obj && (!yyjson_is_obj(obj) || !Unique(block, modules::MonsterId)))) {
        out.enabled = false;
        return false;
    }
    if (!obj) return true;
    if (auto flag = yyjson_obj_get(obj, "enabled")) {
        out.enabled = Unique(obj, "enabled") && yyjson_is_true(flag);
        if (!yyjson_is_bool(flag) || !Unique(obj, "enabled")) return false;
    }
    if (auto v = yyjson_obj_get(obj, "shadow_bullet_symbol")) {
        if (!yyjson_is_str(v) || !Unique(obj, "shadow_bullet_symbol")) return false;
        auto s = modules::monster::NormalizeSymbol({yyjson_get_str(v), yyjson_get_len(v)});
        if (s.empty()) return false;
        out.shadow_bullet_symbol = std::move(s);
    }
    return true;
}

bool WriteMonster(yyjson_mut_doc* doc, yyjson_mut_val* root, const modules::MonsterConfig& cfg) {
    auto block = yyjson_mut_obj_get(root, "modules");
    if (!block) block = yyjson_mut_obj_add_obj(doc, root, "modules");
    auto obj = yyjson_mut_obj_get(block, modules::MonsterId);
    if (!obj) obj = yyjson_mut_obj_add_obj(doc, block, modules::MonsterId);
    return obj && yyjson_mut_obj_put(obj, yyjson_mut_str(doc, "enabled"), yyjson_mut_bool(doc, cfg.enabled)) &&
           yyjson_mut_obj_put(obj, yyjson_mut_str(doc, "shadow_bullet_symbol"),
                              yyjson_mut_strcpy(doc, cfg.shadow_bullet_symbol.c_str()));
}

bool ReadStory(yyjson_val* root, modules::StoryConfig& out) {
    out = {};
    auto block = yyjson_obj_get(root, "modules");
    if (!block) return true;
    if (!yyjson_is_obj(block) || !Unique(root, "modules")) return false;
    auto obj = yyjson_obj_get(block, modules::StoryId);
    if (!obj) return true;
    if (!yyjson_is_obj(obj) || !Unique(block, modules::StoryId)) return false;

    modules::StoryConfig cfg;
    auto flag = [&](const char* key, bool& field) {
        auto v = yyjson_obj_get(obj, key);
        if (!v) return true;
        if (!yyjson_is_bool(v) || !Unique(obj, key)) return false;
        field = yyjson_get_bool(v);
        return true;
    };
    if (!flag("enabled", cfg.enabled) || !flag("instant_text_reveal", cfg.instant_text_reveal))
        return false;
    for (auto t : modules::Timings) {
        auto v = yyjson_obj_get(obj, t.key);
        if (!v) continue;
        if (!yyjson_is_uint(v) || yyjson_get_uint(v) > static_cast<uint64_t>(t.max) ||
            !Unique(obj, t.key)) return false;
        cfg.*t.field = static_cast<int>(yyjson_get_uint(v));
    }
    if (!modules::Valid(cfg)) return false;
    out = cfg;
    return true;
}

bool WriteStory(yyjson_mut_doc* doc, yyjson_mut_val* root, const modules::StoryConfig& cfg) {
    auto object = [&](yyjson_mut_val* parent, const char* key) {
        auto existing = yyjson_mut_obj_get(parent, key);
        return existing ? existing : yyjson_mut_obj_add_obj(doc, parent, key);
    };
    auto obj = object(object(root, "modules"), modules::StoryId);
    auto set = [&](const char* name, yyjson_mut_val* val) {
        return val && yyjson_mut_obj_put(obj, yyjson_mut_str(doc, name), val);
    };
    if (!set("enabled", yyjson_mut_bool(doc, cfg.enabled)) ||
        !set("instant_text_reveal", yyjson_mut_bool(doc, cfg.instant_text_reveal))) return false;
    for (auto t : modules::Timings)
        if (!set(t.key, yyjson_mut_int(doc, cfg.*t.field))) return false;
    return true;
}

void ReadBool(yyjson_val* root, const char* key, bool& target) {
    yyjson_val* v = yyjson_obj_get(root, key);
    if (v && yyjson_is_bool(v)) {
        target = yyjson_get_bool(v);
    } else if (v && yyjson_is_int(v)) {
        target = yyjson_get_sint(v) != 0;
    }
}

void ReadInt(yyjson_val* root, const char* key, int32_t& target) {
    yyjson_val* v = yyjson_obj_get(root, key);
    if (v && yyjson_is_int(v)) {
        target = static_cast<int32_t>(yyjson_get_sint(v));
    }
}

void ReadString(yyjson_val* root, const char* key, std::string& target) {
    yyjson_val* v = yyjson_obj_get(root, key);
    if (v && yyjson_is_str(v)) {
        const char* s = yyjson_get_str(v);
        if (s) target.assign(s, yyjson_get_len(v));
    }
}

std::string NormalizeLogLevel(std::string level) {
    return log::LevelToString(log::ParseLevel(level)) == std::string("DEBUG") ? "debug"
         : log::LevelToString(log::ParseLevel(level)) == std::string("WARN")  ? "warn"
         : log::LevelToString(log::ParseLevel(level)) == std::string("ERROR") ? "error"
                                                                              : "info";
}

}  // namespace

RuntimeConfig& Current() {
    return g_current;
}

RuntimeConfig Snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_current;
}

void SetCurrent(const RuntimeConfig& cfg) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_current = cfg;
    g_current.target_fps = std::clamp(g_current.target_fps, kMinFps, kMaxFps);
    g_current.log_level = NormalizeLogLevel(g_current.log_level);
    log::SetLevel(log::ParseLevel(g_current.log_level));
}

void SetPreferredPaths(const std::string& primaryDir, const std::string& fallbackDir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_resolvedModDir.empty()) {
        log::Warn("[Config] SetPreferredPaths ignored after storage already resolved ('%s').",
                  g_resolvedModDir.c_str());
        return;
    }
    g_preferredPrimary = primaryDir;
    g_preferredFallback = fallbackDir;
}

std::string ResolveModDirectory() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_resolvedModDir.empty()) {
        return g_resolvedModDir;
    }

    // 1. Explicitly injected paths (ErisBootstrap / eris_configure_paths).
    if (!g_preferredPrimary.empty() && EnsureDirectory(g_preferredPrimary)) {
        g_resolvedModDir = g_preferredPrimary;
        return g_resolvedModDir;
    }
    if (!g_preferredFallback.empty() && EnsureDirectory(g_preferredFallback)) {
        g_resolvedModDir = g_preferredFallback;
        return g_resolvedModDir;
    }

    g_resolvedModDir = platform::DefaultDirectory();
    return g_resolvedModDir;
}

std::string GetModDirectory() {
    return ResolveModDirectory();
}

std::string GetTranslationsDirectory() {
    return GetModDirectory() + "/translations";
}

std::string GetDumpsDirectory() {
    return GetModDirectory() + "/Dumps";
}

void ResetForTesting(const std::string& modDir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_current = RuntimeConfig{};
    g_preferredPrimary.clear();
    g_preferredFallback.clear();
    g_resolvedModDir = modDir;
}

bool ParseJson(const std::string& jsonText, RuntimeConfig& outCfg, std::string* outError) {
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(jsonText.data()),
        jsonText.size(),
        readFlags | YYJSON_READ_BIGNUM_AS_RAW,
        nullptr,
        &err);
    if (!doc) {
        if (outError) {
            *outError = err.msg ? err.msg : "Invalid JSON";
        }
        return false;
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) {
            *outError = "Root JSON value must be an object";
        }
        return false;
    }

    RuntimeConfig cfg = outCfg;
    cfg.original_json = std::make_shared<const std::string>(jsonText);
    cfg.textureOverrides = ReadOverrides(root);
    cfg.skill_valid = ReadSwitch(root, modules::SkillId, cfg.skill.enabled);
    cfg.ui_regex_valid = ReadSwitch(root,modules::RegexId,cfg.ui_regex);
    cfg.unit_search_alias_valid = ReadSwitch(root,modules::AliasId,cfg.unit_search_alias);
    cfg.monster_valid = ReadMonster(root, cfg.monster);
    if (!cfg.monster_valid) log::Warn("[Config] Invalid monster setting preserved, using safe defaults.");
    cfg.story_valid = ReadStory(root, cfg.story);
    if (!cfg.story_valid) log::Warn("[Config] Invalid %s, disabled and preserved.", modules::StoryId);
    ReadBool(root, "fps_unlock", cfg.fps_unlock);
    ReadInt(root, "target_fps", cfg.target_fps);
    cfg.target_fps = std::clamp(cfg.target_fps, kMinFps, kMaxFps);

    ReadBool(root, "enable_master_translation", cfg.enable_master_translation);
    ReadBool(root, "enable_ui_translation", cfg.enable_ui_translation);
    ReadBool(root, "enable_story_translation", cfg.enable_story_translation);
    ReadBool(root, "enable_story_bundle_swap", cfg.enable_story_bundle_swap);
    ReadBool(root, "enable_remote_textures", cfg.enable_remote_textures);
    ReadBool(root, "enable_texture_replacement", cfg.enable_texture_replacement);
    ReadBool(root, "enable_custom_font", cfg.enable_custom_font);
    ReadBool(root, "enable_text_settings", cfg.enable_text_settings);
    ReadBool(root, "enable_bundle_redirection", cfg.enable_bundle_redirection);

    ReadBool(root, "dump_missing_strings", cfg.dump_missing_strings);
    ReadBool(root, "allow_legacy_font_bundles", cfg.allow_legacy_font_bundles);
    ReadString(root, "log_level", cfg.log_level);
    cfg.log_level = NormalizeLogLevel(cfg.log_level);

    yyjson_doc_free(doc);
    outCfg = std::move(cfg);
    return true;
}

std::string SerializeJson(const RuntimeConfig& cfg) {
    // Raw numbers preserve precision even for unknown future fields.
    const auto& original = cfg.original_json;
    auto input = yyjson_read(original ? original->data() : "{}", original ? original->size() : 2,
                             readFlags | YYJSON_READ_NUMBER_AS_RAW);
    if (!input) return {};
    auto doc = yyjson_doc_mut_copy(input, nullptr);
    yyjson_doc_free(input);
    if (!doc) return {};
    auto root = yyjson_mut_doc_get_root(doc);
    if ((cfg.textureOverrides && !WriteOverrides(doc,root,*cfg.textureOverrides)) ||
        (cfg.story_valid && !WriteStory(doc, root, cfg.story)) ||
        (cfg.skill_valid && !WriteSwitch(doc, root, modules::SkillId, cfg.skill.enabled)) ||
        (cfg.ui_regex_valid && !WriteSwitch(doc,root,modules::RegexId,cfg.ui_regex)) ||
        (cfg.unit_search_alias_valid && !WriteSwitch(doc,root,modules::AliasId,cfg.unit_search_alias)) ||
        (cfg.monster_valid && !WriteMonster(doc, root, cfg.monster))) {
        yyjson_mut_doc_free(doc);
        return {};
    }

    const int32_t clampedFps = std::clamp(cfg.target_fps, kMinFps, kMaxFps);
    const std::string normLevel = NormalizeLogLevel(cfg.log_level);

    auto set = [&](const char* key, yyjson_mut_val* value) {
        return value && yyjson_mut_obj_put(root, yyjson_mut_str(doc, key), value);
    };
    if (!set("fps_unlock", yyjson_mut_bool(doc, cfg.fps_unlock)) ||
        !set("target_fps", yyjson_mut_int(doc, clampedFps)) ||
        !set("enable_master_translation", yyjson_mut_bool(doc, cfg.enable_master_translation)) ||
        !set("enable_ui_translation", yyjson_mut_bool(doc, cfg.enable_ui_translation)) ||
        !set("enable_story_translation", yyjson_mut_bool(doc, cfg.enable_story_translation)) ||
        !set("enable_story_bundle_swap", yyjson_mut_bool(doc, cfg.enable_story_bundle_swap)) ||
        !set("enable_remote_textures", yyjson_mut_bool(doc, cfg.enable_remote_textures)) ||
        !set("enable_texture_replacement", yyjson_mut_bool(doc, cfg.enable_texture_replacement)) ||
        !set("enable_custom_font", yyjson_mut_bool(doc, cfg.enable_custom_font)) ||
        !set("enable_text_settings", yyjson_mut_bool(doc, cfg.enable_text_settings)) ||
        !set("enable_bundle_redirection", yyjson_mut_bool(doc, cfg.enable_bundle_redirection)) ||
        !set("dump_missing_strings", yyjson_mut_bool(doc, cfg.dump_missing_strings)) ||
        !set("allow_legacy_font_bundles", yyjson_mut_bool(doc, cfg.allow_legacy_font_bundles)) ||
        !set("log_level", yyjson_mut_strn(doc, normLevel.data(), normLevel.size()))) {
        yyjson_mut_doc_free(doc);
        return {};
    }

    size_t len = 0;
    char* json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES | YYJSON_WRITE_NEWLINE_AT_END, &len);
    std::string out = json ? std::string(json, len) : "";
    if (json) std::free(json);
    yyjson_mut_doc_free(doc);
    return out;
}

bool Load() {
    std::string path = GetModDirectory() + "/config.json";
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) && !ec) Save();
        return false;
    }

    std::ostringstream ss;
    ss << file.rdbuf();
    RuntimeConfig parsed;
    std::string err;
    if (!ParseJson(ss.str(), parsed, &err)) {
        log::Warn("[Config] Failed to parse '%s': %s. Using defaults.", path.c_str(), err.c_str());
        SetCurrent(RuntimeConfig{});
        return false;
    }

    SetCurrent(parsed);
    log::Info("[Config] Loaded '%s' (fps_unlock=%d, target_fps=%d, log_level=%s, dump_missing=%d, allow_legacy_fonts=%d)",
              path.c_str(), parsed.fps_unlock ? 1 : 0, parsed.target_fps,
              parsed.log_level.c_str(), parsed.dump_missing_strings ? 1 : 0,
              parsed.allow_legacy_font_bundles ? 1 : 0);
    return true;
}

bool Save() {
    std::string dir = GetModDirectory();
    EnsureDirectory(dir);
    std::string path = dir + "/config.json";

    std::string text;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_current.target_fps = std::clamp(g_current.target_fps, kMinFps, kMaxFps);
        g_current.log_level = NormalizeLogLevel(g_current.log_level);
        text = SerializeJson(g_current);
    }

    if (text.empty()) return false;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        log::Warn("[Config] Failed to write '%s'.", path.c_str());
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return file.good();
}

}  // namespace eris::config
