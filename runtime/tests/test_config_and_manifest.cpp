#include "core/boot_policy.h"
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

    assert(roundTrip.story_valid && !roundTrip.story.enabled);
    assert(config::ParseJson(R"({
        "future": 12345678901234567890123456789,
        "modules": {"other":{"opaque":[null,"preserved"]},
            "mod_story_instant_auto":{"enabled":true,"instant_text_reveal":false,
                "auto_ms_per_char":60,"option":"untouched"}}
    })",cfg));
    assert(cfg.story_valid && cfg.story.enabled && !cfg.story.instant_text_reveal);
    assert(cfg.story.auto_ms_per_char == 60 && cfg.story.auto_min_wait_ms == 1000);
    cfg.story.auto_base_wait_ms = 0;
    auto merged = config::SerializeJson(cfg);
    for (auto value : {"12345678901234567890123456789","other","preserved","untouched"})
        assert(merged.find(value) != std::string::npos);
    assert(config::ParseJson(merged,roundTrip) && roundTrip.story_valid);
    assert(roundTrip.story.enabled && roundTrip.story.auto_base_wait_ms == 0);
    assert(config::ParseJson("{}",cfg) && cfg.story_valid && !cfg.story.enabled);

    for (auto invalid : {R"("enabled":1)", R"("enabled":true,"enabled":false)",
                         R"("auto_ms_per_char":0)", R"("auto_base_wait_ms":-1)",
                         R"("auto_min_wait_ms":0)", R"("auto_voice_timeout_ms":0)",
                         R"("auto_max_wait_ms":1000,"auto_min_wait_ms":1001)",
                         R"("auto_voice_timeout_ms":18446744073709551617)",
                         R"("auto_post_voice_pad_ms":5001)", R"("auto_ms_per_char":40.5)"}) {
        auto json = std::string(R"({"fps_unlock":false,"modules":{"mod_story_instant_auto":{)") +
                    invalid + R"(,"opaque":"keep"}}})";
        assert(config::ParseJson(json,cfg) && !cfg.story_valid && !cfg.story.enabled && !cfg.fps_unlock);
        auto saved = config::SerializeJson(cfg);
        assert(saved.find("keep") != std::string::npos);
        assert(config::ParseJson(saved,roundTrip) && !roundTrip.story_valid);
    }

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

    // 3. Startup IL2CPP fallback policy (prevents first-boot SIGSEGV before il2cpp_init).
    {
        // Cold first boot >5s: corlib stays null until hook enters at 8s.
        boot::FallbackPollState cold;
        cold.hookInstalled = true;
        cold.hasCorlibProbe = true;
        int slowLogs = 0;
        for (int ms = 0; ms < 8000; ms += 250) {
            auto act = cold.Step(ms == 0 ? 0 : 250, false, false, false);
            assert(act == boot::FallbackAction::Continue);
            if (cold.ShouldLogSlowBoot()) ++slowLogs;
        }
        assert(slowLogs == 1);
        assert(cold.Step(250, true, false, false) == boot::FallbackAction::GiveUpToHook);

        // Slow o_il2cpp_init: initEntered disarms fallback even after corlib becomes non-null.
        boot::FallbackPollState slowInit;
        slowInit.hookInstalled = true;
        slowInit.hasCorlibProbe = true;
        assert(slowInit.Step(0, true, false, true) == boot::FallbackAction::GiveUpToHook);

        // 60s timeout cap with corlib still null: exit cleanly without blind fallback.
        boot::FallbackPollState timeout;
        timeout.hookInstalled = true;
        timeout.hasCorlibProbe = true;
        boot::FallbackAction last = boot::FallbackAction::Continue;
        for (int ms = 0; ms <= 60000; ms += 250) {
            last = timeout.Step(ms == 0 ? 0 : 250, false, false, false);
            if (last != boot::FallbackAction::Continue) break;
        }
        assert(last == boot::FallbackAction::GiveUpToHook);

        // Genuine late attach: corlib already ready, settles 1500ms then runs fallback once.
        boot::FallbackPollState late;
        late.hookInstalled = true;
        late.hasCorlibProbe = true;
        assert(late.Step(0, false, false, true) == boot::FallbackAction::Continue);
        assert(late.Step(1250, false, false, true) == boot::FallbackAction::Continue);
        assert(late.Step(250, false, false, true) == boot::FallbackAction::RunFallback);

        // Missing il2cpp_get_corlib probe: never fires blind fallback.
        boot::FallbackPollState noProbe;
        noProbe.hookInstalled = true;
        noProbe.hasCorlibProbe = false;
        assert(noProbe.Step(0, false, false, false) == boot::FallbackAction::GiveUpToHook);
    }

    std::puts("[PASS] test_config_and_manifest");
    return 0;
}
