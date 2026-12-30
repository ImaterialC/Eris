#include "modules/mod_ui_regex.h"
#include "core/text_utils.h"
#include "core/utf.h"
#include "yyjson.h"
#include <algorithm>
#include <array>
#include <memory>

namespace eris::modules {
namespace {
using View = std::string_view;
size_t Next(View s, size_t pos) {
    if (pos>=s.size()) return s.size();
    do { ++pos; } while (pos<s.size() && (s[pos]&0xc0)==0x80);
    return pos;
}
bool Accept(View kind, char c) {
    if (kind==".") return c!='\n';
    if (kind=="\\s") return View(" \n\t\r\f\v").find(c)!=View::npos;
    bool digit=c>='0' && c<='9';
    if (kind=="\\d") return digit;
    if (kind=="\\w") return digit || (c>='a' && c<='z') || (c>='A' && c<='Z') || c=='_';
    return kind.size()>1 && kind.front()==':' && kind.substr(1).find(c)!=View::npos;
}
std::string Str(yyjson_val* v) {
    return yyjson_is_str(v) ? std::string(yyjson_get_str(v),yyjson_get_len(v)) : "";
}
}

bool UiRegex::Load(View json) {
    std::lock_guard lock(mutex);
    rules.clear(); byGram.clear(); cache.clear(); history.clear();
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> doc(
        yyjson_read(json.data(),json.size(),0),yyjson_doc_free);
    if (!doc) return false;
    auto root=yyjson_doc_get_root(doc.get());
    if (!yyjson_is_arr(root) || yyjson_arr_size(root)>8192) return false;
    size_t i,n,j,m;
    yyjson_val *row,*item;
    yyjson_arr_foreach(root,i,n,row) {
        auto get=[&](const char* key){return yyjson_obj_get(row,key);};
        Rule r{};
        auto gram=Str(get("prefilter"));
        const bool single=Next(gram,0)==gram.size();
        if (gram.empty() || Next(gram,Next(gram,0))!=gram.size()) continue;
        r.start=yyjson_is_true(get("start"));
        r.end=yyjson_is_true(get("end"));
        r.split=yyjson_is_true(get("is_splitter"));
        r.replacement=Str(get("replacement"));
        auto parts=get("literals"), caps=get("captures");
        if (r.replacement.empty() || r.replacement.size()>2048 || !yyjson_is_arr(caps) ||
            yyjson_arr_size(caps)>16 || yyjson_arr_size(parts)!=yyjson_arr_size(caps)+1) continue;
        bool mandatory=false, valid=true;
        yyjson_arr_foreach(parts,j,m,item) {
            valid &= yyjson_is_str(item);
            auto s=Str(item);
            mandatory |= s.find(gram)!=s.npos;
            r.literals.push_back(std::move(s));
        }
        yyjson_arr_foreach(caps,j,m,item) {
            auto kind=Str(yyjson_arr_get(item,0)), repeat=Str(yyjson_arr_get(item,1));
            auto lazy=yyjson_arr_get(item,2);
            const bool optional=repeat=="?" && kind.size()==2 && kind[0]==':' &&
                ((kind[1]>='A' && kind[1]<='Z') || (kind[1]>='a' && kind[1]<='z'));
            valid &= !kind.empty() && yyjson_is_bool(lazy) && yyjson_is_str(yyjson_arr_get(item,1)) &&
                     (repeat.empty() || repeat=="*" || repeat=="+" || optional);
            r.captures.push_back({kind,repeat,yyjson_is_true(lazy)});
        }
        if (!valid || !mandatory) continue;
        if (single) {
            if (!r.start || !r.end || gram<u8"\u4e00" || gram>u8"\u9fff" ||
                r.literals.front()!=gram || r.captures.empty()) continue;
            const auto& first=r.captures.front();
            if (first.repeat!="+" || (first.kind!="\\d" && first.kind!=":0123456789" &&
                first.kind!=":0123456789,.")) continue;
        }
        byGram[gram].push_back(rules.size());
        rules.push_back(std::move(r));
    }
    return Loaded();
}

// Each recursive step consumes one flat capture. One shared work budget
// bounds all candidate rules and all splitter matches for a single label.
std::string UiRegex::Rule::Apply(View s, int& budget) const {
    std::array<View,17> values{};
    size_t finish=0;
    auto match=[&](auto& self,size_t group,size_t pos)->bool {
        if (--budget<0 || s.substr(pos,literals[group].size())!=literals[group]) return false;
        pos+=literals[group].size();
        if (group==captures.size()) {
            finish=pos;
            return !end || pos==s.size();
        }
        auto& cap=captures[group];
        size_t limit=pos;
        while (limit<s.size() && Accept(cap.kind,s[limit])) {
            if (--budget<0) return false;
            limit=Next(s,limit);
            if (cap.repeat.empty() || cap.repeat=="?") break;
        }
        const bool nullable=cap.repeat=="*" || cap.repeat=="?";
        if (limit==pos && !nullable) return false;
        size_t first=nullable ? pos : Next(s,pos);
        for (size_t at=cap.lazy ? first : limit; budget>0;) {
            values[group+1]=s.substr(pos,at-pos);
            if (self(self,group+1,at)) return true;
            if (cap.lazy) {
                if (at==limit) break;
                at=Next(s,at);
            } else {
                if (at==first) break;
                do { --at; } while (at>first && (s[at]&0xc0)==0x80);
            }
        }
        return false;
    };
    std::string result;
    size_t copied=0;
    for (size_t pos=0; pos<s.size() && budget>0;) {
        if (start && pos) break;
        if (!match(match,0,pos) || finish<=pos) { pos=Next(s,pos); continue; }
        values[0]=s.substr(pos,finish-pos);
        if (split) result+=s.substr(copied,pos-copied);
        for (size_t i=0;i<replacement.size();) {
            if (result.size()>2048) return {};
            if (replacement[i]!='$') { result+=replacement[i++]; continue; }
            if (++i==replacement.size()) return {};
            size_t ref=0;
            if (replacement[i]=='&') ++i;
            else {
                bool braces=replacement[i]=='{';
                if (braces) ++i;
                auto begin=i;
                while (i<replacement.size() && replacement[i]>='0' && replacement[i]<='9') {
                    ref=ref*10+replacement[i++]-'0';
                    if (ref>captures.size()) return {};
                }
                if (i==begin || (braces && (i==replacement.size() || replacement[i++]!='}'))) return {};
            }
            result+=values[ref];
        }
        copied=pos=finish;
        if (!split) break;
    }
    if (!copied || budget<=0) return {};
    if (split) result+=s.substr(copied);
    if (result.size()>2048 || result==s || !text::HasBalancedFormatBraces(result) ||
        !text::PlaceholderParityOk(s,result) || text::HasIntroducedPlaceholder(s,result)) return {};
    return result;
}

bool UiRegex::Translate(const std::string& input,std::string& out) {
    if (!enabled || input.empty() || input.size()>512 || !utf::ContainsJapanese(input)) return false;
    std::lock_guard lock(mutex);
    if (auto it=cache.find(input); it!=cache.end()) {
        history.splice(history.begin(),history,it->second);
        out=it->second->second;
        return !out.empty();
    }
    std::vector<size_t> candidates;
    // A single Han character is indexed only at the start of an anchored numeric label.
    if (auto it=byGram.find(input.substr(0,Next(input,0))); it!=byGram.end()) candidates=it->second;
    for (size_t i=0;i<input.size();) {
        auto j=Next(input,i);
        if (j==input.size()) break;
        auto it=byGram.find(input.substr(i,Next(input,j)-i));
        if (it!=byGram.end()) candidates.insert(candidates.end(),it->second.begin(),it->second.end());
        i=j;
        if (candidates.size()>16384) return false;
    }
    std::sort(candidates.begin(),candidates.end());
    candidates.erase(std::unique(candidates.begin(),candidates.end()),candidates.end());
    int budget=32768;
    out.clear();
    for (auto id:candidates) {
        out=rules[id].Apply(input,budget);
        if (!out.empty() || budget<=0) break;
    }
    history.emplace_front(input,out);
    cache.emplace(input,history.begin());
    if (history.size()>512) { cache.erase(history.back().first); history.pop_back(); }
    return !out.empty();
}

void UiRegex::Reset() {
    std::lock_guard lock(mutex);
    cache.clear();
    history.clear();
}
}
