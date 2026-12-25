#pragma once

#include "guest_cpu.h"
#include "guest_memory.h"
#include "thunk_registry.h"

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace blhost {

struct Elf32Module {
    uint32_t handle = 0;
    std::string name;
    std::string path;
    uint32_t base_addr = 0;
    uint32_t load_bias = 0;
    uint32_t image_size = 0;

    uint32_t init_func = 0;
    std::vector<uint32_t> init_array;
    std::vector<std::string> needed;

    std::unordered_map<std::string, uint32_t> exports;
    std::unordered_map<std::string, uint32_t> sym_entry_addrs;

    size_t reloc_total = 0;
    size_t reloc_relative = 0;
    size_t reloc_resolved_guest = 0;
    size_t reloc_resolved_thunk = 0;
    size_t reloc_weak_undef = 0;
    size_t reloc_unresolved = 0;
    bool used_android_packed_rel = false;
    bool constructors_ran = false;

    std::set<std::string> unresolved_symbols;
};

class Elf32Loader {
public:
    Elf32Loader(GuestMemory& memory, ThunkRegistry& thunks);

    // Loads and relocates an ARM32 ELF shared object into GuestMemory.
    // Does not execute .init_array automatically; call RunConstructors() separately.
    Elf32Module* LoadModule(const std::string& path, std::string* err_out = nullptr);

    // Runs DT_INIT and DT_INIT_ARRAY constructors on GuestCpu.
    bool RunConstructors(Elf32Module& mod, GuestCpu& cpu, std::string* err_out = nullptr);

    // Looks up an exported symbol across all loaded guest modules.
    uint32_t FindGlobalSymbol(const std::string& name) const;
    uint32_t FindSymbolInModule(uint32_t handle, const std::string& name) const;
    Elf32Module* FindModuleByName(const std::string& name);
    Elf32Module* FindModuleByHandle(uint32_t handle);

    // Reverse lookup (used by dladdr / bl_dumpVtable).
    bool FindSymbolByAddress(uint32_t addr,
                             std::string* mod_name,
                             uint32_t* mod_base,
                             std::string* sym_name,
                             uint32_t* sym_addr) const;

    const std::vector<std::unique_ptr<Elf32Module>>& Modules() const { return modules_; }

private:
    bool ApplyRelEntry(Elf32Module& mod,
                       uint32_t symtab_addr,
                       uint32_t strtab_addr,
                       uint32_t sym_count,
                       uint32_t r_offset,
                       uint32_t r_info);

    GuestMemory& memory_;
    ThunkRegistry& thunks_;
    std::vector<std::unique_ptr<Elf32Module>> modules_;
    std::unordered_map<std::string, uint32_t> global_exports_;
    std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> global_sym_entries_;  // name -> (load_bias, sym_entry_vaddr)
    std::unordered_map<std::string, bool> global_export_is_strong_;
    uint32_t next_soinfo_slot_ = 0;
};

}  // namespace blhost
