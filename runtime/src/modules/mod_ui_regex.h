#pragma once
#include <list>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace eris::modules {
inline constexpr char RegexId[] = "mod_ui_regex";
class UiRegex {
public:
    bool Load(std::string_view json);
    bool Translate(const std::string& input, std::string& out);
    void Reset();
    bool enabled = true;
    bool Loaded() const { return !rules.empty(); }
private:
    struct Capture { std::string kind, repeat; bool lazy; };
    struct Rule {
        std::vector<std::string> literals;
        std::vector<Capture> captures;
        std::string replacement;
        bool start, end, split;
        std::string Apply(std::string_view input, int& budget) const;
    };
    std::mutex mutex;
    std::vector<Rule> rules;
    std::unordered_map<std::string,std::vector<size_t>> byGram;
    std::list<std::pair<std::string,std::string>> history;
    std::unordered_map<std::string,decltype(history)::iterator> cache;
};
}
