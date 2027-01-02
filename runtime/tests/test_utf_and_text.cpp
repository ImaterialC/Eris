#include "core/text_utils.h"
#include "core/utf.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace eris;

static std::vector<uint8_t> MakeUnityFsHeader(uint32_t formatVer,
                                              const std::string& playerVer,
                                              const std::string& unityVer) {
    std::vector<uint8_t> buf;
    const char magic[] = "UnityFS";
    buf.insert(buf.end(), magic, magic + 8);
    buf.push_back(static_cast<uint8_t>((formatVer >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((formatVer >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((formatVer >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(formatVer & 0xFF));
    buf.insert(buf.end(), playerVer.begin(), playerVer.end());
    buf.push_back(0);
    buf.insert(buf.end(), unityVer.begin(), unityVer.end());
    buf.push_back(0);
    buf.resize(buf.size() + 16, 0);
    return buf;
}

int main() {
    // 1. UTF-8 <-> UTF-16 round-trip including BMP CJK and astral emoji surrogate pairs.
    const std::string sample = u8"プリンセス!\n中文测试\n🌸Hello";
    const std::u16string u16 = utf::Utf8ToUtf16(sample);
    assert(utf::Utf16ToUtf8(u16) == sample);

    // 2. ContainsJapanese (Kana/Kanji only, excludes CJK Symbols/Punctuation)
    assert(utf::ContainsJapanese(u8"ペコリーヌ"));
    assert(utf::ContainsJapanese(u8"冒険の始まり"));
    assert(utf::ContainsJapanese(u8"ｱｲｳ"));
    assert(utf::ContainsJapanese(u8"\u3400"));  // CJK Ext A
    assert(!utf::ContainsJapanese("LV.99 123/456"));
    assert(!utf::ContainsJapanese("Princess Connect!"));
    assert(!utf::ContainsJapanese(u8"Deals massive physical damage... 【CHAIN】 ..."));
    assert(!utf::ContainsJapanese(u8"『Title』"));
    assert(!utf::ContainsJapanese(u8"・"));
    assert(!utf::ContainsJapanese(u8"\u3000"));

    // 3. Ruby/BBCode tag stripping + color prefix capture
    std::string color;
    const std::string stripped = text::StripRubyAndTags(
        u8"[3C404E][rub:きし]騎士[/rub]くん、[dot]本当[/dot]に[b]ありがとう[/b][-]", &color);
    assert(color == "[3C404E]");
    assert(stripped == u8"騎士くん、本当にありがとう");

    // 4. Color inheritance & stripping
    const std::string inherited = text::InheritColorTag("[3C404E]元の文", "Hello!");
    assert(inherited == "[3C404E]Hello![-]");
    assert(text::StripOuterColorTag(inherited) == "Hello!");
    assert(text::InheritColorTag("[3C404E]元", "[FF0000]Already[-]").find("[FF0000]") == 0);

    // 5. Literal escapes (including `\"` -> `"` without collapsing `\\`) & {playername} -> {0}
    const std::string fixed = text::NormalizeStoryNewlines("Hello\\n{playername}!\\r\\n");
    assert(fixed == "Hello\n{0}!");
    assert(text::FixLiteralEscapes("as \\\"characters.\\\" and \\\\ I AM A CYBORG.") ==
           "as \"characters.\" and \\\\ I AM A CYBORG.");
    assert(text::UnescapeLiteralQuotes("\\nWhen you see \\\"OK\\\" and \\\\ CYBORG") ==
           "\\nWhen you see \"OK\" and \\\\ CYBORG");

    // 5b. Format placeholder guards (UI `{0}` leak protection + C# brace balance)
    assert(text::HasIntroducedPlaceholder("Stage 5", "Stage {0}"));
    assert(text::HasIntroducedPlaceholder(u8"あと3日", "Remaining: {0}"));
    assert(text::HasIntroducedPlaceholder("50", "%d pts"));
    assert(!text::HasIntroducedPlaceholder(u8"残り{0}回", "Remaining: {0}"));
    assert(!text::HasIntroducedPlaceholder(u8"{0}くん", "Knight-kun"));
    assert(!text::HasIntroducedPlaceholder("100%", "100%"));
    assert(!text::HasIntroducedPlaceholder("plain", "{{0}} escaped"));
    assert(text::PlaceholderParityOk(u8"残り{0:F2}%", "Remaining {0:F2}%"));
    assert(!text::PlaceholderParityOk(u8"残り{0:F2}%", "Remaining {0}%"));
    assert(text::HasBalancedFormatBraces("Stage {0} ({1:F2}%) {{ok}}"));
    assert(!text::HasBalancedFormatBraces("Bad {playername}"));
    assert(!text::HasBalancedFormatBraces("Unclosed {0"));
    assert(!text::HasBalancedFormatBraces("Stray } brace"));

    // 6. Continuation PRINT chunk splitting
    const auto chunks = text::SplitContinuationChunks("Line 1\nLine 2\nLine 3\nLine 4", 3);
    assert(chunks.size() == 3);
    assert(chunks[0] == "Line 1");
    assert(chunks[1] == "\nLine 2");
    assert(chunks[2] == "\nLine 3\nLine 4");

    // 7. Hierarchy normalization
    assert(text::NormalizeHierarchyNodeName("BannerItem (Clone)") == "BannerItem");
    assert(text::NormalizeHierarchyNodeName("Item(Clone)") == "Item");
    assert(text::NormalizeHierarchyNodeName("100101") == "*");

    // 8. UnityFS header validation (Unity 6000 vs Unity 2018 vs invalid)
    const auto h6000 = MakeUnityFsHeader(8, "5.x.x", "6000.0.62f1");
    const auto info6000 = text::ParseUnityFsHeaderBytes(h6000.data(), h6000.size());
    assert(info6000.valid && info6000.format_version == 8);
    assert(info6000.unity_version == "6000.0.62f1");
    assert(info6000.major_version == 6000);
    assert(text::IsFontBundleCompatible(info6000, "6000.0.75f1"));

    const auto h2018 = MakeUnityFsHeader(6, "5.x.x", "2018.4.30f1");
    const auto info2018 = text::ParseUnityFsHeaderBytes(h2018.data(), h2018.size());
    assert(info2018.valid && info2018.format_version == 6 && info2018.major_version == 2018);
    assert(!text::IsFontBundleCompatible(info2018, "6000.0.75f1"));

    const uint8_t badBytes[] = {'N', 'O', 'T', 'U', 'N', 'I', 'T', 'Y'};
    assert(!text::ParseUnityFsHeaderBytes(badBytes, sizeof(badBytes)).valid);

    // 9. Only a single top-level FROM source can identify a MasterDB table.
    const std::string table = "v2_" + std::string(64, 'b');
    const std::string decoy = "v1_" + std::string(64, 'a');
    assert(text::ExtractTableNameFromSql("sElEcT\nvalid_from\nFrOm\t" + table) == table);
    assert(text::ExtractTableNameFromSql("SELECT * FROM `main`.`" + table + "` AS t WHERE t.id=?;") == table);
    assert(text::ExtractTableNameFromSql("SELECT 'it''s FROM " + decoy + "' FROM [" + table + "]") == table);
    assert(text::ExtractTableNameFromSql("SELECT /* FROM " + decoy + " */ x -- FROM " + decoy +
                                         "\nFROM \"" + table + "\"") == table);
    assert(text::ExtractTableNameFromSql("SELECT * FROM \"t_\"\"example\"") == "t_\"example");
    for (const char* sql : {
             "SELECT valid_from", "SELECT 'FROM v1_decoy'", "SELECT * FROM",
             "SELECT * FROM a JOIN b ON a.id=b.id", "SELECT * FROM a,b",
             "WITH t AS (SELECT * FROM a) SELECT * FROM t",
             "SELECT * FROM a; SELECT * FROM b", "SELECT * FROM (SELECT * FROM a)",
             "SELECT * FROM \"a", "SELECT * FROM `a", "SELECT * FROM [a",
             "SELECT * FROM a WHERE label='oops", "SELECT * FROM a /*"}) {
        assert(text::ExtractTableNameFromSql(sql).empty());
    }

    std::puts("[PASS] test_utf_and_text");
    return 0;
}
