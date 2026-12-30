#include "core/config.h"
#include "data/texture_index.h"
#include "modules/mod_ui_regex.h"
#include "modules/mod_unit_search_alias.h"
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
