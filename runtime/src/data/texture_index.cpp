#include "data/texture_index.h"
#include "core/text_utils.h"
#include "yyjson.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace eris::data {
namespace {
std::string String(yyjson_val* obj, const char* key) {
    auto v = yyjson_obj_get(obj, key);
    return yyjson_is_str(v) ? std::string(yyjson_get_str(v), yyjson_get_len(v)) : "";
}
bool Hex(std::string_view s, size_t n) {
    return s.size() == n && s.find_first_not_of("0123456789abcdef") == s.npos;
}
bool Row(yyjson_val* obj, ImageAsset& out, bool dup) {
    out.path = String(obj, "path");
    out.sha = String(obj, "sha256");
    if (!Hex(out.sha,64) || out.path.empty() || out.path.size() > 2048 || out.path.front() == '/' ||
        out.path.find_first_of("\\%?#:") != out.path.npos || out.path.find('\0') != out.path.npos ||
        out.path.find("//") != out.path.npos || ("/"+out.path+"/").find("/../") != std::string::npos ||
        ("/"+out.path+"/").find("/./") != std::string::npos) return false;
    auto number = [&](const char* key, unsigned max) {
        auto v = yyjson_obj_get(obj,key);
        auto n = yyjson_get_uint(v);
        return yyjson_is_uint(v) && n <= max ? static_cast<int>(n) : 0;
    };
    out.size = number("size_bytes", 64u << 20);
    out.width = number("width",16384);
    out.height = number("height",16384);
    if (!out.size || !out.width || !out.height) return false;
    if (!dup) return true;
    out.scope = BundleScope(String(obj,"bundle_scope"));
    if (out.scope.empty()) return false;
    auto encoded = String(obj,"sig8");
    if (!Hex(encoded,512)) return false;
    auto nibble = [](char c) { return c <= '9' ? c-'0' : c-'a'+10; };
    for (size_t i=0; i<256; ++i)
        out.signature[i] = uint8_t(nibble(encoded[2*i])*16 + nibble(encoded[2*i+1]));
    return true;
}

double Distance(const Sig8& a, const Sig8& b) {
    double total = 0, weights = 0;
    for (int i=0; i<64; ++i) {
        const int k = 4*i;
        const double weight = (i<8 || i>=56 || i%8==0 || i%8==7) ? 1.5 : 1;
        const double aa = a[k+3]/255., ba = b[k+3]/255.;
        double delta = 2*std::abs(aa-ba);
        for (int c=0; c<3; ++c) delta += std::abs(a[k+c]*aa-b[k+c]*ba)/255.;
        total += weight*delta;
        weights += weight*5*std::max(aa,ba);
    }
    return weights ? total/weights : 1;
}
}  // namespace

bool TextureIndex::Parse(std::string_view json) {
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(json.data(),json.size(),0), yyjson_doc_free);
    if (!doc) return false;
    auto root = yyjson_doc_get_root(doc.get());
    TextureIndex next;
    auto repo = String(root,"upstream_repo"), sha = String(root,"upstream_commit");
    next.repo = repo;
    next.commit = sha;
    if (repo.rfind("https://github.com/",0)==0) repo.erase(0,19);
    if (repo.size()>4 && repo.substr(repo.size()-4)==".git") repo.resize(repo.size()-4);
    auto slash = repo.find('/');
    next.prefix = String(root,"raw_prefix");
    if (yyjson_get_uint(yyjson_obj_get(root,"schema_version")) != 1 ||
        String(root,"raw_host") != "raw.githubusercontent.com" || !Hex(sha,40) ||
        !slash || slash==repo.npos || slash+1>=repo.size() || repo[slash+1]=='.' ||
        repo.find('/',slash+1)!=repo.npos || repo.size()>256 ||
        repo.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-./")!=repo.npos ||
        repo.substr(0,slash).find('.')!=repo.npos || next.prefix!=repo+"/"+sha+"/") return false;

    size_t i,n,j,m;
    yyjson_val *key,*v,*item;
    for (std::string group : {"atlases","textures","alpha","duplicates"}) {
        auto map = yyjson_obj_get(root,group.c_str());
        if (!yyjson_is_obj(map)) return false;
        yyjson_obj_foreach(map,i,n,key,v) {
            std::string name(yyjson_get_str(key),yyjson_get_len(key));
            if (name.empty() || name.find('\0')!=name.npos) return false;
            if (group=="duplicates") {
                if (next.textures.count(name) || next.duplicates.count(name) || yyjson_arr_size(v)<2) return false;
                auto& rows = next.duplicates[name];
                yyjson_arr_foreach(v,j,m,item) if (!Row(item,rows.emplace_back(),true)) return false;
            } else {
                auto& rows = group=="alpha" ? next.alpha : group=="atlases" ? next.atlases : next.textures;
                if (rows.count(name) || !Row(v,rows[name],false)) return false;
            }
        }
    }
    auto prefixes = yyjson_obj_get(root,"alpha_prefixes");
    if (!yyjson_is_arr(prefixes)) return false;
    yyjson_arr_foreach(prefixes,i,n,item) {
        if (!yyjson_is_str(item) || !yyjson_get_len(item)) return false;
        next.prefixes.emplace_back(yyjson_get_str(item));
    }
    *this = std::move(next);
    return true;
}

const ImageAsset* TextureIndex::Alpha(const std::string& name, bool secondary) const {
    auto it = alpha.find(name);
    if (it == alpha.end()) return nullptr;
    if (secondary) return &it->second;
    for (auto& prefix : prefixes) if (name.rfind(prefix,0)==0) return &it->second;
    return nullptr;
}

std::string BundleScope(std::string name) {
    name = text::ToLowerAscii(text::NormalizeSlashes(name));
    if (name.size()>8 && name.substr(name.size()-8)==".unity3d") name.resize(name.size()-8);
    // Only an explicit event component qualifies. Never search arbitrary asset IDs for digits.
    if (name.rfind("event_",0)==0 || name.rfind("event/",0)==0) {
        auto stop = name.find_first_not_of("0123456789",6);
        if (stop!=6 && (stop==name.npos || name[stop]=='/' || name[stop]=='_'))
            return "event/"+name.substr(6,stop-6);
    }
    return name;
}
const ImageAsset* Scoped(const Variants& variants, const std::string& scope) {
    if (scope.empty()) return nullptr;
    const ImageAsset* found = nullptr;
    for (auto& row : variants) if (scope == row.scope) {
        if (found) return nullptr;
        found = &row;
    }
    return found;
}
Decision Match(const Variants& variants, int w, int h, const Sig8& live, double max_distance, double min_margin) {
    Decision result;
    double second = 1;
    for (auto& row : variants) {
        if (row.width!=w || row.height!=h) continue;
        double d = Distance(live,row.signature);
        if (d < result.distance) {
            second = result.distance;
            result.distance = d;
            result.image = &row;
        } else second = std::min(second,d);
    }
    result.margin = second-result.distance;
    if (result.distance > max_distance || result.margin < min_margin) result.image = nullptr;
    return result;
}
}  // namespace eris::data
