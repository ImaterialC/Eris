#include "modules/mod_ui_regex.h"
#include "core/text_utils.h"
#include "core/utf.h"
#include "yyjson.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <memory>
#include <unordered_set>

namespace eris::modules {
namespace {
using View = std::string_view;
size_t Next(View s, size_t pos) {
    if (pos>=s.size()) return s.size();
    do { ++pos; } while (pos<s.size() && (s[pos]&0xc0)==0x80);
    return pos;
}
bool AcceptAscii(View kind, char c) {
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

bool UiRegex::Capture::Prepare() {
    auto number=[](View v, unsigned& value, int base=10) {
        if (v.empty()) return false;
        auto end=v.data()+v.size();
        auto parsed=std::from_chars(v.data(),end,value,base);
        return parsed.ec==std::errc{} && parsed.ptr==end;
    };
    if (kind.compare(0,2,"u:")==0) {
        View codes=View(kind).substr(2);
        if (codes.empty() || codes.size()%8 || codes.size()>32*8) return false;
        while (!codes.empty()) {
            unsigned lo,hi;
            if (!number(codes.substr(0,4),lo,16) || !number(codes.substr(4,4),hi,16) ||
                lo>hi || (lo<=0xdfff && hi>=0xd800)) return false;
            ranges.emplace_back(lo,hi);
            codes.remove_prefix(8);
        }
    } else if (kind!="." && kind!="any" && kind!="\\d" && kind!="\\w" && kind!="\\s" &&
               !(kind.size()>1 && kind[0]==':' &&
                 std::all_of(kind.begin(),kind.end(),[](unsigned char c){return c<128;}))) return false;

    if (repeat.empty()) return true;
    if (repeat=="?") {
        minCount=0;
        return kind.size()==2 && kind[0]==':' &&
            ((kind[1]>='A' && kind[1]<='Z') || (kind[1]>='a' && kind[1]<='z'));
    }
    if (repeat=="+" || repeat=="*" || repeat=="{1,}" || repeat=="{0,}") {
        minCount=repeat=="+" || repeat=="{1,}" ? 1 : 0;
        maxCount=MaxBytes;
        return true;
    }
    if (repeat.front()!='{' || repeat.back()!='}') return false;
    View bounds=View(repeat).substr(1,repeat.size()-2);
    auto comma=bounds.find(',');
    unsigned lo,hi;
    if (!number(bounds.substr(0,comma),lo)) return false;
    hi=lo;
    if (comma!=View::npos && !number(bounds.substr(comma+1),hi)) return false;
    if (lo>hi || hi>64) return false;
    minCount=lo;
    maxCount=hi;
    return true;
}

bool UiRegex::Capture::Accept(View s,size_t pos) const {
    if (ranges.empty()) return kind=="any" || AcceptAscii(kind,s[pos]);
    const auto unit=utf::Utf8ToUtf16(s.substr(pos,Next(s,pos)-pos));
    if (unit.size()!=1) return false;
    for (const auto& [lo,hi]:ranges)
        if (unit.front()>=lo && unit.front()<=hi) return true;
    return false;
}

bool UiRegex::Load(View json) {
    std::lock_guard lock(mutex);
    rules.clear(); byGram.clear(); cache.clear(); history.clear();
    if (json.size()>MaxFile) return false;
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> doc(
        yyjson_read(json.data(),json.size(),0),yyjson_doc_free);
    if (!doc) return false;
    auto root=yyjson_doc_get_root(doc.get());
    if (!yyjson_is_arr(root) || yyjson_arr_size(root)>MaxRules) return false;
    size_t i,n,j,m;
    yyjson_val *row,*item;
    yyjson_arr_foreach(root,i,n,row) {
        auto get=[&](const char* key){return yyjson_obj_get(row,key);};
        if (yyjson_get_len(get("pattern"))>MaxBytes) continue;
        Rule r{};
        auto gram=Str(get("prefilter"));
        const bool single=Next(gram,0)==gram.size();
        if (gram.empty() || Next(gram,Next(gram,0))!=gram.size()) continue;
        r.start=yyjson_is_true(get("start"));
        r.end=yyjson_is_true(get("end"));
        r.split=yyjson_is_true(get("is_splitter"));
        r.replacement=Str(get("replacement"));
        auto parts=get("literals"), caps=get("captures");
        if (r.replacement.empty() || r.replacement.size()>MaxBytes || !yyjson_is_arr(caps) ||
            yyjson_arr_size(caps)>MaxCaptures || yyjson_arr_size(parts)!=yyjson_arr_size(caps)+1) continue;
        bool mandatory=false, valid=true;
        yyjson_arr_foreach(parts,j,m,item) {
            valid &= yyjson_is_str(item);
            auto s=Str(item);
            mandatory |= s.find(gram)!=s.npos;
            r.literals.push_back(std::move(s));
        }
        yyjson_arr_foreach(caps,j,m,item) {
            Capture cap;
            cap.kind=Str(yyjson_arr_get(item,0));
            cap.repeat=Str(yyjson_arr_get(item,1));
            auto lazy=yyjson_arr_get(item,2);
            cap.lazy=yyjson_is_true(lazy);
            if (yyjson_arr_size(item)==5) {
                cap.prefix=Str(yyjson_arr_get(item,3));
                cap.suffix=Str(yyjson_arr_get(item,4));
                valid &= yyjson_is_str(yyjson_arr_get(item,3)) && yyjson_is_str(yyjson_arr_get(item,4)) &&
                         cap.prefix.size()+cap.suffix.size()<=32 && cap.repeat.find('{')==0;
            } else if (yyjson_arr_size(item)!=3) valid=false;
            valid &= yyjson_is_bool(lazy) && yyjson_is_str(yyjson_arr_get(item,1)) && cap.Prepare();
            if ((cap.kind=="." || cap.kind=="any") && cap.maxCount && !(r.start && r.end)) valid=false;
            r.captures.push_back(std::move(cap));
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
std::string UiRegex::Rule::Apply(View s, Work& work, int depth) const {
    auto& budget=work.budget;
    std::array<View,MaxCaptures+1> values{};
    size_t finish=0;
    auto match=[&](auto& self,size_t group,size_t pos)->bool {
        if (--budget<0 || s.substr(pos,literals[group].size())!=literals[group]) return false;
        pos+=literals[group].size();
        if (group==captures.size()) {
            finish=pos;
            return !end || pos==s.size();
        }
        auto& cap=captures[group];
        if (s.substr(pos,cap.prefix.size())!=cap.prefix) return false;
        size_t limit=pos+cap.prefix.size(), first=limit, count=0;
        while (count<cap.maxCount && limit<s.size() && cap.Accept(s,limit)) {
            if (--budget<0) return false;
            limit=Next(s,limit);
            if (++count==cap.minCount) first=limit;
        }
        if (count<cap.minCount) return false;
        for (size_t at=cap.lazy ? first : limit; budget>0;) {
            --budget;
            if (s.substr(at,cap.suffix.size())==cap.suffix) {
                const size_t next=at+cap.suffix.size();
                values[group+1]=s.substr(pos,next-pos);
                if (self(self,group+1,next)) return true;
            }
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
            if (result.size()>MaxBytes) return {};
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
            if (split && ref && utf::ContainsJapanese(values[ref]))
                result+=work.Resolve(values[ref],depth);
            else result+=values[ref];
        }
        copied=pos=finish;
        if (!split) break;
    }
    if (!copied || budget<=0) return {};
    if (split) result+=s.substr(copied);
    if (result.size()>MaxBytes || result==s || !text::HasBalancedFormatBraces(result) ||
        !text::PlaceholderParityOk(s,result) || text::HasIntroducedPlaceholder(s,result)) return {};
    return result;
}

std::string UiRegex::Work::Resolve(View value,int depth) {
    std::string original(value), translated;
    if (--budget<=0) return original;
    if (lookup && lookup(original,translated)) {
        if (!translated.empty() && translated.size()<=MaxBytes &&
            text::HasBalancedFormatBraces(translated) && text::PlaceholderParityOk(value,translated) &&
            !text::HasIntroducedPlaceholder(value,translated)) return translated;
        return original;
    }
    if (depth+1<2) translated=Run(original,depth+1);
    else translated.clear();
    return translated.empty() ? original : translated;
}

// Nested lookups share the caller's lock and budget, never its top-level cache.
std::string UiRegex::Work::Run(const std::string& input,int depth) {
    std::vector<size_t> candidates;
    std::unordered_set<const std::vector<size_t>*> seen;
    auto collect=[&](const std::string& gram) {
        if (--budget<=0) return false;
        auto it=engine.byGram.find(gram);
        if (it==engine.byGram.end() || !seen.insert(&it->second).second) return true;
        budget-=static_cast<int>(it->second.size());
        if (budget<=0 || candidates.size()+it->second.size()>MaxRules) return false;
        candidates.insert(candidates.end(),it->second.begin(),it->second.end());
        return true;
    };
    if (!collect(input.substr(0,Next(input,0)))) return {};
    for (size_t i=0;i<input.size();) {
        auto j=Next(input,i);
        if (j==input.size()) break;
        if (!collect(input.substr(i,Next(input,j)-i))) return {};
        i=j;
    }
    std::sort(candidates.begin(),candidates.end());
    for (auto id:candidates) {
        auto result=engine.rules[id].Apply(input,*this,depth);
        if (!result.empty() || budget<=0) return result;
    }
    return {};
}

bool UiRegex::Translate(const std::string& input,std::string& out,Lookup lookup) {
    if (!enabled || input.empty() || input.size()>MaxBytes || !utf::ContainsJapanese(input)) return false;
    std::lock_guard lock(mutex);
    if (cachedLookup!=lookup) {
        history.clear();
        cache.clear();
        cachedLookup=lookup;
    }
    if (auto it=cache.find(input); it!=cache.end()) {
        history.splice(history.begin(),history,it->second);
        out=it->second->second;
        return !out.empty();
    }
    out=Work{*this,lookup}.Run(input,0);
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
