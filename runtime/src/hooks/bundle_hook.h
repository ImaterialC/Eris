#pragma once
#include <cstdint>
#include <string>

namespace eris::hooks::bundle {
std::string TextureScope(void* texture);
enum class Source { Original, Replacement, Unknown };
Source Classify(int32_t id, void* list);
// Only the enclosing synchronous manager call may inherit an immediate load.
struct StoryLoad {
    StoryLoad(void* owner, int32_t id, bool immediate);
    ~StoryLoad();
    StoryLoad(const StoryLoad&) = delete;
    StoryLoad& operator=(const StoryLoad&) = delete;
    void Finish(void* list);
    void Parsed(const std::string& script) {
        ++parses;
        if (immediate) digest = script;
    }
private:
    StoryLoad* parent;
    void* owner;
    int32_t id;
    bool immediate;
    unsigned children = 0, parses = 0;
    std::string digest;
};
bool Install();
}  // namespace eris::hooks::bundle
