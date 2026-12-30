#include "core/config.h"
#include "data/texture_index.h"
#include "modules/mod_ui_regex.h"
#include "modules/mod_unit_search_alias.h"
#include <algorithm>
#include <cassert>

using namespace eris;

int main() {
    data::Variants rows(2);
    for (auto& row : rows) {
        row.width = 160;
        row.height = 64;
        for (size_t i = 3; i < 256; i += 4) row.signature[i] = 255;
    }
    rows[0].scope = "event/103";
    rows[1].scope = "event/104";
    rows[1].signature.fill(255);
    assert(data::Scoped(rows, data::BundleScope("Event_104_ui.unity3d")) == &rows[1]);
    assert(!data::Scoped(rows, "event/105"));
    auto live = rows[1].signature;
    assert(data::Match(rows, 160, 64, live).image == &rows[1]);
    assert(!data::Match(rows, 161, 64, live).image);
    assert(!data::Match(rows, 160, 64, {}).image);
    {
        auto pair = rows;
        std::copy_n(rows[0].signature.begin(), 128, pair[1].signature.begin());
        auto flipped = live;
        std::copy_n(rows[0].signature.begin(), 128, flipped.begin() + 128);
        auto hit = data::Match(pair, 320, 128, flipped);
        assert(hit.image == &pair[1] && hit.distance == 0 && hit.second > 0.2);
        pair[0].width *= 2;
        pair[0].height *= 2;
        hit = data::Match(pair, 320, 128, flipped);
        assert(!hit.image && std::string_view(hit.reason) == "threshold" && hit.second < 0);
        assert(std::string_view(data::Match(pair, 320, 127, flipped).reason) == "dim_mismatch");
    }
    {
        auto pair = rows;
        const auto scope = data::BundleScope("Seven_EventData_10222.unity3d");
        pair[0].eventScope = "seven_eventdata_10221";
        auto translated = live;
        for (int i = 0; i < 10; ++i)
            std::fill_n(translated.begin() + 4*(9 + i%5 + 8*(i/5)), 3, 0);
        assert(data::MatchDuplicate(pair, "Btn_EvQuest", scope, 160, 64, translated).image == &pair[1]);
        assert(!data::MatchDuplicate(pair, "Btn_EvQuest", scope, 160, 64, pair[0].signature).image);
        assert(!data::MatchDuplicate(pair, "Btn_SubContents_lockBack", scope, 160, 64, live).image);
        for (size_t i = 0; i < live.size(); ++i) if (i%4 != 3) translated[i] = 173;
        assert(!data::Match(pair, 160, 64, translated).image);
        assert(data::MatchDuplicate(pair, "event_logo_00000", scope, 160, 64, translated).image == &pair[1]);
        pair[0].signature.fill(250);
        auto close = data::Match(pair, 160, 64, live);
        assert(!close.image && close.second > 0 && std::string_view(close.reason) == "margin");
    }
    rows[0] = rows[1];
    assert(!data::Scoped(rows, "event/104"));
    assert(!data::Match(rows, 160, 64, live).image);

    data::TextureIndex index;
    std::string json = R"({"schema_version":1,"upstream_repo":"https://github.com/o/r",
        "raw_host":"raw.githubusercontent.com","upstream_commit":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "raw_prefix":"o/r/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/",
        "atlases":{},"alpha":{},"textures":{},"duplicates":{},"alpha_prefixes":["chara_"]})";
    assert(index.Parse(json));
    json.replace(json.find("raw."), 4, "bad.");
    assert(!index.Parse(json));
    index.alpha["mask"] = {};
    index.alpha["chara_1"] = {};
    assert(index.Alpha("mask", true) && !index.Alpha("mask", false));
    assert(index.Alpha("chara_1", false) && !index.Alpha("chara_2", true));

    modules::UiRegex regex;
    assert(regex.Load(R"json([
        {"literals":["あと","日有効"],"captures":[["\\d","+",false]],"prefilter":"あと",
         "start":true,"end":true,"replacement":"$1 days left"},
        {"literals":["残り"],"captures":[],"prefilter":"残り","is_splitter":true,"replacement":"Left"}
    ])json"));
    std::string out;
    assert(regex.Translate("あと12日有効", out) && out == "12 days left");
    assert(regex.Translate("残り3 / 残り4", out) && out == "Left3 / Left4");
    assert(!regex.Translate("あとX日有効", out));
    assert(!regex.Translate("残り{0", out));
    assert(!regex.Translate("残り" + std::string(513, '1'), out));
    regex.enabled = false;
    assert(!regex.Translate("あと12日有効", out));

    modules::UnitSearchAlias aliases;
    assert(aliases.Load(R"({"コッコロ":["Kokkoro","Mama"],"別":["mama"]})"));
    assert(aliases.Matches("コッコロ","KOK") && aliases.Matches("別","Mama"));
    assert(!aliases.Matches("別","Kok") && !aliases.Matches("コッコロ",""));
    config::RuntimeConfig cfg;
    assert(cfg.enable_remote_textures && cfg.ui_regex && cfg.unit_search_alias);
    assert(config::ParseJson(R"({"enable_remote_textures":false,"modules":{"mod_ui_regex":{"enabled":false}}})", cfg));
    assert(!cfg.enable_remote_textures && !cfg.ui_regex && cfg.unit_search_alias);
}
