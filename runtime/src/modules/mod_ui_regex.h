#pragma once
#include <list>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace eris::modules {
inline constexpr char RegexId[] = "mod_ui_regex";
class UiRegex {
public:
    bool Load(std::string_view json);
    using Lookup = bool (*)(const std::string&, std::string&);
    bool Translate(const std::string& input, std::string& out, Lookup lookup = nullptr);
    void Reset();
    bool enabled = true;
    bool Loaded() const { return !rules.empty(); }
private:
    struct Capture {
        std::string kind, repeat, prefix, suffix;
        bool lazy = false;
        size_t minCount = 1, maxCount = 1;
        std::vector<std::pair<unsigned, unsigned>> ranges;
        bool Prepare();
        bool Accept(std::string_view input, size_t pos) const;
    };
    struct Work {
        const UiRegex& engine;
        Lookup lookup;
        int budget = 32768;
        std::string Run(const std::string& input, int depth);
        std::string Resolve(std::string_view value, int depth);
    };
    struct Rule {
        std::vector<std::string> literals;
        std::vector<Capture> captures;
        std::string replacement;
        bool start, end, split;
        std::string Apply(std::string_view input, Work& work, int depth) const;
    };
    Lookup cachedLookup = nullptr;
    std::mutex mutex;
    std::vector<Rule> rules;
    std::unordered_map<std::string,std::vector<size_t>> byGram;
    std::list<std::pair<std::string,std::string>> history;
    std::unordered_map<std::string,decltype(history)::iterator> cache;
};
}
