#pragma once
#include "il2cpp_api.h"
#include <string>
#include <vector>

namespace Il2CppUtils {
    Il2CppClass* GetClass(const char* assemblyName, const char* namespaceName, const char* className);
    void* GetMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount);
    void* GetMethodAddr(const char* assemblyName, const char* namespaceName, const char* className, const char* methodName, int argsCount);
    const MethodInfo* FindMethod(Il2CppClass* klass, const char* methodName, int argsCount, const char* firstParamName = nullptr);
    void* FindMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount, const char* firstParamName = nullptr);
    void* FindMethodAddr(const char* assemblyName, const char* namespaceName, const char* className, const char* methodName, int argsCount, const char* firstParamName = nullptr);

    std::string Il2CppStringToUtf8(Il2CppString* str);
    std::u16string Utf8ToUtf16(const std::string& utf8);
    std::string Utf16ToUtf8(const std::u16string& utf16);
    Il2CppString* Utf8ToIl2CppString(const std::string& str);
    void ClearStringCache();

    bool ContainsJapanese(const std::string& text);
    void UnpackAll();
    void UnpackClass(Il2CppClass* klass);
    void UnpackClass(const char* assemblyName, const char* namespaceName, const char* className);
}
