#include "modules/mod_unit_search_alias.h"
#include "core/text_utils.h"
#include "yyjson.h"
#include <memory>

namespace eris::modules {
bool UnitSearchAlias::Load(std::string_view json) {
    names.clear();
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> doc(
        yyjson_read(json.data(),json.size(),0),yyjson_doc_free);
    if (!doc) return false;
    auto root=yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) return false;
    size_t i,n,j,m;
    yyjson_val *key,*list,*item;
    decltype(names) next;
    yyjson_obj_foreach(root,i,n,key,list) {
        if (!yyjson_get_len(key) || !yyjson_arr_size(list)) return false;
        auto& row=next[yyjson_get_str(key)];
        yyjson_arr_foreach(list,j,m,item) {
            if (!yyjson_is_str(item) || !yyjson_get_len(item)) return false;
            row.push_back(text::ToLowerAscii(yyjson_get_str(item)));
        }
    }
    names=std::move(next);
    return Loaded();
}

bool UnitSearchAlias::Matches(std::string_view jp, std::string_view query) const {
    if (!enabled || query.empty() || query.size()>128 || jp.size()>512) return false;
    auto it=names.find(std::string(jp));
    if (it==names.end()) return false;
    auto needle=text::ToLowerAscii(std::string(query));
    for (const auto& alias:it->second) if (alias.find(needle)!=alias.npos) return true;
    return false;
}
}
