/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the bits of ELF that survive inside an NSO or NRO: MOD0, the dynamic section, symbols and relocations.
   names from the ELF-64 and AArch64 ELF specifications, MOD0 from the switchbrew NSO0 page */
#ifndef SWR_GUEST_ELF_H
#define SWR_GUEST_ELF_H
#include "cpu.h"

#define MOD0_MAGIC 0x30444F4Du /* "MOD0" */
#define MOD0_OFFSET_FIELD 4 /* where the module start holds the offset of MOD0 */

typedef struct {
  u32 magic;
  i32 dynamic_offset; /* from the MOD0 header */
} Mod0Header;

typedef struct {
  u64 d_tag, d_val;
} Elf64Dyn;

enum {
  DT_NULL = 0,
  DT_PLTRELSZ = 2,
  DT_HASH = 4,
  DT_STRTAB = 5,
  DT_SYMTAB = 6,
  DT_RELA = 7,
  DT_RELASZ = 8,
  DT_JMPREL = 23,
};

typedef struct {
  u32 st_name;
  u8 st_info, st_other;
  u16 st_shndx;
  u64 st_value, st_size;
} Elf64Sym;

#define ELF64_ST_BIND(info) ((info) >> 4)
#define STB_WEAK 2

typedef struct {
  u64 r_offset;
  u32 r_type, r_sym;
  i64 r_addend;
} Elf64Rela;

enum {
  R_AARCH64_ABS64 = 257,
  R_AARCH64_GLOB_DAT = 1025,
  R_AARCH64_JUMP_SLOT = 1026
};

#endif
