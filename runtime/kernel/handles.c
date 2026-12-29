/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the handle table and object references */
#include "kernel_int.h"

/* a handle is the table index in the low 15 bits and a generation above it, so a closed handle that comes
   back after its slot got reused doesn't match */
#define HANDLE_INDEX_BITS 15
#define HANDLE_INDEX_MASK ((1u << HANDLE_INDEX_BITS) - 1)
#define GENERATION_MASK 0x7FFFu
#define MAX_KERNEL_HANDLES 4096

PMutex g_klock;

static KObj* g_table[MAX_KERNEL_HANDLES];
static u16 g_generation[MAX_KERNEL_HANDLES];
static int g_next = 1; /* index 0 is never handed out */

void kobj_ref(KObj* o) {
  if (o)
    __atomic_add_fetch(&o->refs, 1, __ATOMIC_SEQ_CST);
}

void kobj_unref(KObj* o) {
  if (o && __atomic_sub_fetch(&o->refs, 1, __ATOMIC_SEQ_CST) == 0 && o->destroy)
    o->destroy(o);
}

static u32 place_nl(int slot, KObj* o) {
  g_table[slot] = o;
  kobj_ref(o);
  g_generation[slot] = (g_generation[slot] + 1) & GENERATION_MASK;
  if (!g_generation[slot])
    g_generation[slot] = 1;
  return (u32)g_generation[slot] << HANDLE_INDEX_BITS | (u32)slot;
}

u32 h_new(KObj* o) {
  pm_lock(&g_klock);
  for (int tries = 0; tries < MAX_KERNEL_HANDLES; tries++) {
    int slot = g_next;
    g_next = g_next + 1 >= MAX_KERNEL_HANDLES ? 1 : g_next + 1;
    if (g_table[slot])
      continue;
    u32 h = place_nl(slot, o);
    pm_unlock(&g_klock);
    return h;
  }
  pm_unlock(&g_klock);
  fatal("no free handles");
  return 0;
}

static KObj** slot_of(u32 h) {
  u32 i = h & HANDLE_INDEX_MASK;
  if (!i || i >= MAX_KERNEL_HANDLES || !g_table[i] || g_generation[i] != h >> HANDLE_INDEX_BITS)
    return NULL;
  return &g_table[i];
}

KObj* h_get_nl(u32 h) {
  if (h == CUR_THREAD_HANDLE)
    return (KObj*)kthread_cur();
  KObj** slot = slot_of(h);
  return slot ? *slot : NULL;
}

KObj* h_get(u32 h) {
  pm_lock(&g_klock);
  KObj* o = h_get_nl(h);
  pm_unlock(&g_klock);
  return o;
}

KObj* h_get_type(u32 h, int type) {
  KObj* o = h_get(h);
  return o && o->type == type ? o : NULL;
}

int h_close(u32 h) {
  pm_lock(&g_klock);
  KObj** slot = slot_of(h);
  KObj* o = slot ? *slot : NULL;
  if (slot)
    *slot = NULL;
  pm_unlock(&g_klock);
  if (!o)
    return SVC_RESULT_INVALID_HANDLE;
  kobj_unref(o);
  return 0;
}
