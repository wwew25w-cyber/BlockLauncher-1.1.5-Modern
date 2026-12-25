#pragma once
#include <elf.h>

#ifndef BL_ELF_COMPAT_DEFINED
#define BL_ELF_COMPAT_DEFINED
typedef Elf32_Addr Elf_Addr;
typedef Elf32_Dyn  Elf_Dyn;
typedef Elf32_Phdr Elf_Phdr;
typedef Elf32_Rel  Elf_Rel;
typedef Elf32_Rela Elf_Rela;
typedef Elf32_Sym  Elf_Sym;
typedef Elf32_Word Elf_Word;
#endif
