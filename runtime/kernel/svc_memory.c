/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the memory calls: QueryMemory, stack mirrors, shared, transfer and physical memory */
#include "kernel_int.h"

/* no address above this in the map region of the 36 bit layout */
#define OLD_SDK_MAP_REGION_END 0x80000000ull
#define KEEP_STATE 0xFFFFFFFFu

/* MemoryInfo of svcQueryMemory */
typedef struct {
  u64 addr, size;
  u32 type, attr, perm, ipc_refcount, device_refcount, padding;
} GuestMemoryInfo;

#define MEMORY_STATE_TYPE_MASK 0xFF

static int page_aligned(u64 a) {
  return !(a & GUEST_PAGE_MASK);
}

u32 query_memory(u64 info, u64 addr) {
  MemBlock b;
  mem_query(addr, &b);
  GuestMemoryInfo out = {
    b.addr, b.size, b.state & MEMORY_STATE_TYPE_MASK, b.attr, b.perm & 7, b.ipc, b.dev
  };
  memcpy(GP(info), &out, sizeof out);
  return 0;
}

static int inside(u64 addr, u64 size, u64 base, u64 region_size) {
  return addr >= base && addr + size <= base + region_size;
}

/* 2017 SDKs (puyo puyo tetris, 1-2-switch, arms) don't ask for the stack region. they map every thread stack
   at a random free address in the low 2 GB (the map region of the 36 bit layout) and abort in CreateThread
   after a few refusals, so that range counts as stack too */
static u32 map_memory_state(u64 dst, u64 size) {
  if (inside(dst, size, STACK_BASE, STACK_SIZE))
    return MS_STACK;
  if (inside(dst, size, ALIAS_BASE, ALIAS_SIZE))
    return MS_NORMAL;
  return dst >= AS_BASE && dst + size <= OLD_SDK_MAP_REGION_END ? MS_STACK : MS_FREE;
}

/* the console maps the same pages twice. here the data moves to dst and back, and src can't be touched
 * meanwhile */
u32 map_memory(u64 dst, u64 src, u64 size) {
  if (!page_aligned(dst | src | size) || !size)
    return SVC_RESULT_INVALID_ADDRESS;
  u32 state = map_memory_state(dst, size);
  if (state == MS_FREE)
    return SVC_RESULT_INVALID_MEMORY_REGION;
  int r = mem_map(dst, size, state, PERM_RW); /* checks that the range is free, under the memory lock */
  if (r)
    return r == -1 ? SVC_RESULT_INVALID_CURRENT_MEMORY : SVC_RESULT_OUT_OF_MEMORY;
  memcpy(GP(dst), GP(src), size);
  mem_set_attr(src, size, MEMORY_ATTRIBUTE_LOCKED, MEMORY_ATTRIBUTE_LOCKED);
  mem_set_state(src, size, KEEP_STATE, PERM_NONE);
  return 0;
}

u32 unmap_memory(u64 dst, u64 src, u64 size) {
  if (!page_aligned(dst | src | size) || !size)
    return SVC_RESULT_INVALID_ADDRESS;
  memcpy(GP(src), GP(dst), size);
  mem_unmap(dst, size);
  mem_set_attr(src, size, MEMORY_ATTRIBUTE_LOCKED, 0);
  mem_set_state(src, size, KEEP_STATE, PERM_RW);
  return 0;
}

/* ============================================================ shared memory */
static void shmem_destroy(KObj* o) {
  KShmem* s = (KShmem*)o;
  if (!s->gaddr)
    free(s->host);
  free(o->waiters);
  free(s);
}

KShmem* kshmem_new(u64 size, const char* name) {
  KShmem* s = calloc(1, sizeof *s);
  s->o.type = KO_SHMEM;
  s->o.destroy = shmem_destroy;
  s->o.name = name;
  s->size = GUEST_PAGE_ALIGN(size);
  s->host = calloc(1, s->size);
  return s;
}

u8* kshmem_ptr(KShmem* s) {
  return s->gaddr ? GP(s->gaddr) : s->host;
}

u32 map_shared_memory(u32 handle, u64 addr, u64 size, u32 perm) {
  KShmem* s = (KShmem*)h_get_type(handle, KO_SHMEM);
  if (!s)
    return SVC_RESULT_INVALID_HANDLE;
  if (!page_aligned(addr | size) || !size)
    return SVC_RESULT_INVALID_ADDRESS;
  if (size < s->size)
    size = s->size;
  if (mem_map(addr, size, MS_SHARED, perm & PERM_RW))
    return SVC_RESULT_INVALID_CURRENT_MEMORY;
  memcpy(GP(addr), s->host, s->size);
  s->gaddr = addr;
  return 0;
}

u32 unmap_shared_memory(u32 handle, u64 addr, u64 size) {
  KShmem* s = (KShmem*)h_get_type(handle, KO_SHMEM);
  if (!s)
    return SVC_RESULT_INVALID_HANDLE;
  if (s->gaddr == addr) {
    memcpy(s->host, GP(addr), s->size);
    s->gaddr = 0;
  }
  mem_unmap(addr, size);
  return 0;
}

/* ============================================================ transfer memory */
static void tmem_destroy(KObj* o) {
  KTmem* t = (KTmem*)o;
  mem_set_state(t->addr, t->size, KEEP_STATE, PERM_RW);
  free(o->waiters);
  free(o);
}

u32 create_transfer_memory(u64 addr, u64 size, u32 perm) {
  KTmem* m = calloc(1, sizeof *m);
  m->o.type = KO_TMEM;
  m->o.destroy = tmem_destroy;
  m->o.name = "tmem";
  m->addr = addr;
  m->size = size;
  m->perm = perm;
  return h_new(&m->o);
}

/* ============================================================ physical memory */
static u64 g_mapped; /* counts as used memory, like on the console */

u64 physical_memory_mapped(void) {
  return g_mapped;
}

/* the part of [addr, end) with one state, or 0 at the end of the walk */
static u64 next_piece(u64 addr, u64 end, MemBlock* b) {
  if (addr >= end)
    return 0;
  mem_query(addr, b);
  u64 stop = b->addr + b->size;
  if (stop > end)
    stop = end;
  return stop > addr ? stop : 0;
}

/* the range may be partly mapped already, only the holes get memory */
u32 map_physical_memory(u64 addr, u64 size) {
  if (!page_aligned(addr | size))
    return SVC_RESULT_INVALID_ADDRESS;
  MemBlock b;
  for (u64 p = addr, stop; (stop = next_piece(p, addr + size, &b)); p = stop) {
    if (b.state != MS_FREE)
      continue;
    if (mem_map(p, stop - p, MS_NORMAL, PERM_RW))
      return SVC_RESULT_OUT_OF_MEMORY;
    g_mapped += stop - p;
  }
  return 0;
}

u32 unmap_physical_memory(u64 addr, u64 size) {
  MemBlock b;
  for (u64 p = addr, stop; (stop = next_piece(p, addr + size, &b)); p = stop)
    if (b.state == MS_NORMAL)
      g_mapped = g_mapped > stop - p ? g_mapped - (stop - p) : 0;
  mem_unmap(addr, size);
  return 0;
}
