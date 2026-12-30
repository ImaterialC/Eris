#include "data/story_assets.h"
#include "core/logger.h"
#include "yyjson.h"

#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <unordered_set>

namespace eris::data {

namespace {
namespace fs = std::filesystem;
constexpr char prefix[] = "story_bundles/android/";

std::string Read(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec || fs::is_symlink(path, ec) || ec) return {};
    auto length = fs::file_size(path, ec);
    if (ec || !length || length > 32 * 1024 * 1024) return {};
    std::ifstream file(path, std::ios::binary);
    std::string bytes(length, '\0');
    if (!file.read(bytes.data(), length) || file.peek() != EOF) return {};
    return bytes;
}

using Digests = std::unordered_map<std::string, std::string>;
Digests Parse(const std::string& bytes) {
    Digests result;
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
    if (!doc) return {};
    auto it = yyjson_obj_iter_with(yyjson_doc_get_root(doc.get()));
    while (auto* k = yyjson_obj_iter_next(&it)) {
        auto* v = yyjson_obj_iter_get_val(k);
        if (!yyjson_is_str(v) || yyjson_get_len(v) != 64 ||
            !result.emplace(std::string(yyjson_get_str(k), yyjson_get_len(k)), yyjson_get_str(v)).second) return {};
    }
    return result;
}

uint32_t Rotate(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
}  // namespace

bool VerifyCoreEntry(const std::string& directory, const std::string& filename, const std::string& digest) {
    const auto checksums = Parse(Read(fs::path(directory) / "pack-checksums.core.json"));
    auto entry = checksums.find(filename);
    return entry != checksums.end() && entry->second == digest;
}

// FIPS 180-4 SHA-256 for the existing core checksum format and raw TextAsset identity.
std::string Sha256(std::string_view bytes) {
    constexpr uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::string padded(bytes);
    padded.push_back(static_cast<char>(0x80));
    while (padded.size() % 64 != 56) padded.push_back(0);
    for (int i = 56; i >= 0; i -= 8) padded.push_back(static_cast<char>((uint64_t(bytes.size()) * 8) >> i));
    for (size_t pos = 0; pos < padded.size(); pos += 64) {
        uint32_t w[64]{};
        for (int i = 0; i < 64; ++i)
            w[i/4] = (w[i/4] << 8) | static_cast<unsigned char>(padded[pos+i]);
        for (int i = 16; i < 64; ++i) {
            auto x = w[i-15], y = w[i-2];
            w[i] = w[i-16] + (Rotate(x,7) ^ Rotate(x,18) ^ (x >> 3)) +
                   w[i-7] + (Rotate(y,17) ^ Rotate(y,19) ^ (y >> 10));
        }
        auto [a,b,c,d,e,f,g,t] = h;
        for (int i = 0; i < 64; ++i) {
            auto x = t + (Rotate(e,6) ^ Rotate(e,11) ^ Rotate(e,25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            auto y = (Rotate(a,2) ^ Rotate(a,13) ^ Rotate(a,22)) + ((a & b) ^ (a & c) ^ (b & c));
            t=g; g=f; f=e; e=d+x; d=c; c=b; b=a; a=x+y;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=t;
    }
    std::string result;
    for (auto x : h)
        for (int i = 28; i >= 0; i -= 4) result += "0123456789abcdef"[(x >> i) & 15];
    return result;
}

int32_t StoryAssetId(std::string_view name) {
    if (name.substr(0, 10) != "storydata_") return 0;
    name.remove_prefix(10);
    if (name.size() >= 8 && name.substr(name.size()-8) == ".unity3d") name.remove_suffix(8);
    if (name.empty()) return 0;
    int32_t id = 0;
    const auto r = std::from_chars(name.data(), name.data()+name.size(), id);
    return r.ec == std::errc{} && r.ptr == name.data()+name.size() && id > 0 ? id : 0;
}

bool StoryAsset::Verify() const {
    std::error_code ec;
    auto real = fs::canonical(path, ec);
    if (ec || real != fs::path(path)) return false;
    if (!manifest.empty()) {
        auto root = real.parent_path().parent_path().parent_path();
        if (Sha256(Read(root / "pack-checksums.core.json")) != manifest) return false;
    }
    auto bytes = Read(real);
    return bytes.compare(0, 7, "UnityFS") == 0 && Sha256(bytes) == checksum;
}

StoryAssets IndexStoryAssets(const std::string& root) {
    std::error_code ec;
    auto base = fs::canonical(root, ec);
    auto empty = [&](const char* reason) {
        log::Warn("[Story] 0 Android bundles under %s: %s", root.c_str(), reason);
        return StoryAssets{};
    };
    if (ec) return empty("cannot resolve pack root");
    auto dir = base / "story_bundles" / "android";
    if (fs::canonical(dir, ec) != dir || ec || !fs::is_directory(dir, ec))
        return empty("missing or unsafe story_bundles/android/");
    auto raw = Read(base / "pack-checksums.core.json");
    if (raw.empty()) return empty("missing, empty or unreadable pack-checksums.core.json");
    auto sums = Parse(raw);
    if (sums.empty()) return empty("invalid or empty pack-checksums.core.json");
    auto manifest = Sha256(raw);
    auto scripts = Read(dir / "scripts.json");
    if (scripts.empty()) return empty("missing, empty or unreadable scripts.json");
    auto expected = sums.find(std::string(prefix) + "scripts.json");
    if (expected == sums.end()) return empty("scripts.json absent from core checksums");
    if (expected->second != Sha256(scripts)) return empty("scripts.json checksum mismatch");
    auto entries = Parse(scripts);
    if (entries.empty()) return empty("invalid or empty scripts.json");
    size_t invalid = 0, missing = 0, failed = 0;
    StoryAssets result;
    std::unordered_set<int32_t> seen, conflicts;
    for (auto& [name, digest] : entries) {
        int32_t id = StoryAssetId(name);
        if (!id || fs::path(name).extension() != ".unity3d") { ++invalid; continue; }
        if (!seen.insert(id).second) conflicts.insert(id);
        auto it = sums.find(prefix + name);
        if (it == sums.end()) { ++missing; continue; }
        StoryAsset asset{id, (dir / name).string(), it->second, digest, {}};
        if (!asset.Verify()) { ++failed; continue; }
        asset.manifest = manifest;
        result.emplace(name, asset);
        result.emplace(fs::path(name).stem().string(), asset);
    }
    for (auto it = result.begin(); it != result.end();) {
        if (conflicts.count(it->second.id)) it = result.erase(it);
        else ++it;
    }
    if (invalid || missing || failed || !conflicts.empty())
        log::Warn("[Story] Android bundles verified=%zu invalid names=%zu missing checksums=%zu "
                  "file/header/hash failures=%zu conflicting IDs=%zu",
                  result.size()/2, invalid, missing, failed, conflicts.size());
    else log::Info("[Story] Verified %zu Android bundles", result.size()/2);
    return result;
}

}  // namespace eris::data
