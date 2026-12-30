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
bool Row(yyjson_val* obj, ImageAsset& out, bool dup, bool extended) {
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
    auto encoded = String(obj,"sig8");
    if (dup && !Hex(encoded,512)) return false;
    if (extended) {
        auto slots = yyjson_obj_get(obj,"slots");
        auto count = yyjson_arr_size(slots);
        auto is = [](yyjson_val* v, const char* s) {
            return yyjson_is_str(v) && std::string_view(yyjson_get_str(v),yyjson_get_len(v)) == s;
        };
        if ((count!=1 && count!=2) || !is(yyjson_arr_get(slots,0),"main") ||
            (count==2 && !is(yyjson_arr_get(slots,1),"alpha"))) return false;
        out.alphaSlot = count==2;
        auto scopes = yyjson_obj_get(obj,"bundle_scopes");
        auto lifecycle = yyjson_obj_get(obj,"scope_mutable");
        if (!scopes && !dup) return !lifecycle && !yyjson_obj_get(obj,"bundle_scope");
        if (!yyjson_arr_size(scopes) || !yyjson_is_bool(lifecycle) || String(obj,"scope_source").empty())
            return false;
        size_t i,n;
        yyjson_val* v;
        yyjson_arr_foreach(scopes,i,n,v) {
            if (!yyjson_is_str(v)) return false;
            std::string value(yyjson_get_str(v),yyjson_get_len(v));
            if (value.empty() || BundleScope(value)!=value ||
                (!out.scopes.empty() && value<=out.scopes.back())) return false;
            out.scopes.push_back(std::move(value));
        }
        out.scope = String(obj,"bundle_scope");
        if (out.scope!=out.scopes.front()) return false;
        out.seasonal = yyjson_get_bool(lifecycle);
        if (out.seasonal) {
            if (!dup || out.scopes.size()!=1) return false;
            encoded = String(obj,"jp_sig8");
        } else if (yyjson_obj_get(obj,"jp_sig8")) return false;
        if (!dup) return true;
    } else {
        if (!dup) return true;
        out.scope = BundleScope(String(obj,"bundle_scope"));
        if (out.scope.empty()) return false;
        out.eventScope = String(obj,"event_scope");
        if (!out.eventScope.empty() && BundleScope(out.eventScope)!=out.eventScope) return false;
    }
    if (!Hex(encoded,512)) return false;
    auto nibble = [](char c) { return c <= '9' ? c-'0' : c-'a'+10; };
    for (size_t i=0; i<256; ++i)
        out.signature[i] = uint8_t(nibble(encoded[2*i])*16 + nibble(encoded[2*i+1]));
    return true;
}

double Distance(const Sig8& a, const Sig8& b, bool flip) {
    double total = 0, weights = 0;
    for (int i=0; i<64; ++i) {
        const int k = 4*i;
        const int j = flip ? 4*(i ^ 56) : k; // Reverse the three row bits.
        const double weight = (i<8 || i>=56 || i%8==0 || i%8==7) ? 1.5 : 1;
        const double aa = a[k+3]/255., ba = b[j+3]/255.;
        double delta = 2*std::abs(aa-ba);
        for (int c=0; c<3; ++c) delta += std::abs(a[k+c]*aa-b[j+c]*ba)/255.;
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
    auto rules = yyjson_obj_get(root,"scope_rules");
    std::unordered_set<std::string> defaults;
    if (rules) {
        next.revision = String(rules,"revision");
        if (!Hex(next.revision,64)) return false;
        for (auto field : {"defaults","blocked"}) {
            auto list = yyjson_obj_get(rules,field);
            if (!yyjson_is_arr(list)) return false;
            auto& names = std::string_view(field)=="defaults" ? defaults : next.blocked;
            yyjson_arr_foreach(list,i,n,item) {
                if (!yyjson_is_str(item) || !yyjson_get_len(item) ||
                    !names.emplace(yyjson_get_str(item),yyjson_get_len(item)).second) return false;
            }
        }
    }
    for (std::string group : {"atlases","textures","alpha","duplicates"}) {
        auto map = yyjson_obj_get(root,group.c_str());
        if (!yyjson_is_obj(map)) return false;
        yyjson_obj_foreach(map,i,n,key,v) {
            std::string name(yyjson_get_str(key),yyjson_get_len(key));
            if (name.empty() || name.find('\0')!=name.npos) return false;
            if (group=="duplicates") {
                if (next.textures.count(name) || next.duplicates.count(name) || yyjson_arr_size(v)<(rules ? 1u : 2u)) return false;
                auto& rows = next.duplicates[name];
                yyjson_arr_foreach(v,j,m,item) {
                    auto& asset = rows.emplace_back();
                    if (!Row(item,asset,true,rules!=nullptr)) return false;
                    for (auto& scope : asset.scopes) {
                        auto& bucket = next.bindings[name][scope];
                        for (auto& other : bucket)
                            if (!asset.seasonal || !other.seasonal || other.signature==asset.signature)
                                return false;
                        bucket.push_back(asset);
                    }
                }
            } else {
                auto& rows = group=="alpha" ? next.alpha : group=="atlases" ? next.atlases : next.textures;
                if (rows.count(name) || !Row(v,rows[name],false,rules && group=="textures")) return false;
            }
        }
    }
    auto prefixes = yyjson_obj_get(root,"alpha_prefixes");
    if (!yyjson_is_arr(prefixes)) return false;
    yyjson_arr_foreach(prefixes,i,n,item) {
        if (!yyjson_is_str(item) || !yyjson_get_len(item)) return false;
        next.prefixes.emplace_back(yyjson_get_str(item));
    }
    if (rules) {
        if (!next.alpha.empty() || !next.prefixes.empty()) return false;
        for (auto& name : next.blocked) if (!defaults.erase(name) || next.textures.count(name)) return false;
        for (auto& pair : next.bindings) if (!defaults.erase(pair.first)) return false;
        if (!defaults.empty()) return false;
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
    if (name.rfind("a/",0)==0 || name.rfind("b/",0)==0) name.erase(0,2);
    auto path = "/" + name + "/";
    if (path.find("//")!=path.npos || path.find("/./")!=path.npos || path.find("/../")!=path.npos ||
        name.find_first_of(":?#%")!=name.npos ||
        std::any_of(name.begin(),name.end(),[](unsigned char c){ return c < 32; })) return {};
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
void TextureIndex::ApplyOverrides(const std::vector<std::string>& add, const std::vector<std::string>& remove) {
    for (auto& name : add) {
        if (bindings.count(name)) continue;
        auto it = textures.find(name);
        if (it==textures.end() || it->second.scopes.empty()) blocked.insert(name);
        else for (auto& scope : it->second.scopes) bindings[name][scope].push_back(it->second);
    }
    for (auto& name : remove) if (bindings.count(name) || duplicates.count(name)) blocked.insert(name);
}
Decision Match(const Variants& variants, int w, int h, const Sig8& live, double max_distance, double min_margin) {
    Decision result;
    if (w<=0 || h<=0) return result;
    const auto exact = [=](const ImageAsset& row) { return row.width==w && row.height==h; };
    const bool native = std::any_of(variants.begin(),variants.end(),exact);
    for (auto& row : variants) {
        if (native ? !exact(row) : int64_t(row.width)*h != int64_t(row.height)*w) continue;
        // A symmetric image is still one candidate, never its own runner-up.
        double d = std::min(Distance(live,row.signature,false), Distance(live,row.signature,true));
        if (!result.image || d < result.distance) {
            result.second = result.distance;
            result.distance = d;
            result.image = &row;
        } else if (result.second < 0 || d < result.second) result.second = d;
    }
    if (!result.image) return result;
    result.margin = (result.second < 0 ? 1 : result.second) - result.distance;
    if (result.distance > max_distance) result.reason = "threshold";
    else if (result.margin < min_margin) result.reason = "margin";
    else {
        result.reason = native ? "sig8" : "sig8_scaled";
        return result;
    }
    result.image = nullptr;
    return result;
}

Decision MatchDuplicate(const Variants& variants, std::string_view name, const std::string& scope,
                        int width, int height, const Sig8& live) {
    (void)name;
    auto hit = Match(variants,width,height,live);
    if (hit.image && !hit.image->eventScope.empty() && hit.image->eventScope != scope) {
        hit.image = nullptr;
        hit.reason = "scope_mismatch";
    }
    return hit;
}
}  // namespace eris::data
