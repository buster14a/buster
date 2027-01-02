// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// <elf.h> for a build with ftlc, whose library has none and reads a missing system header as an empty file. It has the names that buster uses, by the
// System V ABI's and its x86-64 supplement's numbers; a name that is missing here stops the build where it is used.
#pragma once

#include <stdint.h>

#ifndef ELFMAG
#define ELFMAG "\177ELF"
#endif
#ifndef SELFMAG
#define SELFMAG 4
#endif
#ifndef ELFMAG0
#define ELFMAG0 0x7f
#endif
#ifndef ELFMAG1
#define ELFMAG1 'E'
#endif
#ifndef ELFMAG2
#define ELFMAG2 'L'
#endif
#ifndef ELFMAG3
#define ELFMAG3 'F'
#endif

#ifndef AT_ENTRY
#define AT_ENTRY 9
#endif
#ifndef AT_HWCAP2
#define AT_HWCAP2 26
#endif
#ifndef AT_NULL
#define AT_NULL 0
#endif
#ifndef AT_PHDR
#define AT_PHDR 3
#endif
#ifndef AT_PHENT
#define AT_PHENT 4
#endif
#ifndef AT_PHNUM
#define AT_PHNUM 5
#endif

#ifndef DF_1_NOW
#define DF_1_NOW 1
#endif
#ifndef DF_1_ORIGIN
#define DF_1_ORIGIN 128
#endif
#ifndef DF_1_PIE
#define DF_1_PIE 0x8000000
#endif
#ifndef DF_BIND_NOW
#define DF_BIND_NOW 8
#endif
#ifndef DF_ORIGIN
#define DF_ORIGIN 1
#endif
#ifndef DF_STATIC_TLS
#define DF_STATIC_TLS 16
#endif
#ifndef DF_SYMBOLIC
#define DF_SYMBOLIC 2
#endif
#ifndef DF_TEXTREL
#define DF_TEXTREL 4
#endif

#ifndef DT_BIND_NOW
#define DT_BIND_NOW 24
#endif
#ifndef DT_DEBUG
#define DT_DEBUG 21
#endif
#ifndef DT_FINI
#define DT_FINI 13
#endif
#ifndef DT_FINI_ARRAY
#define DT_FINI_ARRAY 26
#endif
#ifndef DT_FINI_ARRAYSZ
#define DT_FINI_ARRAYSZ 28
#endif
#ifndef DT_FLAGS
#define DT_FLAGS 30
#endif
#ifndef DT_FLAGS_1
#define DT_FLAGS_1 0x6ffffffb
#endif
#ifndef DT_GNU_HASH
#define DT_GNU_HASH 0x6ffffef5
#endif
#ifndef DT_HASH
#define DT_HASH 4
#endif
#ifndef DT_INIT
#define DT_INIT 12
#endif
#ifndef DT_INIT_ARRAY
#define DT_INIT_ARRAY 25
#endif
#ifndef DT_INIT_ARRAYSZ
#define DT_INIT_ARRAYSZ 27
#endif
#ifndef DT_NEEDED
#define DT_NEEDED 1
#endif
#ifndef DT_NULL
#define DT_NULL 0
#endif
#ifndef DT_PREINIT_ARRAY
#define DT_PREINIT_ARRAY 32
#endif
#ifndef DT_PREINIT_ARRAYSZ
#define DT_PREINIT_ARRAYSZ 33
#endif
#ifndef DT_RELA
#define DT_RELA 7
#endif
#ifndef DT_RELACOUNT
#define DT_RELACOUNT 0x6ffffff9
#endif
#ifndef DT_RELAENT
#define DT_RELAENT 9
#endif
#ifndef DT_RELASZ
#define DT_RELASZ 8
#endif
#ifndef DT_RELR
#define DT_RELR 36
#endif
#ifndef DT_RELRENT
#define DT_RELRENT 37
#endif
#ifndef DT_RELRSZ
#define DT_RELRSZ 35
#endif
#ifndef DT_RPATH
#define DT_RPATH 15
#endif
#ifndef DT_RUNPATH
#define DT_RUNPATH 29
#endif
#ifndef DT_SONAME
#define DT_SONAME 14
#endif
#ifndef DT_STRSZ
#define DT_STRSZ 10
#endif
#ifndef DT_STRTAB
#define DT_STRTAB 5
#endif
#ifndef DT_SYMBOLIC
#define DT_SYMBOLIC 16
#endif
#ifndef DT_SYMENT
#define DT_SYMENT 11
#endif
#ifndef DT_SYMTAB
#define DT_SYMTAB 6
#endif
#ifndef DT_TEXTREL
#define DT_TEXTREL 22
#endif
#ifndef DT_VERDEF
#define DT_VERDEF 0x6ffffffc
#endif
#ifndef DT_VERDEFNUM
#define DT_VERDEFNUM 0x6ffffffd
#endif
#ifndef DT_VERNEED
#define DT_VERNEED 0x6ffffffe
#endif
#ifndef DT_VERNEEDNUM
#define DT_VERNEEDNUM 0x6fffffff
#endif
#ifndef DT_VERSYM
#define DT_VERSYM 0x6ffffff0
#endif

#ifndef EI_CLASS
#define EI_CLASS 4
#endif
#ifndef EI_DATA
#define EI_DATA 5
#endif
#ifndef EI_MAG0
#define EI_MAG0 0
#endif
#ifndef EI_MAG1
#define EI_MAG1 1
#endif
#ifndef EI_MAG2
#define EI_MAG2 2
#endif
#ifndef EI_MAG3
#define EI_MAG3 3
#endif
#ifndef EI_NIDENT
#define EI_NIDENT 16
#endif
#ifndef EI_OSABI
#define EI_OSABI 7
#endif
#ifndef EI_VERSION
#define EI_VERSION 6
#endif

#ifndef ELFCLASS32
#define ELFCLASS32 1
#endif

#ifndef ELFCLASS64
#define ELFCLASS64 2
#endif

#ifndef ELFCOMPRESS_ZLIB
#define ELFCOMPRESS_ZLIB 1
#endif
#ifndef ELFCOMPRESS_ZSTD
#define ELFCOMPRESS_ZSTD 2
#endif

#ifndef ELFDATA2LSB
#define ELFDATA2LSB 1
#endif

#ifndef ELFDATA2MSB
#define ELFDATA2MSB 2
#endif

#ifndef ELFOSABI_GNU
#define ELFOSABI_GNU 3
#endif
#ifndef ELFOSABI_NONE
#define ELFOSABI_NONE 0
#endif
#ifndef ELFOSABI_SYSV
#define ELFOSABI_SYSV 0
#endif

#ifndef EM_386
#define EM_386 3
#endif
#ifndef EM_AARCH64
#define EM_AARCH64 183
#endif
#ifndef EM_X86_64
#define EM_X86_64 62
#endif

#ifndef ET_DYN
#define ET_DYN 3
#endif
#ifndef ET_EXEC
#define ET_EXEC 2
#endif
#ifndef ET_REL
#define ET_REL 1
#endif

#ifndef EV_CURRENT
#define EV_CURRENT 1
#endif
#ifndef EV_NONE
#define EV_NONE 0
#endif

#ifndef GRP_COMDAT
#define GRP_COMDAT 1
#endif

#ifndef NT_GNU_BUILD_ID
#define NT_GNU_BUILD_ID 3
#endif
#ifndef NT_GNU_PROPERTY_TYPE_0
#define NT_GNU_PROPERTY_TYPE_0 5
#endif

#ifndef PF_R
#define PF_R 4
#endif
#ifndef PF_W
#define PF_W 2
#endif
#ifndef PF_X
#define PF_X 1
#endif

#ifndef PT_DYNAMIC
#define PT_DYNAMIC 2
#endif
#ifndef PT_GNU_EH_FRAME
#define PT_GNU_EH_FRAME 0x6474e550
#endif
#ifndef PT_GNU_PROPERTY
#define PT_GNU_PROPERTY 0x6474e553
#endif
#ifndef PT_GNU_RELRO
#define PT_GNU_RELRO 0x6474e552
#endif
#ifndef PT_GNU_STACK
#define PT_GNU_STACK 0x6474e551
#endif
#ifndef PT_INTERP
#define PT_INTERP 3
#endif
#ifndef PT_LOAD
#define PT_LOAD 1
#endif
#ifndef PT_NOTE
#define PT_NOTE 4
#endif
#ifndef PT_NULL
#define PT_NULL 0
#endif
#ifndef PT_PHDR
#define PT_PHDR 6
#endif
#ifndef PT_SHLIB
#define PT_SHLIB 5
#endif
#ifndef PT_TLS
#define PT_TLS 7
#endif

#ifndef R_X86_64_16
#define R_X86_64_16 12
#endif
#ifndef R_X86_64_32
#define R_X86_64_32 10
#endif
#ifndef R_X86_64_32S
#define R_X86_64_32S 11
#endif
#ifndef R_X86_64_64
#define R_X86_64_64 1
#endif
#ifndef R_X86_64_8
#define R_X86_64_8 14
#endif
#ifndef R_X86_64_COPY
#define R_X86_64_COPY 5
#endif
#ifndef R_X86_64_DTPMOD64
#define R_X86_64_DTPMOD64 16
#endif
#ifndef R_X86_64_DTPOFF32
#define R_X86_64_DTPOFF32 21
#endif
#ifndef R_X86_64_DTPOFF64
#define R_X86_64_DTPOFF64 17
#endif
#ifndef R_X86_64_GLOB_DAT
#define R_X86_64_GLOB_DAT 6
#endif
#ifndef R_X86_64_GOT32
#define R_X86_64_GOT32 3
#endif
#ifndef R_X86_64_GOT64
#define R_X86_64_GOT64 27
#endif
#ifndef R_X86_64_GOTOFF64
#define R_X86_64_GOTOFF64 25
#endif
#ifndef R_X86_64_GOTPC32
#define R_X86_64_GOTPC32 26
#endif
#ifndef R_X86_64_GOTPC32_TLSDESC
#define R_X86_64_GOTPC32_TLSDESC 34
#endif
#ifndef R_X86_64_GOTPC64
#define R_X86_64_GOTPC64 29
#endif
#ifndef R_X86_64_GOTPCREL
#define R_X86_64_GOTPCREL 9
#endif
#ifndef R_X86_64_GOTPCRELX
#define R_X86_64_GOTPCRELX 41
#endif
#ifndef R_X86_64_GOTTPOFF
#define R_X86_64_GOTTPOFF 22
#endif
#ifndef R_X86_64_IRELATIVE
#define R_X86_64_IRELATIVE 37
#endif
#ifndef R_X86_64_JUMP_SLOT
#define R_X86_64_JUMP_SLOT 7
#endif
#ifndef R_X86_64_NONE
#define R_X86_64_NONE 0
#endif
#ifndef R_X86_64_PC16
#define R_X86_64_PC16 13
#endif
#ifndef R_X86_64_PC32
#define R_X86_64_PC32 2
#endif
#ifndef R_X86_64_PC64
#define R_X86_64_PC64 24
#endif
#ifndef R_X86_64_PC8
#define R_X86_64_PC8 15
#endif
#ifndef R_X86_64_PLT32
#define R_X86_64_PLT32 4
#endif
#ifndef R_X86_64_PLTOFF64
#define R_X86_64_PLTOFF64 31
#endif
#ifndef R_X86_64_RELATIVE
#define R_X86_64_RELATIVE 8
#endif
#ifndef R_X86_64_REX_GOTPCRELX
#define R_X86_64_REX_GOTPCRELX 42
#endif
#ifndef R_X86_64_SIZE32
#define R_X86_64_SIZE32 32
#endif
#ifndef R_X86_64_SIZE64
#define R_X86_64_SIZE64 33
#endif
#ifndef R_X86_64_TLSDESC
#define R_X86_64_TLSDESC 36
#endif
#ifndef R_X86_64_TLSDESC_CALL
#define R_X86_64_TLSDESC_CALL 35
#endif
#ifndef R_X86_64_TLSGD
#define R_X86_64_TLSGD 19
#endif
#ifndef R_X86_64_TLSLD
#define R_X86_64_TLSLD 20
#endif
#ifndef R_X86_64_TPOFF32
#define R_X86_64_TPOFF32 23
#endif
#ifndef R_X86_64_TPOFF64
#define R_X86_64_TPOFF64 18
#endif

#ifndef SHF_ALLOC
#define SHF_ALLOC 2
#endif
#ifndef SHF_COMPRESSED
#define SHF_COMPRESSED 2048
#endif
#ifndef SHF_EXCLUDE
#define SHF_EXCLUDE 0x80000000
#endif
#ifndef SHF_EXECINSTR
#define SHF_EXECINSTR 4
#endif
#ifndef SHF_GNU_RETAIN
#define SHF_GNU_RETAIN 0x200000
#endif
#ifndef SHF_GROUP
#define SHF_GROUP 512
#endif
#ifndef SHF_INFO_LINK
#define SHF_INFO_LINK 64
#endif
#ifndef SHF_LINK_ORDER
#define SHF_LINK_ORDER 128
#endif
#ifndef SHF_MERGE
#define SHF_MERGE 16
#endif
#ifndef SHF_STRINGS
#define SHF_STRINGS 32
#endif
#ifndef SHF_TLS
#define SHF_TLS 1024
#endif
#ifndef SHF_WRITE
#define SHF_WRITE 1
#endif

#ifndef SHN_ABS
#define SHN_ABS 0xfff1
#endif
#ifndef SHN_COMMON
#define SHN_COMMON 0xfff2
#endif
#ifndef SHN_LOPROC
#define SHN_LOPROC 0xff00
#endif
#ifndef SHN_LORESERVE
#define SHN_LORESERVE 0xff00
#endif
#ifndef SHN_UNDEF
#define SHN_UNDEF 0
#endif
#ifndef SHN_XINDEX
#define SHN_XINDEX 0xffff
#endif

#ifndef SHT_DYNAMIC
#define SHT_DYNAMIC 6
#endif
#ifndef SHT_DYNSYM
#define SHT_DYNSYM 11
#endif
#ifndef SHT_FINI_ARRAY
#define SHT_FINI_ARRAY 15
#endif
#ifndef SHT_GNU_HASH
#define SHT_GNU_HASH 0x6ffffff6
#endif
#ifndef SHT_GROUP
#define SHT_GROUP 17
#endif
#ifndef SHT_HASH
#define SHT_HASH 5
#endif
#ifndef SHT_INIT_ARRAY
#define SHT_INIT_ARRAY 14
#endif
#ifndef SHT_NOBITS
#define SHT_NOBITS 8
#endif
#ifndef SHT_NOTE
#define SHT_NOTE 7
#endif
#ifndef SHT_NULL
#define SHT_NULL 0
#endif
#ifndef SHT_PREINIT_ARRAY
#define SHT_PREINIT_ARRAY 16
#endif
#ifndef SHT_PROGBITS
#define SHT_PROGBITS 1
#endif
#ifndef SHT_REL
#define SHT_REL 9
#endif
#ifndef SHT_RELA
#define SHT_RELA 4
#endif
#ifndef SHT_RELR
#define SHT_RELR 19
#endif
#ifndef SHT_STRTAB
#define SHT_STRTAB 3
#endif
#ifndef SHT_SYMTAB
#define SHT_SYMTAB 2
#endif
#ifndef SHT_SYMTAB_SHNDX
#define SHT_SYMTAB_SHNDX 18
#endif
#ifndef SHT_X86_64_UNWIND
#define SHT_X86_64_UNWIND 0x70000001
#endif

#ifndef STB_GLOBAL
#define STB_GLOBAL 1
#endif
#ifndef STB_GNU_UNIQUE
#define STB_GNU_UNIQUE 10
#endif
#ifndef STB_HIPROC
#define STB_HIPROC 15
#endif
#ifndef STB_LOCAL
#define STB_LOCAL 0
#endif
#ifndef STB_LOOS
#define STB_LOOS 10
#endif
#ifndef STB_WEAK
#define STB_WEAK 2
#endif

#ifndef STT_COMMON
#define STT_COMMON 5
#endif
#ifndef STT_FILE
#define STT_FILE 4
#endif
#ifndef STT_FUNC
#define STT_FUNC 2
#endif
#ifndef STT_GNU_IFUNC
#define STT_GNU_IFUNC 10
#endif
#ifndef STT_NOTYPE
#define STT_NOTYPE 0
#endif
#ifndef STT_OBJECT
#define STT_OBJECT 1
#endif
#ifndef STT_SECTION
#define STT_SECTION 3
#endif
#ifndef STT_TLS
#define STT_TLS 6
#endif

#ifndef STV_DEFAULT
#define STV_DEFAULT 0
#endif
#ifndef STV_HIDDEN
#define STV_HIDDEN 2
#endif
#ifndef STV_INTERNAL
#define STV_INTERNAL 1
#endif
#ifndef STV_PROTECTED
#define STV_PROTECTED 3
#endif

#ifndef VER_DEF_CURRENT
#define VER_DEF_CURRENT 1
#endif
#ifndef VER_FLG_BASE
#define VER_FLG_BASE 1
#endif
#ifndef VER_FLG_WEAK
#define VER_FLG_WEAK 2
#endif
#ifndef VER_NDX_GLOBAL
#define VER_NDX_GLOBAL 1
#endif
#ifndef VER_NDX_LOCAL
#define VER_NDX_LOCAL 0
#endif
#ifndef VER_NEED_CURRENT
#define VER_NEED_CURRENT 1
#endif

#ifndef SHT_GNU_verdef
#define SHT_GNU_verdef 0x6ffffffd
#endif
#ifndef SHT_GNU_verneed
#define SHT_GNU_verneed 0x6ffffffe
#endif
#ifndef SHT_GNU_versym
#define SHT_GNU_versym 0x6fffffff
#endif
#ifndef PN_XNUM
#define PN_XNUM 0xffff
#endif

#ifndef ELF32_ST_BIND
#define ELF32_ST_BIND(info) ((uint8_t)(info) >> 4)
#endif
#ifndef ELF32_ST_TYPE
#define ELF32_ST_TYPE(info) ((info) & 15)
#endif
#ifndef ELF32_ST_INFO
#define ELF32_ST_INFO(bind, type) (((bind) << 4) + ((type) & 15))
#endif
#ifndef ELF32_ST_VISIBILITY
#define ELF32_ST_VISIBILITY(other) ((other) & 3)
#endif
#ifndef ELF32_R_SYM
#define ELF32_R_SYM(info) ((info) >> 8)
#endif
#ifndef ELF32_R_TYPE
#define ELF32_R_TYPE(info) ((info) & 255)
#endif
#ifndef ELF32_R_INFO
#define ELF32_R_INFO(symbol, type) (((symbol) << 8) + ((type) & 255))
#endif
#ifndef ELF64_ST_BIND
#define ELF64_ST_BIND(info) ELF32_ST_BIND(info)
#endif
#ifndef ELF64_ST_TYPE
#define ELF64_ST_TYPE(info) ELF32_ST_TYPE(info)
#endif
#ifndef ELF64_ST_INFO
#define ELF64_ST_INFO(bind, type) ELF32_ST_INFO(bind, type)
#endif
#ifndef ELF64_ST_VISIBILITY
#define ELF64_ST_VISIBILITY(other) ELF32_ST_VISIBILITY(other)
#endif
#ifndef ELF64_R_SYM
#define ELF64_R_SYM(info) ((info) >> 32)
#endif
#ifndef ELF64_R_TYPE
#define ELF64_R_TYPE(info) ((info) & 0xffffffff)
#endif
#ifndef ELF64_R_INFO
#define ELF64_R_INFO(symbol, type) ((((uint64_t)(symbol)) << 32) + (type))
#endif

typedef uint16_t Elf64_Half;

typedef uint32_t Elf64_Word;

typedef int32_t Elf64_Sword;

typedef uint64_t Elf64_Xword;

typedef int64_t Elf64_Sxword;

typedef uint64_t Elf64_Addr;

typedef uint64_t Elf64_Off;

typedef uint16_t Elf64_Section;

typedef uint16_t Elf64_Versym;

typedef struct
{
    uint8_t e_ident[EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf64_Ehdr;

typedef struct
{
    uint32_t sh_name;
    uint32_t sh_type;
    uint64_t sh_flags;
    uint64_t sh_addr;
    uint64_t sh_offset;
    uint64_t sh_size;
    uint32_t sh_link;
    uint32_t sh_info;
    uint64_t sh_addralign;
    uint64_t sh_entsize;
} Elf64_Shdr;

typedef struct
{
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} Elf64_Phdr;

typedef struct
{
    uint32_t st_name;
    uint8_t st_info;
    uint8_t st_other;
    uint16_t st_shndx;
    uint64_t st_value;
    uint64_t st_size;
} Elf64_Sym;

typedef struct
{
    uint64_t r_offset;
    uint64_t r_info;
} Elf64_Rel;

typedef struct
{
    uint64_t r_offset;
    uint64_t r_info;
    int64_t r_addend;
} Elf64_Rela;

typedef struct
{
    uint32_t ch_type;
    uint32_t ch_reserved;
    uint64_t ch_size;
    uint64_t ch_addralign;
} Elf64_Chdr;

typedef struct
{
    int64_t d_tag;
    union
    {
        uint64_t d_val;
        uint64_t d_ptr;
    } d_un;
} Elf64_Dyn;

typedef struct
{
    uint32_t n_namesz;
    uint32_t n_descsz;
    uint32_t n_type;
} Elf64_Nhdr;

typedef struct
{
    uint16_t vd_version;
    uint16_t vd_flags;
    uint16_t vd_ndx;
    uint16_t vd_cnt;
    uint32_t vd_hash;
    uint32_t vd_aux;
    uint32_t vd_next;
} Elf64_Verdef;

typedef struct
{
    uint32_t vda_name;
    uint32_t vda_next;
} Elf64_Verdaux;

typedef struct
{
    uint16_t vn_version;
    uint16_t vn_cnt;
    uint32_t vn_file;
    uint32_t vn_aux;
    uint32_t vn_next;
} Elf64_Verneed;

typedef struct
{
    uint32_t vna_hash;
    uint16_t vna_flags;
    uint16_t vna_other;
    uint32_t vna_name;
    uint32_t vna_next;
} Elf64_Vernaux;

typedef struct
{
    uint64_t a_type;
    union
    {
        uint64_t a_val;
    } a_un;
} Elf64_auxv_t;

typedef uint16_t Elf32_Half;

typedef uint32_t Elf32_Word;

typedef int32_t Elf32_Sword;

typedef uint64_t Elf32_Xword;

typedef int64_t Elf32_Sxword;

typedef uint32_t Elf32_Addr;

typedef uint32_t Elf32_Off;

typedef uint16_t Elf32_Section;

typedef uint16_t Elf32_Versym;

typedef struct
{
    uint8_t e_ident[EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf32_Ehdr;

typedef struct
{
    uint32_t sh_name;
    uint32_t sh_type;
    uint32_t sh_flags;
    uint32_t sh_addr;
    uint32_t sh_offset;
    uint32_t sh_size;
    uint32_t sh_link;
    uint32_t sh_info;
    uint32_t sh_addralign;
    uint32_t sh_entsize;
} Elf32_Shdr;

typedef struct
{
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
} Elf32_Phdr;

typedef struct
{
    uint32_t st_name;
    uint32_t st_value;
    uint32_t st_size;
    uint8_t st_info;
    uint8_t st_other;
    uint16_t st_shndx;
} Elf32_Sym;

typedef struct
{
    uint32_t r_offset;
    uint32_t r_info;
} Elf32_Rel;

typedef struct
{
    uint32_t r_offset;
    uint32_t r_info;
    int32_t r_addend;
} Elf32_Rela;

typedef struct
{
    uint32_t ch_type;
    uint32_t ch_size;
    uint32_t ch_addralign;
} Elf32_Chdr;

typedef struct
{
    int32_t d_tag;
    union
    {
        uint32_t d_val;
        uint32_t d_ptr;
    } d_un;
} Elf32_Dyn;

typedef struct
{
    uint32_t n_namesz;
    uint32_t n_descsz;
    uint32_t n_type;
} Elf32_Nhdr;

typedef struct
{
    uint16_t vd_version;
    uint16_t vd_flags;
    uint16_t vd_ndx;
    uint16_t vd_cnt;
    uint32_t vd_hash;
    uint32_t vd_aux;
    uint32_t vd_next;
} Elf32_Verdef;

typedef struct
{
    uint32_t vda_name;
    uint32_t vda_next;
} Elf32_Verdaux;

typedef struct
{
    uint16_t vn_version;
    uint16_t vn_cnt;
    uint32_t vn_file;
    uint32_t vn_aux;
    uint32_t vn_next;
} Elf32_Verneed;

typedef struct
{
    uint32_t vna_hash;
    uint16_t vna_flags;
    uint16_t vna_other;
    uint32_t vna_name;
    uint32_t vna_next;
} Elf32_Vernaux;

typedef struct
{
    uint32_t a_type;
    union
    {
        uint32_t a_val;
    } a_un;
} Elf32_auxv_t;
