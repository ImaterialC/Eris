#include "hook/detour.h"
#include "il2cpp_utils.h"
#include "logger.h"
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <vector>
#include <string.h>

#include "platform.h"

namespace Il2CppUtils {
    struct CachedIl2CppString {
        Il2CppString* str = nullptr;
        uintptr_t gcHandle = 0;
    };

    static constexpr size_t kMaxCacheableStringBytes = 256;
    static constexpr size_t kMaxStringCacheEntries = 2048;
    static std::mutex g_stringCacheMutex;
    static std::unordered_map<std::string, CachedIl2CppString> g_stringCache;

    Il2CppClass* GetClass(const char* assemblyName, const char* namespaceName, const char* className) {
        if (!Il2Cpp::il2cpp_domain_get || !Il2Cpp::il2cpp_domain_assembly_open || !Il2Cpp::il2cpp_assembly_get_image || !Il2Cpp::il2cpp_class_from_name) {
            return nullptr;
        }

        Il2CppDomain* domain = Il2Cpp::il2cpp_domain_get();
        if (!domain) return nullptr;

        const Il2CppAssembly* assembly = Il2Cpp::il2cpp_domain_assembly_open(domain, assemblyName);
        if (!assembly) return nullptr;

        const Il2CppImage* image = Il2Cpp::il2cpp_assembly_get_image(assembly);
        if (!image) return nullptr;

        return Il2Cpp::il2cpp_class_from_name(image, namespaceName, className);
    }

    void* GetMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount) {
        if (!klass || !Il2Cpp::il2cpp_class_get_method_from_name || !Il2Cpp::il2cpp_method_get_pointer) {
            return nullptr;
        }
        const MethodInfo* method = Il2Cpp::il2cpp_class_get_method_from_name(klass, methodName, argsCount);
        if (!method) return nullptr;
        return Il2Cpp::il2cpp_method_get_pointer(method);
    }

    void* GetMethodAddr(const char* assemblyName, const char* namespaceName, const char* className, const char* methodName, int argsCount) {
        Il2CppClass* klass = GetClass(assemblyName, namespaceName, className);
        if (!klass) return nullptr;
        return GetMethodAddr(klass, methodName, argsCount);
    }

    const MethodInfo* FindMethod(Il2CppClass* klass, const char* methodName, int argsCount, const char* firstParamName) {
        if (!klass || !Il2Cpp::il2cpp_class_get_methods || !Il2Cpp::il2cpp_method_get_name) {
            return nullptr;
        }
        void* iter = nullptr;
        const MethodInfo* method = nullptr;
        while ((method = Il2Cpp::il2cpp_class_get_methods(klass, &iter)) != nullptr) {
            const char* name = Il2Cpp::il2cpp_method_get_name(method);
            if (!name || strcmp(name, methodName) != 0) continue;

            if (argsCount >= 0 && Il2Cpp::il2cpp_method_get_param_count) {
                uint32_t count = Il2Cpp::il2cpp_method_get_param_count(method);
                if ((int)count != argsCount) continue;
            }

            if (firstParamName && argsCount > 0 && Il2Cpp::il2cpp_method_get_param_name) {
                const char* pName = Il2Cpp::il2cpp_method_get_param_name(method, 0);
                if (!pName || strcmp(pName, firstParamName) != 0) continue;
            }

            return method;
        }
        return nullptr;
    }

    void* FindMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount, const char* firstParamName) {
        const MethodInfo* method = FindMethod(klass, methodName, argsCount, firstParamName);
        if (!method || !Il2Cpp::il2cpp_method_get_pointer) return nullptr;
        return Il2Cpp::il2cpp_method_get_pointer(method);
    }

    void* FindMethodAddr(const char* assemblyName, const char* namespaceName, const char* className, const char* methodName, int argsCount, const char* firstParamName) {
        Il2CppClass* klass = GetClass(assemblyName, namespaceName, className);
        if (!klass) return nullptr;
        return FindMethodAddr(klass, methodName, argsCount, firstParamName);
    }

    // Standard cross-platform UTF-8 <-> UTF-16 conversions
    std::u16string Utf8ToUtf16(const std::string& utf8) {
        std::u16string utf16;
        size_t i = 0;
        size_t len = utf8.length();
        while (i < len) {
            uint32_t cp = 0;
            unsigned char c = (unsigned char)utf8[i++];
            if (c < 0x80) {
                cp = c;
            } else if ((c & 0xE0) == 0xC0) {
                if (i >= len) break;
                cp = (c & 0x1F) << 6;
                cp |= (utf8[i++] & 0x3F);
            } else if ((c & 0xF0) == 0xE0) {
                if (i + 1 >= len) break;
                cp = (c & 0x0F) << 12;
                cp |= (utf8[i++] & 0x3F) << 6;
                cp |= (utf8[i++] & 0x3F);
            } else if ((c & 0xF8) == 0xF0) {
                if (i + 2 >= len) break;
                cp = (c & 0x07) << 18;
                cp |= (utf8[i++] & 0x3F) << 12;
                cp |= (utf8[i++] & 0x3F) << 6;
                cp |= (utf8[i++] & 0x3F);
            }

            if (cp <= 0xFFFF) {
                utf16.push_back((char16_t)cp);
            } else if (cp <= 0x10FFFF) {
                cp -= 0x10000;
                utf16.push_back((char16_t)((cp >> 10) + 0xD800));
                utf16.push_back((char16_t)((cp & 0x3FF) + 0xDC00));
            }
        }
        return utf16;
    }

    std::string Utf16ToUtf8(const std::u16string& utf16) {
        std::string utf8;
        size_t i = 0;
        size_t len = utf16.length();
        while (i < len) {
            uint32_t cp = utf16[i++];
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (i < len) {
                    uint32_t low = utf16[i];
                    if (low >= 0xDC00 && low <= 0xDFFF) {
                        cp = ((cp - 0xD800) << 10) + (low - 0xDC00) + 0x10000;
                        i++;
                    }
                }
            }

            if (cp <= 0x7F) {
                utf8.push_back((char)cp);
            } else if (cp <= 0x7FF) {
                utf8.push_back((char)(0xC0 | (cp >> 6)));
                utf8.push_back((char)(0x80 | (cp & 0x3F)));
            } else if (cp <= 0xFFFF) {
                utf8.push_back((char)(0xE0 | (cp >> 12)));
                utf8.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                utf8.push_back((char)(0x80 | (cp & 0x3F)));
            } else if (cp <= 0x10FFFF) {
                utf8.push_back((char)(0xF0 | (cp >> 18)));
                utf8.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                utf8.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                utf8.push_back((char)(0x80 | (cp & 0x3F)));
            }
        }
        return utf8;
    }

    void ClearStringCache() {
        std::vector<uintptr_t> handlesToFree;
        {
            std::lock_guard<std::mutex> lock(g_stringCacheMutex);
            handlesToFree.reserve(g_stringCache.size());
            for (const auto& kv : g_stringCache) {
                if (kv.second.gcHandle != 0) {
                    handlesToFree.push_back(kv.second.gcHandle);
                }
            }
            g_stringCache.clear();
        }
        if (Il2Cpp::il2cpp_gchandle_free) {
            for (uintptr_t h : handlesToFree) {
                Il2Cpp::il2cpp_gchandle_free(h);
            }
        }
    }

    std::string Il2CppStringToUtf8(Il2CppString* str) {
        if (!str || (uintptr_t)str < 0x10000) return "";
        int32_t len = 0;
        if (!SafeReadInt32(&str->length, &len) || len <= 0 || len > (1 << 20)) return "";
        const uint16_t* charsPtr = (const uint16_t*)str->chars;
        uint16_t probe = 0;
        if (!SafeReadMemory(&charsPtr[0], &probe)) return "";
        if (len > 1 && !SafeReadMemory(&charsPtr[len - 1], &probe)) return "";
        for (int32_t off = 2048; off < len - 1; off += 2048) {
            if (!SafeReadMemory(&charsPtr[off], &probe)) return "";
        }
        std::u16string u16((const char16_t*)charsPtr, (size_t)len);
        return Utf16ToUtf8(u16);
    }

    Il2CppString* Utf8ToIl2CppString(const std::string& str) {
        if (!Il2Cpp::il2cpp_string_new_utf16) return nullptr;

        const bool canCache = (str.size() <= kMaxCacheableStringBytes &&
                               Il2Cpp::il2cpp_gchandle_new != nullptr &&
                               Il2Cpp::il2cpp_gchandle_free != nullptr);
        if (canCache) {
            std::lock_guard<std::mutex> lock(g_stringCacheMutex);
            auto it = g_stringCache.find(str);
            if (it != g_stringCache.end() && it->second.str != nullptr) {
                int32_t checkLen = 0;
                if (SafeReadInt32(&it->second.str->length, &checkLen) && checkLen >= 0) {
                    return it->second.str;
                }
                g_stringCache.erase(it);
            }
        }

        if (Il2Cpp::il2cpp_thread_attach && Il2Cpp::il2cpp_domain_get) {
            Il2CppDomain* domain = Il2Cpp::il2cpp_domain_get();
            if (domain) {
                Il2Cpp::il2cpp_thread_attach(domain);
            }
        }
        std::u16string wstr = Utf8ToUtf16(str);
        Il2CppString* created = Il2Cpp::il2cpp_string_new_utf16((const Il2CppChar*)wstr.c_str(), (int32_t)wstr.length());
        if (!created || !canCache) return created;

        {
            std::lock_guard<std::mutex> lock(g_stringCacheMutex);
            if (g_stringCache.size() >= kMaxStringCacheEntries) {
                return created;
            }
        }

        uintptr_t handle = Il2Cpp::il2cpp_gchandle_new((Il2CppObject*)created, true);
        if (handle == 0) return created;

        uintptr_t duplicateHandle = 0;
        Il2CppString* result = created;
        {
            std::lock_guard<std::mutex> lock(g_stringCacheMutex);
            auto existing = g_stringCache.find(str);
            if (existing != g_stringCache.end() && existing->second.str != nullptr) {
                duplicateHandle = handle;
                result = existing->second.str;
            } else if (g_stringCache.size() >= kMaxStringCacheEntries) {
                duplicateHandle = handle;
            } else {
                g_stringCache.emplace(str, CachedIl2CppString{ created, handle });
            }
        }

        if (duplicateHandle != 0) {
            Il2Cpp::il2cpp_gchandle_free(duplicateHandle);
        }
        return result;
    }

    bool ContainsJapanese(const std::string& text) {
        std::u16string wtext = Utf8ToUtf16(text);
        for (char16_t ch : wtext) {
            // Hiragana: 0x3040 - 0x309F
            // Katakana: 0x30A0 - 0x30FF
            // CJK Unified Ideographs: 0x4E00 - 0x9FFF
            // Fullwidth punctuation: 0x3000 - 0x303F
            if ((ch >= 0x3040 && ch <= 0x309F) ||
                (ch >= 0x30A0 && ch <= 0x30FF) ||
                (ch >= 0x4E00 && ch <= 0x9FFF) ||
                (ch >= 0x3000 && ch <= 0x303F)) {
                return true;
            }
        }
        return false;
    }

#ifdef _WIN32
    static void SafeTouchPage(uintptr_t page) {
        if (!Il2Cpp::il2cpp_class_is_valuetype) return;
        __try {
            Il2Cpp::il2cpp_class_is_valuetype((Il2CppClass*)page);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
#endif

    void UnpackClass(Il2CppClass* klass) {
        if (!klass) return;
#ifdef _WIN32
        uintptr_t uptr = (uintptr_t)klass;
        uintptr_t mask = ~(4096 - 1);
        SafeTouchPage((uptr - 0x100) & mask);
        SafeTouchPage(uptr & mask);
        SafeTouchPage((uptr + 0x100) & mask);
#endif
    }

    void UnpackClass(const char* assemblyName, const char* namespaceName, const char* className) {
        Il2CppClass* klass = GetClass(assemblyName, namespaceName, className);
        if (klass) UnpackClass(klass);
    }

    void UnpackAll() {
#ifdef _WIN32
        // On Windows with ConeShell, unpack all loaded classes into memory
        if (!Il2Cpp::il2cpp_domain_get || !Il2Cpp::il2cpp_domain_get_assemblies || !Il2Cpp::il2cpp_assembly_get_image) {
            return;
        }
        Il2CppDomain* domain = Il2Cpp::il2cpp_domain_get();
        if (!domain) return;
        size_t count = 0;
        const Il2CppAssembly** assemblies = Il2Cpp::il2cpp_domain_get_assemblies(domain, &count);
        if (!assemblies) return;
        for (size_t i = 0; i < count; ++i) {
            const Il2CppImage* image = Il2Cpp::il2cpp_assembly_get_image(assemblies[i]);
            if (!image || !Il2Cpp::il2cpp_image_get_class_count || !Il2Cpp::il2cpp_image_get_class) continue;
            size_t classCount = Il2Cpp::il2cpp_image_get_class_count(image);
            for (size_t j = 0; j < classCount; ++j) {
                Il2CppClass* klass = Il2Cpp::il2cpp_image_get_class(image, j);
                if (klass) UnpackClass(klass);
            }
        }
#endif
    }
}
