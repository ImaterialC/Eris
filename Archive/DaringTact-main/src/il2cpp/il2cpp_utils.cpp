#include "hook/detour.h"
#include "il2cpp_utils.h"
#include "logger.h"
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <vector>
#include <string.h>

#ifdef _WIN32
#include "platform.h"
#endif

namespace Il2CppUtils {
    static std::mutex g_stringCacheMutex;
    static std::unordered_map<std::string, Il2CppString*> g_stringCache;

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

    std::string Il2CppStringToUtf8(Il2CppString* str) {
        if (!str || str->length <= 0) return "";
        std::u16string u16((const char16_t*)str->chars, str->length);
        return Utf16ToUtf8(u16);
    }

    Il2CppString* Utf8ToIl2CppString(const std::string& str) {
        if (!Il2Cpp::il2cpp_string_new_utf16) return nullptr;
        if (Il2Cpp::il2cpp_thread_attach && Il2Cpp::il2cpp_domain_get) {
            Il2CppDomain* domain = Il2Cpp::il2cpp_domain_get();
            if (domain) {
                Il2Cpp::il2cpp_thread_attach(domain);
            }
        }
        std::u16string wstr = Utf8ToUtf16(str);
#ifdef _WIN32
        return Il2Cpp::il2cpp_string_new_utf16((const wchar_t*)wstr.c_str(), (int32_t)wstr.length());
#else
        return Il2Cpp::il2cpp_string_new_utf16((const uint16_t*)wstr.c_str(), (int32_t)wstr.length());
#endif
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

    static void SafeTouchPage(uintptr_t page) {
#ifdef _WIN32
        if (!Il2Cpp::il2cpp_class_is_valuetype) return;
        __try {
            Il2Cpp::il2cpp_class_is_valuetype((Il2CppClass*)page);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
    }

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
