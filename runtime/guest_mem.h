/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the game's address space: where its regions are, the state of each block, and the functions to read and
 * write it. mem.c */
#ifndef SWR_GUEST_MEM_H
#define SWR_GUEST_MEM_H
#include "platform.h"

#define GUEST_PAGE_SIZE 0x1000ull
#define GUEST_PAGE_MASK (GUEST_PAGE_SIZE - 1)
#define GUEST_PAGE_ALIGN(size) (((size) + GUEST_PAGE_MASK) & ~GUEST_PAGE_MASK)

#define GIB (1ull << 30)
#define AS_BASE 0x08000000ull
#define AS_SIZE (128 * GIB)
#define HEAP_BASE (4 * GIB)
#define HEAP_SIZE (8 * GIB)
#define ALIAS_BASE (12 * GIB)
#define STACK_SIZE (4 * GIB)
/* the rest depends on the address space that the game's npdm asks for. launch titles like 1-2-switch and arms
   want the 36 bit one, and their sdk drops the higher bits, so all of it goes below 64 GB */
extern u64 g_alias_size, g_stack_base, g_kern_base, g_kern_end;
#define ALIAS_SIZE g_alias_size
#define STACK_BASE g_stack_base
#define KERN_BASE g_kern_base /* TLS, kernel stacks, the runtime's own shared memory */
#define KERN_END g_kern_end
extern int g_as36;
void mem_layout_36bit(void);

/* the states of the kernel, atmosphere has them in kern_k_memory_block.hpp. the low byte is the type that the
   game gets from svcQueryMemory, the others are flags */
enum {
  MS_FREE = 0x00000000,
  MS_IO = 0x00182001,
  MS_STATIC = 0x00042002,
  MS_CODE = 0x04DC7E03,
  MS_CODEDATA = 0x07FEBD04,
  MS_NORMAL = 0x077EBD05,
  MS_SHARED = 0x04402006,
  MS_ALIASCODE = 0x04DD7E08,
  MS_ALIASCODEDATA = 0x07FFBD09,
  MS_IPC = 0x045C3C0A,
  MS_STACK = 0x045C3C0B,
  MS_TLS = 0x0400000C,
  MS_TRANSFERED = 0x055C3C0D,
  MS_SHAREDTRANSFERED = 0x045C380E,
  MS_SHAREDCODE = 0x0440380F,
  MS_INACCESSIBLE = 0x00000010,
  MS_KERNEL = 0x00000013,
  MS_GENCODE = 0x04402214,
  MS_CODEOUT = 0x04402015
};

enum {
  PERM_NONE = 0,
  PERM_R = 1,
  PERM_W = 2,
  PERM_RW = 3,
  PERM_X = 4,
  PERM_RX = 5,
  PERM_DONTCARE = 0x10000000
};

extern u8* g_mem;
typedef struct {
  u64 addr, size;
  u32 state, perm, attr, ipc, dev;
} MemBlock;

void mem_init(void);
void mem_trap_null(void); /* a write to page 0 crashes from now on */
enum {
  MEM_OK,
  MEM_TAKEN = -1,
  MEM_NO_MEMORY = -2
};
int mem_map(u64 addr, u64 size, u32 state, u32 perm);
int mem_unmap(u64 addr, u64 size);
int mem_is_free(u64 addr, u64 size);
void mem_query(u64 addr, MemBlock* out);
#define MEM_KEEP 0xFFFFFFFFu /* leaves the state or the permission as it was */
int mem_set_state(u64 addr, u64 size, u32 state, u32 perm);
int mem_set_attr(u64 addr, u64 size, u32 mask, u32 attr);
u64 mem_find_free(u64 lo, u64 hi, u64 size, u64 align);
u64 kmem_alloc(u64 size, u32 state, u32 perm); /* reserved for the kernel */
u64 mem_heap_set(u64 size);
extern u64 g_heap_size, g_heap_max;
/* for a renderer that keeps a record of which memory changed. it sees what the game writes by itself,
   mem_touch is for what the runtime writes */
extern void (*g_ww_touch)(u64 address);
#define WRITE_TRACK_BLOCK 0x10000
void mem_touch(u64 addr, u64 size);
#define GP(a) (g_mem + (u64)(a))
static inline u32 gr32(u64 a) {
  u32 v;
  memcpy(&v, GP(a), 4);
  return v;
}

static inline u64 gr64(u64 a) {
  u64 v;
  memcpy(&v, GP(a), 8);
  return v;
}

static inline void gw32(u64 a, u32 v) {
  memcpy(GP(a), &v, 4);
}

static inline void gw64(u64 a, u64 v) {
  memcpy(GP(a), &v, 8);
}
#endif
