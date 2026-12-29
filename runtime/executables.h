/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* headers of the files a game's code comes in: main.npdm, NSO and NRO. names from atmosphere (ldr_types.hpp)
   and libnx (nro.h) */
#ifndef SWR_EXECUTABLES_H
#define SWR_EXECUTABLES_H
#include "cpu.h"

/* ============================================================ npdm */
#define NPDM_MAGIC "META"
#define NPDM_PROCESS_ADDRESS_SPACE(flags) ((flags) >> 1 & 7)
enum {
  PROCESS_ADDRESS_SPACE_32BIT,
  PROCESS_ADDRESS_SPACE_64BIT36,
  PROCESS_ADDRESS_SPACE_32BIT_NO_RESERVED,
  PROCESS_ADDRESS_SPACE_64BIT39,
};

typedef struct { /* the start of it */
  char magic[4];
  u32 signature_key_generation, reserved_08;
  u8 flags0, flags1, main_thread_priority, default_cpu_id;
  u32 reserved_10, system_resource_size, version, main_thread_stack_size;
} NpdmHeader;
_Static_assert(sizeof(NpdmHeader) == 0x20, "NpdmHeader");

/* ============================================================ nso */
#define NSO_MAGIC "NSO0"
#define NSO_FLAG_COMPRESSED(segment) (1u << (segment))
enum {
  SEGMENT_TEXT,
  SEGMENT_RO,
  SEGMENT_RW,
  SEGMENT_COUNT
};

typedef struct { /* up to the sizes of the segments */
  char magic[4];
  u32 version, reserved_08, flags;
  struct {
    u32 file_offset, dst_offset, size, reserved;
  } segments[SEGMENT_COUNT];
  u8 module_id[32];
  u32 compressed_sizes[SEGMENT_COUNT];
} NsoHeader;
_Static_assert(offsetof(NsoHeader, compressed_sizes) == 0x60, "NsoHeader");

/* ============================================================ nro */
#define NRO_MAGIC "NRO0"

typedef struct { /* NroStart and NroHeader */
  u32 unused, mod_offset, padding[2];
  char magic[4];
  u32 version, size, flags;
  struct {
    u32 offset, size;
  } segments[SEGMENT_COUNT];
  u32 bss_size, reserved;
  u8 build_id[32];
  u8 rest[0x20];
} NroHeader;
_Static_assert(offsetof(NroHeader, build_id) == 0x40, "NroHeader");
#endif
