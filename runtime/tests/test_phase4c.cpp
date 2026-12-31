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
    const auto flat = data::BundleScope("Event_104_ui.unity3d");
    assert(flat == "event_104_ui" && !data::Scoped(rows, flat));
    assert(data::Scoped(rows, data::BundleScope("A/Event/104.unity3d")) == &rows[1]);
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
        pair[1].eventScope = scope;
        // Legacy signatures require the declared scope regardless of texture name.
        for (auto name : {"Btn_EvQuest", "Btn_SubContents_lockBack", "event_logo_00000"}) {
            assert(data::MatchDuplicate(pair, name, scope, 160, 64, live).image == &pair[1]);
            assert(!data::MatchDuplicate(pair, name, "", 160, 64, live).image);
            auto wrong = data::MatchDuplicate(pair, name, scope, 160, 64, pair[0].signature);
            assert(!wrong.image && std::string_view(wrong.reason) == "scope_mismatch");
        }
        auto translated = live;
        for (size_t i = 0; i < live.size(); ++i) if (i%4 != 3) translated[i] = 173;
        assert(!data::Match(pair, 160, 64, translated).image);
        assert(!data::MatchDuplicate(pair, "event_logo_00000", scope, 160, 64, translated).image);
        const auto story = data::BundleScope("seven_eventstorytop_10222.unity3d");
        pair[1].eventScope = story;
        assert(data::MatchDuplicate(pair, "obj_texture", story, 160, 64, live).image == &pair[1]);
        assert(!data::MatchDuplicate(pair, "obj_texture", "seven_eventstorytop_10221", 160, 64, live).image);
        assert(!data::MatchDuplicate(pair, "obj_texture", scope, 160, 64, live).image);
        assert(!data::MatchDuplicate({pair[1]}, "obj_texture", story, 160, 64, translated).image);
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

    index.textures["hint"].scopes = {"event_a", "event_b"};
    index.textures["flat"] = {};
    index.duplicates["protected"] = rows;
    index.ApplyOverrides({"hint", "flat", "missing"}, {"protected"});
    assert(index.bindings.at("hint").at("event_a").size() == 1);
    assert(index.bindings.at("hint").at("event_b").size() == 1);
    assert(!index.blocked.count("hint") && index.blocked.count("flat"));
    assert(index.blocked.count("missing") && index.blocked.count("protected"));

    modules::UiRegex regex;
    assert(regex.Load(R"json([
        {"literals":["第","話",""],"captures":[["\\d","+",false],[":R","?",false]],"prefilter":"第",
         "start":true,"end":true,"replacement":"Episode $1$2"},
        {"literals":["開催日時","~",""],"captures":[[":0123456789/: ","+",false],[":0123456789/: ","+",false]],
         "prefilter":"開催","start":true,"end":true,"replacement":"Period$1 to $2"},
        {"literals":["あ","話"],"captures":[["\\d","+",false]],"prefilter":"あ",
         "start":true,"end":true,"replacement":"unsafe"},
        {"literals":["あと","日有効"],"captures":[["\\d","+",false]],"prefilter":"あと",
         "start":true,"end":true,"replacement":"$1 days left"},
        {"literals":["残り"],"captures":[],"prefilter":"残り","is_splitter":true,"replacement":"Left"}
    ])json"));
    std::string out;
    assert(regex.Translate("第6話", out) && out == "Episode 6");
    assert(regex.Translate("第1話R", out) && out == "Episode 1R");
    assert(!regex.Translate("第1話RR", out) && !regex.Translate("あ2話", out) && !regex.Translate("5", out));
    assert(regex.Translate("開催日時: 11/30 12:00~01/09 04:59", out) && out == "Period: 11/30 12:00 to 01/09 04:59");
    assert(regex.Translate("あと12日有効", out) && out == "12 days left");
    assert(regex.Translate("残り3 / 残り4", out) && out == "Left3 / Left4");
    assert(!regex.Translate("あとX日有効", out));
    assert(!regex.Translate("残り{0", out));
    assert(regex.Translate("残り" + std::string(513, '1'), out));
    assert(!regex.Translate("残り" + std::string(4091, '1'), out));

    modules::UiRegex skills;
    assert(skills.Load(R"json([
        {"literals":["敵単体","回"],"captures":[["\\d","+",false]],"prefilter":"単体",
         "start":true,"end":true,"replacement":"Hits $1"},
        {"literals":["自分",""],"captures":[["\\d","+",false]],"prefilter":"自分",
         "start":true,"end":true,"replacement":"1234567$1"}
    ])json"));
    for (size_t bytes : {600, 1600, 4096, 4097}) {
        const std::string digits(bytes - 12, '9');
        assert(skills.Translate("敵単体" + digits + "回", out) == (bytes <= 4096));
        if (bytes <= 4096) assert(out == "Hits " + digits);
    }
    assert(skills.Translate("自分" + std::string(4089, '1'), out) && out.size() == 4096);
    assert(!skills.Translate("自分" + std::string(4090, '1'), out));

    for (int count : {32, 33}) {
        std::string parts = R"("範囲")", caps;
        for (int i = 0; i < count; ++i) {
            parts += R"(,"")";
            if (i) caps += ',';
            caps += R"(["\\d","",false])";
        }
        const auto rules = R"([{"literals":[)" + parts + R"(],"captures":[)" + caps +
            R"(],"prefilter":"範囲","start":true,"end":true,"replacement":"Hit $32"}])";
        assert(skills.Load(rules) == (count == 32));
        if (count == 32) assert(skills.Translate("範囲" + std::string(32, '7'), out) && out == "Hit 7");
    }
    regex.enabled = false;
    assert(!regex.Translate("あと12日有効", out));

    modules::UiRegex splitter;
    constexpr auto splitterRules = R"json([
        {"literals":["「","」のEX装備"],"captures":[[".","+",false]],"prefilter":"」の",
         "start":true,"end":true,"is_splitter":true,"replacement":"Ex Equipment of \"$1\""},
        {"literals":["エリア「","」に挑戦しますか？"],"captures":[[".","+",false]],"prefilter":"エリ",
         "start":true,"end":true,"is_splitter":true,"replacement":"Challenge $1?"},
        {"literals":["名前",""],"captures":[["u:30423093","{2,3}",false]],"prefilter":"名前",
         "start":true,"end":true,"replacement":"Name $1"},
        {"literals":["衣装",""],"captures":[[".","{1,}",false,"（","）"]],"prefilter":"衣装",
         "start":true,"end":true,"replacement":"Costume $1"},
        {"literals":["無効",""],"captures":[["u:ffff0000","{1,65}",false]],"prefilter":"無効",
         "start":true,"end":true,"replacement":"bad"}
    ])json";
    assert(splitter.Load(splitterRules));
    auto lookup=[](const std::string& jp,std::string& en) {
        if (jp=="ペコリーヌ") en="Pecorine";
        else if (jp=="不正") en="Extra {0}";
        else if (jp=="あい") en="AI";
        else return false;
        return true;
    };
    assert(splitter.Translate("「ペコリーヌ」のEX装備",out,lookup) && out=="Ex Equipment of \"Pecorine\"");
    assert(splitter.Translate("エリア「「ペコリーヌ」のEX装備」に挑戦しますか？",out,lookup) &&
           out=="Challenge Ex Equipment of \"Pecorine\"?");
    assert(splitter.Translate("エリア「不正」に挑戦しますか？",out,lookup) && out=="Challenge 不正?");
    assert(splitter.Translate("名前あい",out,lookup) && out=="Name あい");
    assert(!splitter.Translate("名前あ",out) && !splitter.Translate("名前あいうえ",out));
    assert(!splitter.Translate("名前アイ",out) && !splitter.Translate("無効あ",out));
    assert(splitter.Translate("衣装（夏）",out) && out=="Costume （夏）");
    assert(!splitter.Translate("衣装夏",out));

    modules::UnitSearchAlias aliases;
    assert(aliases.Load(R"({"コッコロ":["Kokkoro","Mama"],"別":["mama"]})"));
    assert(aliases.Matches("コッコロ","KOK") && aliases.Matches("別","Mama"));
    assert(!aliases.Matches("別","Kok") && !aliases.Matches("コッコロ",""));
    config::RuntimeConfig cfg;
    assert(cfg.enable_remote_textures && cfg.ui_regex && cfg.unit_search_alias);
    assert(config::ParseJson(R"({"enable_remote_textures":false,"modules":{"mod_ui_regex":{"enabled":false}}})", cfg));
    assert(!cfg.enable_remote_textures && !cfg.ui_regex && cfg.unit_search_alias);
}
