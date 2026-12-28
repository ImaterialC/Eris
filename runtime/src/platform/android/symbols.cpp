#include "platform/services.h"
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace eris::platform {
namespace {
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

}  // namespace

void* FindSymbol(void* library, const char* name) {
    if (auto symbol = dlsym(library, name)) return symbol;
    static const auto symbols = ScanIl2CppElfSymbols();
    auto it = symbols.find(name);
    if (it == symbols.end()) return nullptr;
    log::Info("[Il2CppApi] Resolved '%s' via ELF symtab fallback.", name);
    return reinterpret_cast<void*>(it->second);
}

bool Executable(void* address) {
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

}  // namespace eris::platform
