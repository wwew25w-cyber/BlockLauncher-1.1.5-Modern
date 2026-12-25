#include "elf32_loader.h"
#include "bl_log.h"

#include <algorithm>
#include <cstring>
#include <elf.h>
#include <fstream>
#include <vector>

namespace blhost {

namespace {

constexpr uint32_t kDtAndroidRel = 0x6000000Fu;
constexpr uint32_t kDtAndroidRelSz = 0x60000010u;

constexpr uint32_t kRArmNone = 0;
constexpr uint32_t kRArmAbs32 = 2;
constexpr uint32_t kRArmCopy = 20;
constexpr uint32_t kRArmGlobDat = 21;
constexpr uint32_t kRArmJumpSlot = 22;
constexpr uint32_t kRArmRelative = 23;

std::string BaseName(const std::string& path) {
    auto pos = path.find_last_of('/');
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

class Sleb128Reader {
public:
    Sleb128Reader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    bool Read(int64_t& out) {
        int64_t result = 0;
        unsigned shift = 0;
        uint8_t byte = 0;
        while (pos_ < size_) {
            byte = data_[pos_++];
            result |= static_cast<int64_t>(byte & 0x7Fu) << shift;
            shift += 7;
            if ((byte & 0x80u) == 0) {
                if (shift < 64 && (byte & 0x40u) != 0) {
                    result |= -(static_cast<int64_t>(1) << shift);
                }
                out = result;
                return true;
            }
            if (shift >= 64) return false;
        }
        return false;
    }

private:
    const uint8_t* data_;
    size_t size_;
    size_t pos_ = 0;
};

}  // namespace

Elf32Loader::Elf32Loader(GuestMemory& memory, ThunkRegistry& thunks)
    : memory_(memory), thunks_(thunks) {}

Elf32Module* Elf32Loader::FindModuleByName(const std::string& name) {
    std::string target = BaseName(name);
    for (auto& m : modules_) {
        if (m->name == target || m->path == name) {
            return m.get();
        }
    }
    return nullptr;
}

Elf32Module* Elf32Loader::FindModuleByHandle(uint32_t handle) {
    for (auto& m : modules_) {
        if (m->handle == handle) return m.get();
    }
    return nullptr;
}

uint32_t Elf32Loader::FindGlobalSymbol(const std::string& name) const {
    auto sit = global_sym_entries_.find(name);
    if (sit != global_sym_entries_.end()) {
        uint32_t load_bias = sit->second.first;
        uint32_t sym_entry = sit->second.second;
        uint32_t live_st_value = memory_.Read32(sym_entry + 4u);
        return load_bias + live_st_value;
    }
    auto it = global_exports_.find(name);
    return it != global_exports_.end() ? it->second : 0;
}

uint32_t Elf32Loader::FindSymbolInModule(uint32_t handle, const std::string& name) const {
    if (handle == 0) {
        if (uint32_t g = FindGlobalSymbol(name)) return g;
        return thunks_.Resolve(name);
    }
    for (const auto& m : modules_) {
        if (m->handle == handle) {
            auto sit = m->sym_entry_addrs.find(name);
            if (sit != m->sym_entry_addrs.end()) {
                uint32_t live_st_value = memory_.Read32(sit->second + 4u);
                return m->load_bias + live_st_value;
            }
            auto it = m->exports.find(name);
            return it != m->exports.end() ? it->second : 0;
        }
    }
    return 0;
}

bool Elf32Loader::ApplyRelEntry(Elf32Module& mod,
                                uint32_t symtab_addr,
                                uint32_t strtab_addr,
                                uint32_t sym_count,
                                uint32_t r_offset,
                                uint32_t r_info) {
    const uint32_t r_type = ELF32_R_TYPE(r_info);
    const uint32_t sym_idx = ELF32_R_SYM(r_info);
    const uint32_t target_addr = mod.load_bias + r_offset;
    mod.reloc_total++;

    if (r_type == kRArmNone) {
        return true;
    }

    if (r_type == kRArmRelative) {
        uint32_t val = memory_.Read32(target_addr);
        memory_.Write32(target_addr, val + mod.load_bias);
        mod.reloc_relative++;
        return true;
    }

    if (sym_idx >= sym_count) {
        LogWarn("[%s] Relocation sym_idx %u >= sym_count %u", mod.name.c_str(), sym_idx, sym_count);
        return false;
    }

    Elf32_Sym sym{};
    memory_.ReadBytes(symtab_addr + sym_idx * sizeof(Elf32_Sym), &sym, sizeof(sym));
    std::string sym_name = sym.st_name ? memory_.ReadCString(strtab_addr + sym.st_name, 2048) : "";
    const uint8_t bind = ELF32_ST_BIND(sym.st_info);

    uint32_t resolved = 0;
    if (bind == STB_LOCAL || (sym.st_shndx != SHN_UNDEF && sym_name.empty())) {
        resolved = mod.load_bias + sym.st_value;
        mod.reloc_resolved_guest++;
    } else if (sym.st_shndx != SHN_UNDEF) {
        // Defined symbol: allow global interposition, default to own definition
        uint32_t g = FindGlobalSymbol(sym_name);
        resolved = g ? g : (mod.load_bias + sym.st_value);
        mod.reloc_resolved_guest++;
    } else {
        // External undefined symbol
        if (uint32_t g = FindGlobalSymbol(sym_name)) {
            resolved = g;
            mod.reloc_resolved_guest++;
        } else if (uint32_t t = thunks_.Resolve(sym_name)) {
            resolved = t;
            mod.reloc_resolved_thunk++;
        } else if (bind == STB_WEAK) {
            resolved = 0;
            mod.reloc_weak_undef++;
        } else {
            resolved = thunks_.GetOrCreateMissingStub(sym_name);
            mod.reloc_unresolved++;
            mod.unresolved_symbols.insert(sym_name);
        }
    }

    switch (r_type) {
        case kRArmGlobDat:
        case kRArmJumpSlot:
            memory_.Write32(target_addr, resolved);
            return true;
        case kRArmAbs32: {
            uint32_t addend = memory_.Read32(target_addr);
            memory_.Write32(target_addr, addend + resolved);
            return true;
        }
        case kRArmCopy:
            if (resolved != 0 && sym.st_size > 0) {
                std::vector<uint8_t> tmp(sym.st_size);
                memory_.ReadBytes(resolved, tmp.data(), sym.st_size);
                memory_.WriteBytes(target_addr, tmp.data(), sym.st_size);
            }
            return true;
        default:
            LogWarn("[%s] Unhandled ARM32 reloc type %u for '%s'",
                    mod.name.c_str(), r_type, sym_name.c_str());
            return true;
    }
}

Elf32Module* Elf32Loader::LoadModule(const std::string& path, std::string* err_out) {
    if (Elf32Module* existing = FindModuleByName(path)) {
        return existing;
    }

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        if (err_out) *err_out = "Cannot open ELF file: " + path;
        return nullptr;
    }
    const size_t file_size = static_cast<size_t>(file.tellg());
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> raw(file_size);
    file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(file_size));
    if (!file || file_size < sizeof(Elf32_Ehdr)) {
        if (err_out) *err_out = "Failed to read ELF file: " + path;
        return nullptr;
    }

    Elf32_Ehdr ehdr{};
    std::memcpy(&ehdr, raw.data(), sizeof(ehdr));
    if (std::memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0 ||
        ehdr.e_ident[EI_CLASS] != ELFCLASS32 ||
        ehdr.e_machine != EM_ARM) {
        if (err_out) *err_out = "Not an ARM32 ELF32 shared library: " + path;
        return nullptr;
    }

    std::vector<Elf32_Phdr> phdrs(ehdr.e_phnum);
    std::memcpy(phdrs.data(), raw.data() + ehdr.e_phoff, phdrs.size() * sizeof(Elf32_Phdr));

    uint32_t min_vaddr = 0xFFFFFFFFu;
    uint32_t max_vaddr = 0;
    Elf32_Phdr dyn_phdr{};
    bool has_dyn = false;

    for (const auto& ph : phdrs) {
        if (ph.p_type == PT_LOAD) {
            uint32_t seg_start = ph.p_vaddr & ~GuestMemory::kPageMask;
            uint32_t seg_end = (ph.p_vaddr + ph.p_memsz + GuestMemory::kPageMask) & ~GuestMemory::kPageMask;
            if (seg_start < min_vaddr) min_vaddr = seg_start;
            if (seg_end > max_vaddr) max_vaddr = seg_end;
        } else if (ph.p_type == PT_DYNAMIC) {
            dyn_phdr = ph;
            has_dyn = true;
        }
    }

    if (min_vaddr >= max_vaddr) {
        if (err_out) *err_out = "No valid PT_LOAD segments in " + path;
        return nullptr;
    }

    const uint32_t span = max_vaddr - min_vaddr;
    const uint32_t base_addr = memory_.AllocElfRange(span);
    if (base_addr == 0) {
        if (err_out) *err_out = "Out of ELF virtual address space for " + path;
        return nullptr;
    }
    const uint32_t load_bias = base_addr - min_vaddr;

    // Map and populate all PT_LOAD segments
    for (const auto& ph : phdrs) {
        if (ph.p_type != PT_LOAD) continue;
        uint32_t dst_vaddr = load_bias + ph.p_vaddr;
        if (!memory_.MapRegion(dst_vaddr, ph.p_memsz)) {
            if (err_out) *err_out = "Failed to map PT_LOAD segment for " + path;
            return nullptr;
        }
        if (ph.p_filesz > 0) {
            if (ph.p_offset + ph.p_filesz > raw.size()) {
                if (err_out) *err_out = "Truncated PT_LOAD segment in " + path;
                return nullptr;
            }
            memory_.WriteBytes(dst_vaddr, raw.data() + ph.p_offset, ph.p_filesz);
        }
        // mmap anonymous pages are already zero-filled for .bss tail [p_filesz..p_memsz)
    }

    auto mod = std::make_unique<Elf32Module>();
    uint32_t soinfo_addr = GuestMemory::kSoinfoBase + (next_soinfo_slot_++ * 0x200u);
    mod->handle = soinfo_addr;
    mod->name = BaseName(path);
    mod->path = path;
    mod->base_addr = base_addr;
    mod->load_bias = load_bias;
    mod->image_size = span;

    // Parse PT_DYNAMIC
    uint32_t symtab_addr = 0;
    uint32_t strtab_addr = 0;
    uint32_t hash_addr = 0;
    uint32_t gnu_hash_addr = 0;
    uint32_t rel_addr = 0;
    uint32_t rel_sz = 0;
    uint32_t jmprel_addr = 0;
    uint32_t jmprel_sz = 0;
    uint32_t android_rel_addr = 0;
    uint32_t android_rel_sz = 0;
    uint32_t init_array_addr = 0;
    uint32_t init_array_sz = 0;
    std::vector<uint32_t> needed_offs;

    if (has_dyn) {
        const uint32_t dyn_base = load_bias + dyn_phdr.p_vaddr;
        const size_t dyn_count = dyn_phdr.p_filesz / sizeof(Elf32_Dyn);
        for (size_t i = 0; i < dyn_count; ++i) {
            Elf32_Dyn d{};
            memory_.ReadBytes(dyn_base + static_cast<uint32_t>(i * sizeof(Elf32_Dyn)), &d, sizeof(d));
            if (d.d_tag == DT_NULL) break;
            switch (static_cast<uint32_t>(d.d_tag)) {
                case DT_SYMTAB: symtab_addr = load_bias + d.d_un.d_ptr; break;
                case DT_STRTAB: strtab_addr = load_bias + d.d_un.d_ptr; break;
                case DT_HASH: hash_addr = load_bias + d.d_un.d_ptr; break;
                case DT_GNU_HASH: gnu_hash_addr = load_bias + d.d_un.d_ptr; break;
                case DT_REL: rel_addr = load_bias + d.d_un.d_ptr; break;
                case DT_RELSZ: rel_sz = d.d_un.d_val; break;
                case DT_JMPREL: jmprel_addr = load_bias + d.d_un.d_ptr; break;
                case DT_PLTRELSZ: jmprel_sz = d.d_un.d_val; break;
                case kDtAndroidRel: android_rel_addr = load_bias + d.d_un.d_ptr; break;
                case kDtAndroidRelSz: android_rel_sz = d.d_un.d_val; break;
                case DT_INIT: mod->init_func = d.d_un.d_ptr ? (load_bias + d.d_un.d_ptr) : 0; break;
                case DT_INIT_ARRAY: init_array_addr = load_bias + d.d_un.d_ptr; break;
                case DT_INIT_ARRAYSZ: init_array_sz = d.d_un.d_val; break;
                case DT_NEEDED: needed_offs.push_back(d.d_un.d_val); break;
                default: break;
            }
        }
    }

    for (uint32_t off : needed_offs) {
        if (strtab_addr) {
            mod->needed.push_back(memory_.ReadCString(strtab_addr + off, 512));
        }
    }

    if (init_array_addr && init_array_sz >= 4) {
        size_t count = init_array_sz / 4;
        for (size_t i = 0; i < count; ++i) {
            uint32_t fn = memory_.Read32(init_array_addr + static_cast<uint32_t>(i * 4));
            if (fn != 0 && fn != 0xFFFFFFFFu) {
                mod->init_array.push_back(fn);
            }
        }
    }

    // Determine dynamic symbol count
    uint32_t sym_count = 0;
    if (hash_addr != 0) {
        sym_count = memory_.Read32(hash_addr + 4);  // nchain
    } else if (gnu_hash_addr != 0) {
        uint32_t nbuckets = memory_.Read32(gnu_hash_addr + 0);
        uint32_t symoffset = memory_.Read32(gnu_hash_addr + 4);
        uint32_t bloom_size = memory_.Read32(gnu_hash_addr + 8);
        uint32_t buckets_addr = gnu_hash_addr + 16 + bloom_size * 4u;
        uint32_t chains_addr = buckets_addr + nbuckets * 4u;
        uint32_t max_sym = symoffset;
        for (uint32_t b = 0; b < nbuckets; ++b) {
            uint32_t idx = memory_.Read32(buckets_addr + b * 4u);
            if (idx > max_sym) max_sym = idx;
        }
        if (max_sym >= symoffset) {
            uint32_t cur = max_sym;
            while (true) {
                uint32_t chain_val = memory_.Read32(chains_addr + (cur - symoffset) * 4u);
                if ((chain_val & 1u) != 0) {
                    sym_count = cur + 1;
                    break;
                }
                ++cur;
                if (cur > 500000) break;
            }
        }
    } else if (strtab_addr > symtab_addr) {
        sym_count = (strtab_addr - symtab_addr) / sizeof(Elf32_Sym);
    }

    // Index exported symbols BEFORE applying relocations (allows self-resolution)
    if (symtab_addr && strtab_addr && sym_count > 0) {
        for (uint32_t i = 1; i < sym_count; ++i) {
            Elf32_Sym sym{};
            memory_.ReadBytes(symtab_addr + i * sizeof(Elf32_Sym), &sym, sizeof(sym));
            if (sym.st_shndx == SHN_UNDEF || sym.st_name == 0) continue;
            uint8_t bind = ELF32_ST_BIND(sym.st_info);
            if (bind != STB_GLOBAL && bind != STB_WEAK) continue;

            std::string name = memory_.ReadCString(strtab_addr + sym.st_name, 2048);
            if (name.empty()) continue;
            uint32_t sym_entry_addr = symtab_addr + i * static_cast<uint32_t>(sizeof(Elf32_Sym));
            uint32_t addr = load_bias + sym.st_value;
            mod->exports[name] = addr;
            mod->sym_entry_addrs[name] = sym_entry_addr;

            bool is_strong = (bind == STB_GLOBAL);
            auto it = global_exports_.find(name);
            if (it == global_exports_.end() || (is_strong && !global_export_is_strong_[name])) {
                global_exports_[name] = addr;
                global_sym_entries_[name] = {load_bias, sym_entry_addr};
                global_export_is_strong_[name] = is_strong;
            }
        }
    }

    // Apply DT_REL
    if (rel_addr && rel_sz >= sizeof(Elf32_Rel)) {
        size_t count = rel_sz / sizeof(Elf32_Rel);
        for (size_t i = 0; i < count; ++i) {
            Elf32_Rel rel{};
            memory_.ReadBytes(rel_addr + static_cast<uint32_t>(i * sizeof(Elf32_Rel)), &rel, sizeof(rel));
            ApplyRelEntry(*mod, symtab_addr, strtab_addr, sym_count, rel.r_offset, rel.r_info);
        }
    }

    // Apply DT_ANDROID_REL (APS2 packed SLEB128 relocations if present)
    if (android_rel_addr && android_rel_sz > 4) {
        std::vector<uint8_t> packed(android_rel_sz);
        memory_.ReadBytes(android_rel_addr, packed.data(), android_rel_sz);
        if (std::memcmp(packed.data(), "APS2", 4) == 0) {
            mod->used_android_packed_rel = true;
            Sleb128Reader reader(packed.data() + 4, packed.size() - 4);
            int64_t num_relocs = 0;
            int64_t r_offset = 0;
            if (reader.Read(num_relocs) && reader.Read(r_offset)) {
                int64_t remaining = num_relocs;
                while (remaining > 0) {
                    int64_t group_size = 0, group_flags = 0;
                    if (!reader.Read(group_size) || !reader.Read(group_flags)) break;
                    int64_t group_r_offset_delta = 0;
                    int64_t group_r_info = 0;
                    const bool grouped_by_info = (group_flags & 1) != 0;
                    const bool grouped_by_offset_delta = (group_flags & 2) != 0;
                    const bool grouped_by_addend = (group_flags & 4) != 0;
                    const bool group_has_addend = (group_flags & 8) != 0;
                    if (grouped_by_offset_delta) reader.Read(group_r_offset_delta);
                    if (grouped_by_info) reader.Read(group_r_info);
                    if (grouped_by_addend && group_has_addend) {
                        int64_t dummy = 0;
                        reader.Read(dummy);
                    }
                    for (int64_t g = 0; g < group_size && remaining > 0; ++g, --remaining) {
                        if (grouped_by_offset_delta) {
                            r_offset += group_r_offset_delta;
                        } else {
                            int64_t delta = 0;
                            reader.Read(delta);
                            r_offset += delta;
                        }
                        int64_t r_info = group_r_info;
                        if (!grouped_by_info) {
                            reader.Read(r_info);
                        }
                        if (group_has_addend && !grouped_by_addend) {
                            int64_t dummy = 0;
                            reader.Read(dummy);
                        }
                        ApplyRelEntry(*mod, symtab_addr, strtab_addr, sym_count,
                                      static_cast<uint32_t>(r_offset),
                                      static_cast<uint32_t>(r_info));
                    }
                }
            }
        }
    }

    // Apply DT_JMPREL (PLT relocations)
    if (jmprel_addr && jmprel_sz >= sizeof(Elf32_Rel)) {
        size_t count = jmprel_sz / sizeof(Elf32_Rel);
        for (size_t i = 0; i < count; ++i) {
            Elf32_Rel rel{};
            memory_.ReadBytes(jmprel_addr + static_cast<uint32_t>(i * sizeof(Elf32_Rel)), &rel, sizeof(rel));
            ApplyRelEntry(*mod, symtab_addr, strtab_addr, sym_count, rel.r_offset, rel.r_info);
        }
    }

    // Re-read DT_INIT_ARRAY AFTER relocations (since R_ARM_RELATIVE fixes up init_array entries!)
    mod->init_array.clear();
    if (init_array_addr && init_array_sz >= 4) {
        size_t count = init_array_sz / 4;
        for (size_t i = 0; i < count; ++i) {
            uint32_t fn = memory_.Read32(init_array_addr + static_cast<uint32_t>(i * 4));
            if (fn != 0 && fn != 0xFFFFFFFFu) {
                mod->init_array.push_back(fn);
            }
        }
    }

    // Populate genuine 32-bit Bionic soinfo/soinfo2 struct at mod->handle for dobby_dlsym, dobby_elfsym, and bl_patch_got!
    {
        std::vector<uint8_t> zeros(0x200u, 0);
        memory_.WriteBytes(soinfo_addr, zeros.data(), zeros.size());
        std::string short_name = mod->name.substr(0, 127);
        memory_.WriteBytes(soinfo_addr + 0x000u, short_name.c_str(), short_name.size() + 1);

        uint32_t phdr_guest = load_bias + ehdr.e_phoff;
        if (!memory_.IsMapped(phdr_guest) && !phdrs.empty()) {
            size_t ph_bytes = phdrs.size() * sizeof(Elf32_Phdr);
            phdr_guest = memory_.GuestMalloc(ph_bytes, 4);
            if (phdr_guest) {
                memory_.WriteBytes(phdr_guest, phdrs.data(), ph_bytes);
            }
        }
        uint32_t nbucket = hash_addr ? memory_.Read32(hash_addr + 0) : 0;
        uint32_t nchain = hash_addr ? memory_.Read32(hash_addr + 4) : 0;
        uint32_t bucket_addr = hash_addr ? (hash_addr + 8u) : 0;
        uint32_t chain_addr = hash_addr ? (hash_addr + 8u + nbucket * 4u) : 0;

        memory_.Write32(soinfo_addr + 0x080u, phdr_guest);
        memory_.Write32(soinfo_addr + 0x084u, ehdr.e_phnum);
        memory_.Write32(soinfo_addr + 0x088u, ehdr.e_entry ? (load_bias + ehdr.e_entry) : 0u);
        memory_.Write32(soinfo_addr + 0x08Cu, load_bias);  // base (used by dobby_dlsym & bl_patch_got)
        memory_.Write32(soinfo_addr + 0x090u, span);
        memory_.Write32(soinfo_addr + 0x098u, has_dyn ? (load_bias + dyn_phdr.p_vaddr) : 0u);
        memory_.Write32(soinfo_addr + 0x0A8u, 1u);  // FLAG_LINKED
        memory_.Write32(soinfo_addr + 0x0ACu, strtab_addr);
        memory_.Write32(soinfo_addr + 0x0B0u, symtab_addr);
        memory_.Write32(soinfo_addr + 0x0B4u, nbucket);
        memory_.Write32(soinfo_addr + 0x0B8u, nchain);
        memory_.Write32(soinfo_addr + 0x0BCu, bucket_addr);
        memory_.Write32(soinfo_addr + 0x0C0u, chain_addr);
        memory_.Write32(soinfo_addr + 0x0C8u, jmprel_addr);
        memory_.Write32(soinfo_addr + 0x0CCu, jmprel_sz / 8u);
        memory_.Write32(soinfo_addr + 0x0D0u, rel_addr);
        memory_.Write32(soinfo_addr + 0x0D4u, rel_sz / 8u);
    }

    LogInfo("Loaded ELF32 %s at 0x%08x (soinfo=0x%08x, bias=0x%08x, size=%u KiB, exports=%zu, relocs=%zu, unresolved=%zu)",
            mod->name.c_str(), mod->base_addr, mod->handle, mod->load_bias, mod->image_size / 1024,
            mod->exports.size(), mod->reloc_total, mod->unresolved_symbols.size());

    Elf32Module* ptr = mod.get();
    modules_.push_back(std::move(mod));
    return ptr;
}

bool Elf32Loader::FindSymbolByAddress(uint32_t addr,
                                      std::string* mod_name,
                                      uint32_t* mod_base,
                                      std::string* sym_name,
                                      uint32_t* sym_addr) const {
    uint32_t clean = addr & ~1u;
    for (const auto& m : modules_) {
        if (clean >= m->base_addr && clean < m->base_addr + m->image_size) {
            if (mod_name) *mod_name = m->name;
            if (mod_base) *mod_base = m->base_addr;
            uint32_t best_addr = 0;
            std::string best_name;
            for (const auto& kv : m->exports) {
                uint32_t s = kv.second & ~1u;
                if (s <= clean && s >= best_addr) {
                    best_addr = s;
                    best_name = kv.first;
                }
            }
            if (sym_name) *sym_name = best_name;
            if (sym_addr) *sym_addr = best_addr;
            return true;
        }
    }
    return false;
}

bool Elf32Loader::RunConstructors(Elf32Module& mod, GuestCpu& cpu, std::string* err_out) {
    if (mod.constructors_ran) return true;
    mod.constructors_ran = true;

    if (mod.init_func != 0) {
        LogInfo("[%s] Calling DT_INIT at 0x%08x", mod.name.c_str(), mod.init_func);
        auto res = cpu.CallGuestFunction(mod.init_func);
        if (!res.ok) {
            if (err_out) *err_out = "DT_INIT failed: " + res.error;
            return false;
        }
    }

    LogInfo("[%s] Running %zu DT_INIT_ARRAY constructors...", mod.name.c_str(), mod.init_array.size());
    for (size_t i = 0; i < mod.init_array.size(); ++i) {
        uint32_t fn = mod.init_array[i];
        auto res = cpu.CallGuestFunction(fn);
        if (!res.ok) {
            char buf[256];
            snprintf(buf, sizeof(buf), "DT_INIT_ARRAY[%zu] (0x%08x) failed: %s",
                     i, fn, res.error.c_str());
            if (err_out) *err_out = buf;
            return false;
        }
    }
    return true;
}

}  // namespace blhost
