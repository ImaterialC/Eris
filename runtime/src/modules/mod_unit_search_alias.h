#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace eris::modules {
inline constexpr char AliasId[] = "mod_unit_search_alias";
class UnitSearchAlias {
public:
    bool Load(std::string_view json);
    bool Matches(std::string_view jp, std::string_view query) const;
    bool enabled = true;
    bool bound = false;
    bool Loaded() const { return !names.empty(); }
private:
    std::unordered_map<std::string,std::vector<std::string>> names;
};
}
