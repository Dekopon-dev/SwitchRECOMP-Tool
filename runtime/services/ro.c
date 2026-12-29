/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* ldr:ro / ro:1 (nn::ro), for games that load .nro modules from their romfs while running (super mario
   party). the SDK reads the file into a buffer and asks ro to map it plus a bss buffer as code, relocation
   and init happen inside the SDK. a module the recompiler already compiled from the romfs goes to its
   compiled base (matched by build id), anything else goes to a free address and runs in the interpreter */
#include "services.h"
#include "executables.h"

#define MODULE_ALIGN 0x200000ull
#define MODULE_GAP 0x2000
#define MAX_LOADED_MODULES 64

static struct {
  u64 base, size;
} g_loaded[MAX_LOADED_MODULES];
static PMutex g_lock;

static const SwrModInfo* find_compiled(const NroHeader* h, u64 size) {
  for (u32 i = 0; i < g_mod->nmods; i++) {
    const SwrModInfo* m = &g_mod->mods[i];
    if (m->is_nro == MODULE_NRO_IN_ROMFS && size <= m->size &&
        !memcmp(m->build_id, h->build_id, sizeof h->build_id))
      return m;
  }
  return NULL;
}

static u64 map_anywhere(u64 size) {
  u64 from = (g_code_hi + MODULE_ALIGN - 1) & ~(MODULE_ALIGN - 1);
  for (int tries = 0; tries < 8; tries++) {
    u64 a = mem_find_free(from, HEAP_BASE, size + MODULE_GAP, MODULE_ALIGN);
    if (!a)
      return 0;
    if (!mem_map(a, size, MS_CODE, PERM_RW))
      return a;
    from = a + MODULE_ALIGN;
  }
  return 0;
}

static void protect_segments(u64 base, u64 size, const NroHeader* h) {
  mem_set_state(base + h->segments[SEGMENT_TEXT].offset, GUEST_PAGE_ALIGN(h->segments[SEGMENT_TEXT].size),
                MS_CODE, PERM_RX);
  mem_set_state(base + h->segments[SEGMENT_RO].offset, GUEST_PAGE_ALIGN(h->segments[SEGMENT_RO].size),
                MS_CODE, PERM_R);
  u32 data = h->segments[SEGMENT_RW].offset;
  mem_set_state(base + data, size - data, MS_CODEDATA, PERM_RW);
}

static void remember(u64 base, u64 size) {
  pm_lock(&g_lock);
  for (int i = 0; i < MAX_LOADED_MODULES; i++)
    if (!g_loaded[i].base) {
      g_loaded[i].base = base;
      g_loaded[i].size = size;
      break;
    }
  pm_unlock(&g_lock);
}

/* 0 when it isn't a module or there's no room for it */
static u64 load_module(u64 nro, u64 nro_size, u64 bss_size) {
  if (nro_size < sizeof(NroHeader) || ((nro | nro_size | bss_size) & GUEST_PAGE_MASK))
    return 0;
  NroHeader h;
  memcpy(&h, GP(nro), sizeof h);
  if (memcmp(h.magic, NRO_MAGIC, sizeof h.magic))
    return 0;
  u64 size = nro_size + bss_size;
  const SwrModInfo* compiled = find_compiled(&h, size);
  if (compiled && mem_map(compiled->base, size, MS_CODE, PERM_RW))
    compiled = NULL;
  u64 base = compiled ? compiled->base : map_anywhere(size);
  if (!base)
    return 0;
  memcpy(GP(base), GP(nro), nro_size);
  memset(GP(base + nro_size), 0, bss_size);
  protect_segments(base, size, &h);
  remember(base, size);
  LOG("ro: module %02x%02x%02x%02x... mapped at %llx (%.1f MB, %s)\n", h.build_id[0], h.build_id[1],
      h.build_id[2], h.build_id[3], (unsigned long long)base, size / 1048576.0,
      compiled ? "recompiled" : "interpreted, not in the recompiled code");
  return base;
}

static void unload_module(u64 base) {
  pm_lock(&g_lock);
  for (int i = 0; i < MAX_LOADED_MODULES; i++)
    if (g_loaded[i].base == base) {
      mem_unmap(base, g_loaded[i].size);
      g_loaded[i].base = 0;
      break;
    }
  pm_unlock(&g_lock);
}

static int ro_interface(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IRoInterface_MapManualLoadModuleMemory: {
      u64 base = load_module(in64(c, 8), in64(c, 16), in64(c, 32));
      if (!base)
        return RO_RESULT_INVALID_NRO;
      out64(c, base);
      return 0;
    }
    case IRoInterface_UnmapManualLoadModuleMemory:
      unload_module(in64(c, 8));
      return 0;
    case IRoInterface_RegisterModuleInfo:
    case IRoInterface_UnregisterModuleInfo:
    case IRoInterface_RegisterProcessHandle:
    case IRoInterface_RegisterModuleInfoWithUserProcessHandle:
      return 0;
  }
  return stub_ok(o, c);
}

static SvcObj* new_ro(void) {
  return svcobj_new("ldr:ro", ro_interface, 0);
}

void ro_init(void) {
  static const ServiceEntry list[] = { { "ldr:ro", new_ro }, { "ro:1", new_ro } };
  REGISTER_SERVICES(list);
  pm_init(&g_lock);
}
