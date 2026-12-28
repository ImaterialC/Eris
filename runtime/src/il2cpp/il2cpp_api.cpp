#include "il2cpp/il2cpp_api.h"

#include "core/logger.h"
#include "core/utf.h"

#include <cstring>
#include <mutex>
#include <algorithm>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>

namespace eris::il2cpp::api {

Il2CppDomain* (*il2cpp_domain_get)() = nullptr;
const Il2CppAssembly* (*il2cpp_domain_assembly_open)(Il2CppDomain*, const char*) = nullptr;
const Il2CppImage* (*il2cpp_assembly_get_image)(const Il2CppAssembly*) = nullptr;
Il2CppClass* (*il2cpp_class_from_name)(const Il2CppImage*, const char*, const char*) = nullptr;
const MethodInfo* (*il2cpp_class_get_method_from_name)(Il2CppClass*, const char*, int) = nullptr;
Il2CppString* (*il2cpp_string_new_utf16)(const uint16_t*, int32_t) = nullptr;

const MethodInfo* (*il2cpp_class_get_methods)(Il2CppClass*, void**) = nullptr;
FieldInfo* (*il2cpp_class_get_fields)(Il2CppClass*, void**) = nullptr;
FieldInfo* (*il2cpp_class_get_field_from_name)(Il2CppClass*, const char*) = nullptr;
const char* (*il2cpp_field_get_name)(FieldInfo*) = nullptr;
size_t (*il2cpp_field_get_offset)(FieldInfo*) = nullptr;
Il2CppClass* (*il2cpp_class_get_parent)(Il2CppClass*) = nullptr;
Il2CppClass* (*il2cpp_class_get_element_class)(Il2CppClass*) = nullptr;
Il2CppClass* (*il2cpp_object_get_class)(Il2CppObject*) = nullptr;
decltype(il2cpp_array_element_size) il2cpp_array_element_size = nullptr;
int32_t (*il2cpp_class_array_element_size)(const Il2CppClass*) = nullptr;
int32_t (*il2cpp_class_value_size)(Il2CppClass*, uint32_t*) = nullptr;
uint32_t (*il2cpp_class_instance_size)(Il2CppClass*) = nullptr;
void* (*il2cpp_resolve_icall)(const char*) = nullptr;
Il2CppString* (*il2cpp_string_new)(const char*) = nullptr;
Il2CppThread* (*il2cpp_thread_attach)(Il2CppDomain*) = nullptr;
void* (*il2cpp_method_get_pointer)(const MethodInfo*) = nullptr;
const char* (*il2cpp_method_get_name)(const MethodInfo*) = nullptr;
uint32_t (*il2cpp_method_get_param_count)(const MethodInfo*) = nullptr;
const char* (*il2cpp_method_get_param_name)(const MethodInfo*, uint32_t) = nullptr;
decltype(il2cpp_method_get_flags) il2cpp_method_get_flags = nullptr;
decltype(il2cpp_method_get_param) il2cpp_method_get_param = nullptr;
decltype(il2cpp_method_get_return_type) il2cpp_method_get_return_type = nullptr;
decltype(il2cpp_type_get_name) il2cpp_type_get_name = nullptr;
decltype(il2cpp_free) il2cpp_free = nullptr;
decltype(il2cpp_type_is_byref) il2cpp_type_is_byref = nullptr;
decltype(il2cpp_class_is_valuetype) il2cpp_class_is_valuetype = nullptr;
decltype(il2cpp_class_is_enum) il2cpp_class_is_enum = nullptr;
decltype(il2cpp_class_get_name) il2cpp_class_get_name = nullptr;
decltype(il2cpp_field_get_type) il2cpp_field_get_type = nullptr;
decltype(il2cpp_class_from_type) il2cpp_class_from_type = nullptr;
static decltype(il2cpp_class_from_type) il2cpp_class_from_il2cpp_type = nullptr;
decltype(il2cpp_gc_wbarrier_set_field) il2cpp_gc_wbarrier_set_field = nullptr;
decltype(il2cpp_gchandle_get_target) il2cpp_gchandle_get_target = nullptr;
decltype(il2cpp_gchandle_new_weakref) il2cpp_gchandle_new_weakref = nullptr;
decltype(il2cpp_runtime_invoke) il2cpp_runtime_invoke = nullptr;
decltype(il2cpp_object_unbox) il2cpp_object_unbox = nullptr;
uintptr_t (*il2cpp_gchandle_new)(Il2CppObject*, bool) = nullptr;
void (*il2cpp_gchandle_free)(uintptr_t) = nullptr;
void* (*il2cpp_array_new)(Il2CppClass*, uintptr_t) = nullptr;
Il2CppObject* (*il2cpp_object_new)(Il2CppClass*) = nullptr;

namespace {

InitSummary g_summary;

struct ModuleInfo {
    uintptr_t load_bias = 0;
    std::string path;
};

int PhdrCallback(struct dl_phdr_info* info, size_t /*size*/, void* data) {
    if (!info->dlpi_name || std::strstr(info->dlpi_name, "libil2cpp.so") == nullptr) {
        return 0;
    }
    auto* out = static_cast<ModuleInfo*>(data);
    out->load_bias = static_cast<uintptr_t>(info->dlpi_addr);
    out->path = info->dlpi_name;
    return 1;
}

// Clean ELF64 symbol-table fallback on libil2cpp.so itself (zero hardcoded libunity.so RVAs).
std::unordered_map<std::string, uintptr_t> ScanIl2CppElfSymbols() {
    std::unordered_map<std::string, uintptr_t> out;
    ModuleInfo mod;
    dl_iterate_phdr(PhdrCallback, &mod);
    if (mod.load_bias == 0 || mod.path.empty()) {
        return out;
    }

    // If packed inside an APK (contains "!/"), skip direct open.
    if (mod.path.find("!/") != std::string::npos) {
        return out;
    }

    const int fd = ::open(mod.path.c_str(), O_RDONLY);
    if (fd < 0) return out;

    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(Elf64_Ehdr))) {
        ::close(fd);
        return out;
    }

    void* map = ::mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (map == MAP_FAILED) return out;

    const auto* base = static_cast<const uint8_t*>(map);
    const auto fileSize = static_cast<size_t>(st.st_size);
    const auto* eh = reinterpret_cast<const Elf64_Ehdr*>(base);

    if (std::memcmp(eh->e_ident, ELFMAG, SELFMAG) == 0 &&
        eh->e_ident[EI_CLASS] == ELFCLASS64 &&
        eh->e_shoff != 0 &&
        eh->e_shentsize == sizeof(Elf64_Shdr) &&
        eh->e_shoff + static_cast<size_t>(eh->e_shnum) * sizeof(Elf64_Shdr) <= fileSize) {
        const auto* shdrs = reinterpret_cast<const Elf64_Shdr*>(base + eh->e_shoff);
        for (uint16_t i = 0; i < eh->e_shnum; ++i) {
            const auto& sh = shdrs[i];
            if (sh.sh_type != SHT_DYNSYM && sh.sh_type != SHT_SYMTAB) continue;
            if (sh.sh_link >= eh->e_shnum || sh.sh_entsize != sizeof(Elf64_Sym)) continue;
            if (sh.sh_offset + sh.sh_size > fileSize) continue;

            const auto& strSh = shdrs[sh.sh_link];
            if (strSh.sh_offset + strSh.sh_size > fileSize) continue;

            const auto* syms = reinterpret_cast<const Elf64_Sym*>(base + sh.sh_offset);
            const char* strs = reinterpret_cast<const char*>(base + strSh.sh_offset);
            const size_t count = sh.sh_size / sizeof(Elf64_Sym);

            for (size_t j = 0; j < count; ++j) {
                const auto& sym = syms[j];
                if (sym.st_value == 0 || sym.st_shndx == SHN_UNDEF) continue;
                if (sym.st_name >= strSh.sh_size) continue;
                const char* name = strs + sym.st_name;
                if (std::strncmp(name, "il2cpp_", 7) == 0) {
                    out.emplace(name, mod.load_bias + static_cast<uintptr_t>(sym.st_value));
                }
            }
        }
    }

    ::munmap(map, fileSize);
    return out;
}

struct SymbolDescriptor {
    const char* name;
    void** target;
    bool required;
};

void* FallbackMethodGetPointer(const MethodInfo* method) {
    if (!method) return nullptr;
    return *reinterpret_cast<void* const*>(method);
}

}  // namespace

bool Init(void* libil2cppHandle) {
    if (!libil2cppHandle) {
        log::Error("[Il2CppApi] Null libil2cpp.so handle.");
        return false;
    }

    const SymbolDescriptor descriptors[] = {
        {"il2cpp_domain_get",               reinterpret_cast<void**>(&il2cpp_domain_get),               true},
        {"il2cpp_domain_assembly_open",     reinterpret_cast<void**>(&il2cpp_domain_assembly_open),     true},
        {"il2cpp_assembly_get_image",       reinterpret_cast<void**>(&il2cpp_assembly_get_image),       true},
        {"il2cpp_class_from_name",          reinterpret_cast<void**>(&il2cpp_class_from_name),          true},
        {"il2cpp_class_get_method_from_name", reinterpret_cast<void**>(&il2cpp_class_get_method_from_name), true},
        {"il2cpp_string_new_utf16",         reinterpret_cast<void**>(&il2cpp_string_new_utf16),         true},

        {"il2cpp_class_get_methods",        reinterpret_cast<void**>(&il2cpp_class_get_methods),        false},
        {"il2cpp_class_get_fields",         reinterpret_cast<void**>(&il2cpp_class_get_fields),         false},
        {"il2cpp_class_get_field_from_name", reinterpret_cast<void**>(&il2cpp_class_get_field_from_name), false},
        {"il2cpp_field_get_name",           reinterpret_cast<void**>(&il2cpp_field_get_name),           false},
        {"il2cpp_field_get_offset",         reinterpret_cast<void**>(&il2cpp_field_get_offset),         false},
        {"il2cpp_class_get_parent",         reinterpret_cast<void**>(&il2cpp_class_get_parent),         false},
        {"il2cpp_class_get_element_class",  reinterpret_cast<void**>(&il2cpp_class_get_element_class),  false},
        {"il2cpp_object_get_class",         reinterpret_cast<void**>(&il2cpp_object_get_class),         false},
        {"il2cpp_array_element_size", reinterpret_cast<void**>(&il2cpp_array_element_size), false},
        {"il2cpp_class_array_element_size", reinterpret_cast<void**>(&il2cpp_class_array_element_size), false},
        {"il2cpp_class_value_size",         reinterpret_cast<void**>(&il2cpp_class_value_size),         false},
        {"il2cpp_class_instance_size",      reinterpret_cast<void**>(&il2cpp_class_instance_size),      false},
        {"il2cpp_resolve_icall",            reinterpret_cast<void**>(&il2cpp_resolve_icall),            false},
        {"il2cpp_string_new",               reinterpret_cast<void**>(&il2cpp_string_new),               false},
        {"il2cpp_thread_attach",            reinterpret_cast<void**>(&il2cpp_thread_attach),            false},
        {"il2cpp_method_get_pointer",       reinterpret_cast<void**>(&il2cpp_method_get_pointer),       false},
        {"il2cpp_method_get_name",          reinterpret_cast<void**>(&il2cpp_method_get_name),          false},
        {"il2cpp_method_get_param_count",   reinterpret_cast<void**>(&il2cpp_method_get_param_count),   false},
        {"il2cpp_method_get_param_name",    reinterpret_cast<void**>(&il2cpp_method_get_param_name),    false},
        {"il2cpp_method_get_flags", reinterpret_cast<void**>(&il2cpp_method_get_flags), false},
        {"il2cpp_method_get_param", reinterpret_cast<void**>(&il2cpp_method_get_param), false},
        {"il2cpp_method_get_return_type", reinterpret_cast<void**>(&il2cpp_method_get_return_type), false},
        {"il2cpp_type_get_name", reinterpret_cast<void**>(&il2cpp_type_get_name), false},
        {"il2cpp_free", reinterpret_cast<void**>(&il2cpp_free), false},
        {"il2cpp_type_is_byref", reinterpret_cast<void**>(&il2cpp_type_is_byref), false},
        {"il2cpp_class_is_valuetype", reinterpret_cast<void**>(&il2cpp_class_is_valuetype), false},
        {"il2cpp_class_is_enum", reinterpret_cast<void**>(&il2cpp_class_is_enum), false},
        {"il2cpp_class_get_name", reinterpret_cast<void**>(&il2cpp_class_get_name), false},
        {"il2cpp_field_get_type", reinterpret_cast<void**>(&il2cpp_field_get_type), false},
        {"il2cpp_class_from_il2cpp_type", reinterpret_cast<void**>(&il2cpp_class_from_il2cpp_type), false},
        {"il2cpp_class_from_type", reinterpret_cast<void**>(&il2cpp_class_from_type), false},
        {"il2cpp_gc_wbarrier_set_field", reinterpret_cast<void**>(&il2cpp_gc_wbarrier_set_field), false},
        {"il2cpp_gchandle_get_target", reinterpret_cast<void**>(&il2cpp_gchandle_get_target), false},
        {"il2cpp_gchandle_new_weakref", reinterpret_cast<void**>(&il2cpp_gchandle_new_weakref), false},
        {"il2cpp_runtime_invoke", reinterpret_cast<void**>(&il2cpp_runtime_invoke), false},
        {"il2cpp_object_unbox", reinterpret_cast<void**>(&il2cpp_object_unbox), false},
        {"il2cpp_gchandle_new",             reinterpret_cast<void**>(&il2cpp_gchandle_new),             false},
        {"il2cpp_gchandle_free",            reinterpret_cast<void**>(&il2cpp_gchandle_free),            false},
        {"il2cpp_array_new",                reinterpret_cast<void**>(&il2cpp_array_new),                false},
        {"il2cpp_object_new",               reinterpret_cast<void**>(&il2cpp_object_new),               false},
    };

    size_t resolved = 0;
    size_t missingRequired = 0;
    bool needElfFallback = false;

    for (const auto& d : descriptors) {
        void* sym = dlsym(libil2cppHandle, d.name);
        if (sym) {
            *d.target = sym;
            ++resolved;
        } else {
            needElfFallback = true;
        }
    }

    if (needElfFallback) {
        const auto elfSyms = ScanIl2CppElfSymbols();
        if (!elfSyms.empty()) {
            log::Info("[Il2CppApi] ELF fallback indexed %zu il2cpp_* symbols from libil2cpp.so.", elfSyms.size());
            for (const auto& d : descriptors) {
                if (*d.target) continue;
                auto it = elfSyms.find(d.name);
                if (it != elfSyms.end() && it->second != 0) {
                    *d.target = reinterpret_cast<void*>(it->second);
                    ++resolved;
                    log::Info("[Il2CppApi] Resolved '%s' via ELF symtab fallback.", d.name);
                }
            }
        }
    }

    const size_t total = sizeof(descriptors) / sizeof(descriptors[0]);
    for (const auto& d : descriptors) {
        if (*d.target) continue;
        if (d.required) {
            ++missingRequired;
            log::Error("[Il2CppApi] Missing REQUIRED symbol: %s", d.name);
        } else {
            log::Warn("[Il2CppApi] Missing optional symbol: %s", d.name);
        }
    }

    if (!il2cpp_class_from_type) il2cpp_class_from_type = il2cpp_class_from_il2cpp_type;
    if (!il2cpp_method_get_pointer) {
        il2cpp_method_get_pointer = &FallbackMethodGetPointer;
        log::Info("[Il2CppApi] Using MethodInfo::methodPointer (offset 0x00) fallback for il2cpp_method_get_pointer.");
    }

    g_summary = {resolved, total, missingRequired};
    log::Info("[Il2CppApi] Summary: %zu/%zu resolved (required_missing=%zu).",
              resolved, total, missingRequired);

    if (missingRequired > 0) {
        log::Error("[Il2CppApi] Aborting hook installation — game will continue unmodded.");
        return false;
    }
    return true;
}

InitSummary GetInitSummary() {
    return g_summary;
}

void AttachCurrentThread() {
    if (il2cpp_thread_attach && il2cpp_domain_get) {
        if (Il2CppDomain* domain = il2cpp_domain_get()) {
            il2cpp_thread_attach(domain);
        }
    }
}

Il2CppClass* GetClass(const char* assemblyName, const char* namespaceName, const char* className) {
    if (!il2cpp_domain_get || !il2cpp_domain_assembly_open ||
        !il2cpp_assembly_get_image || !il2cpp_class_from_name) {
        return nullptr;
    }
    Il2CppDomain* domain = il2cpp_domain_get();
    if (!domain) return nullptr;
    const Il2CppAssembly* assembly = il2cpp_domain_assembly_open(domain, assemblyName);
    if (!assembly) return nullptr;
    const Il2CppImage* image = il2cpp_assembly_get_image(assembly);
    if (!image) return nullptr;
    return il2cpp_class_from_name(image, namespaceName, className);
}

void* GetMethodPointer(const MethodInfo* method) {
    if (!method) return nullptr;
    return il2cpp_method_get_pointer ? il2cpp_method_get_pointer(method) : FallbackMethodGetPointer(method);
}

void* GetMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount) {
    if (!klass || !il2cpp_class_get_method_from_name) return nullptr;
    const MethodInfo* m = il2cpp_class_get_method_from_name(klass, methodName, argsCount);
    return GetMethodPointer(m);
}

void* GetMethodAddr(const char* assemblyName, const char* namespaceName, const char* className,
                    const char* methodName, int argsCount) {
    Il2CppClass* klass = GetClass(assemblyName, namespaceName, className);
    return klass ? GetMethodAddr(klass, methodName, argsCount) : nullptr;
}

void* FindMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount,
                     const char* firstParamName) {
    if (!klass || !il2cpp_class_get_methods || !il2cpp_method_get_name) return nullptr;
    void* iter = nullptr;
    const MethodInfo* m = nullptr;
    while ((m = il2cpp_class_get_methods(klass, &iter)) != nullptr) {
        const char* name = il2cpp_method_get_name(m);
        if (!name || std::strcmp(name, methodName) != 0) continue;
        if (argsCount >= 0 && il2cpp_method_get_param_count) {
            if (static_cast<int>(il2cpp_method_get_param_count(m)) != argsCount) continue;
        }
        if (firstParamName && argsCount > 0 && il2cpp_method_get_param_name) {
            const char* p0 = il2cpp_method_get_param_name(m, 0);
            if (!p0 || std::strcmp(p0, firstParamName) != 0) continue;
        }
        return GetMethodPointer(m);
    }
    return nullptr;
}

std::string StringToUtf8(const Il2CppString* str) {
    if (!str || str->length <= 0) return "";
    return utf::Utf16ToUtf8(std::u16string_view(str->chars, static_cast<size_t>(str->length)));
}

Il2CppString* Utf8ToString(std::string_view utf8) {
    if (!il2cpp_string_new_utf16) return nullptr;
    AttachCurrentThread();
    const std::u16string u16 = utf::Utf8ToUtf16(utf8);
    return il2cpp_string_new_utf16(reinterpret_cast<const uint16_t*>(u16.data()),
                                   static_cast<int32_t>(u16.size()));
}

bool StringsEqual(const Il2CppString* a, const Il2CppString* b) {
    if (a == b) return true;
    if (!a || !b || a->length != b->length) return false;
    if (a->length <= 0) return true;
    return std::memcmp(a->chars, b->chars, static_cast<size_t>(a->length) * sizeof(char16_t)) == 0;
}


std::string TypeName(const void* type) {
    if (!type || !il2cpp_type_get_name || !il2cpp_free || !il2cpp_type_is_byref) return {};
    char* name = il2cpp_type_get_name(type);
    if (!name) return {};
    std::string value(name);
    il2cpp_free(name);
    std::replace(value.begin(), value.end(), '/', '+');
    if (value == "EventDelegate+Callback") value = "EventDelegate.Callback";
    if (auto tick = value.find("`1<"); tick != std::string::npos) value.erase(tick, 2);
    if (il2cpp_type_is_byref(type) && !value.empty() && value.back() != '&') value += '&';
    return value;
}

static bool Executable(void* address) {
    if (!address) return false;
    return dl_iterate_phdr([](dl_phdr_info* info, size_t, void* p) -> int {
        if (!info->dlpi_name || !strstr(info->dlpi_name, "libil2cpp.so")) return 0;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const auto& ph = info->dlpi_phdr[i];
            auto start = info->dlpi_addr + ph.p_vaddr;
            auto pc = reinterpret_cast<uintptr_t>(p);
            if (ph.p_type == PT_LOAD && (ph.p_flags & PF_X) && pc >= start && pc - start < ph.p_memsz)
                return 1;
        }
        return 0;
    }, address) == 1;
}

static int Scan(Il2CppClass* owner, const char* name, bool isStatic, const char* result,
                std::initializer_list<const char*> args, const MethodInfo*& match) {
    if (!owner || !il2cpp_class_get_methods || !il2cpp_class_get_parent || !il2cpp_method_get_flags ||
        !il2cpp_method_get_name || !il2cpp_method_get_param_count || !il2cpp_method_get_param ||
        !il2cpp_method_get_return_type || !il2cpp_class_get_name) {
        log::Warn("[330] %s unresolved (metadata)", name);
        return -1;
    }
    int count = 0;
    bool incomplete = false;
    for (auto c = owner; c; c = il2cpp_class_get_parent(c)) {
        const bool inherited = match != nullptr;
        void* cursor = nullptr;
        while (auto m = il2cpp_class_get_methods(c, &cursor)) {
            auto n = il2cpp_method_get_name(m);
            if (!n) { incomplete = true; continue; }
            if (result ? strcmp(n, name) != 0 : strncmp(n, name, strlen(name)) != 0) continue;
            ++count;
            uint32_t impl = 0;
            bool stat = (il2cpp_method_get_flags(m, &impl) & 0x10) != 0;
            auto ret = TypeName(il2cpp_method_get_return_type(m));
            auto argc = il2cpp_method_get_param_count(m);
            bool exact = !inherited && result && stat == isStatic && ret == result && argc == args.size();
            bool valid = !ret.empty();
            std::string sig;
            for (uint32_t i = 0; i < argc; ++i) {
                auto t = TypeName(il2cpp_method_get_param(m, i));
                valid &= !t.empty();
                if (exact && t != args.begin()[i]) exact = false;
                if (i) sig += ',';
                sig += t;
            }
            auto addr = GetMethodPointer(m);
            valid &= Executable(addr);
            log::Info("[330] %s %s %s.%s(%s) %p %s %s", stat ? "static" : "instance",
                      ret.c_str(), il2cpp_class_get_name(c), n, sig.c_str(), addr,
                      il2cpp_method_get_pointer == FallbackMethodGetPointer ? "offset0" : "export",
                      valid ? "resolved only" : "unresolved");
            if (!valid && (!result || exact)) incomplete = true;
            if (exact) {
                if (match && match != m) incomplete = true;
                match = m;
            }
        }
    }
    if (!count) log::Info("[330] %s.%s %s", il2cpp_class_get_name(owner), name,
                          incomplete ? "unresolved" : "absent");
    return incomplete ? -1 : count;
}

int Inventory(Il2CppClass* owner, const char* prefix) {
    const MethodInfo* unused = nullptr;
    return Scan(owner, prefix, false, nullptr, {}, unused);
}

const MethodInfo* Resolve(Il2CppClass* c, const char* name, bool stat, const char* ret,
                          std::initializer_list<const char*> args) {
    const MethodInfo* method = nullptr;
    if (Scan(c, name, stat, ret, args, method) < 0) return nullptr;
    return method;
}

void Observed(const char* route, void* owner) {
    static std::mutex mutex;
    static std::unordered_map<std::string, unsigned> counts;
    static unsigned sequence = 0;
    std::lock_guard lock(mutex);
    unsigned n = ++counts[route];
    ++sequence;
    if (n <= 16 || !(n & (n - 1)))
        log::Info("[330] #%u observed %s count=%u owner=%p", sequence, route, n, owner);
}

}  // namespace eris::il2cpp::api
