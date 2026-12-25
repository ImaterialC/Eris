#include "core/config.h"
#include "data/pack_manifest.h"

#include <cassert>
#include <cstdio>
#include <string>

using namespace eris;

int main() {
    // 1. RuntimeConfig parsing, clamping, and round-trip serialization.
    config::RuntimeConfig cfg;
    std::string err;
    const std::string raw = R"({
        "fps_unlock": false,
        "target_fps": 144,
        "enable_story_translation": true,
        "dump_missing_strings": true,
        "allow_legacy_font_bundles": false,
        "log_level": "DEBUG"
    })";
    assert(config::ParseJson(raw, cfg, &err));
    assert(!cfg.fps_unlock);
    assert(cfg.target_fps == 60);  // clamped to [30, 60]
    assert(cfg.dump_missing_strings);
    assert(!cfg.allow_legacy_font_bundles);
    assert(cfg.log_level == "debug");

    const std::string outJson = config::SerializeJson(cfg);
    config::RuntimeConfig roundTrip;
    assert(config::ParseJson(outJson, roundTrip, &err));
    assert(roundTrip.fps_unlock == cfg.fps_unlock);
    assert(roundTrip.target_fps == 60);
    assert(roundTrip.dump_missing_strings == true);
    assert(roundTrip.log_level == "debug");

    // 2. Pack manifest parsing & semver compatibility gate.
    data::PackManifest manifest;
    const std::string packJson = R"({
        "name": "PriconneRe-TL English",
        "language": "en",
        "version": "1.2.3",
        "author": "ImaterialC",
        "upstream_commit": "abc123def456",
        "min_runtime_version": "0.1.0"
    })";
    assert(data::ParsePackManifest(packJson, manifest, "0.1.0", &err));
    assert(manifest.loaded);
    assert(manifest.pack_name == "PriconneRe-TL English");
    assert(manifest.language == "en");
    assert(manifest.author == "ImaterialC");
    assert(manifest.compatible);

    assert(data::IsRuntimeVersionCompatible("0.2.0", "0.1.5"));
    assert(data::IsRuntimeVersionCompatible("1.0.0", "0.9.9"));
    assert(!data::IsRuntimeVersionCompatible("0.1.0", "0.2.0"));

    // Invalid JSON rejected cleanly.
    assert(!data::ParsePackManifest("{broken", manifest, "0.1.0", &err));

    std::puts("[PASS] test_config_and_manifest");
    return 0;
}
