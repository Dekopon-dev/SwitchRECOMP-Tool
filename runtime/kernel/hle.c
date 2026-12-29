/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* SDK functions replaced with native code. only calls that go through the dispatch table see this, so calls
   from the game into the sdk module (PLT), which is how games get to these. SWR_NO_HLE=1 turns it off */
#include "kernel_int.h"

/* back to the caller like RET: callers check pc == their return address */
static void return_to_caller(CPU* RESTRICT c, u64 result) {
  c->x[0] = result;
  c->pc = c->x[30];
}

/* ============================================================ controller applet */
/* nn::hid::ShowController*: tomodachi life (SDK 20) aborts inside ShowControllerSupport with hid 710 (npad
   not connected) before the applet even launches. with one controller connected the applet returns right
   away: one player, No.1 */
typedef struct {
  u8 player_count;
  u8 padding[3];
  u32 selected_id;
} ControllerSupportResultInfo;

static void show_controller_support(CPU* RESTRICT c, u64 entry) {
  (void)entry;
  u64 info = c->x[0];
  if (info >= AS_BASE && info < AS_SIZE) {
    ControllerSupportResultInfo r = { .player_count = 1, .selected_id = 0 };
    memcpy(GP(info), &r, sizeof r);
  }
  return_to_caller(c, 0);
  static int said;
  if (!said) {
    said = 1;
    LOG("hid: ShowControllerSupport answered by the runtime (1 player, controller 1)\n");
  }
}

static void show_controller_other(CPU* RESTRICT c, u64 entry) {
  (void)entry;
  return_to_caller(c, 0);
  static int said;
  if (!said) {
    said = 1;
    LOG("hid: controller applet call answered by the runtime (ok)\n");
  }
}

/* ============================================================ sead::ExpHeap */
/* ExpHeap only works from one thread at a time unless the game turns its lock on. on the switch the threads
   sharing one of those heaps sit on the same core and never run at once, here they do: odyssey's archive
   loader and HakoniwaSequence::initSystem broke the free list on PCs with many cores and the game halted in
   ExpHeap::tryAlloc. calls through the vtable (all of them in practice) take one recursive lock. */
#define MAX_LOCKED_FUNCTIONS 32

static struct {
  u64 addr;
  GuestFn fn;
} g_locked[MAX_LOCKED_FUNCTIONS];
static int g_nlocked;

static PMutex g_heap_lock;
static CPU* volatile g_heap_owner; /* there is one CPU struct per guest thread */
static int g_heap_depth;

static void heap_lock(CPU* c) {
  if (__atomic_load_n(&g_heap_owner, __ATOMIC_ACQUIRE) == c) {
    g_heap_depth++;
    return;
  }
  pm_lock(&g_heap_lock);
  __atomic_store_n(&g_heap_owner, c, __ATOMIC_RELEASE);
  g_heap_depth = 1;
}

static void heap_unlock(void) {
  if (--g_heap_depth)
    return;
  __atomic_store_n(&g_heap_owner, NULL, __ATOMIC_RELEASE);
  pm_unlock(&g_heap_lock);
}

static void run_heap_function_locked(CPU* RESTRICT c, u64 entry) {
  GuestFn fn = NULL;
  for (int i = 0; i < g_nlocked && !fn; i++)
    if (g_locked[i].addr == entry)
      fn = g_locked[i].fn;
  if (!fn) {
    return_to_caller(c, 0);
    return;
  }
  heap_lock(c);
  fn(c, entry);
  heap_unlock();
}

static int starts_with(const char* s, const char* prefix) {
  return !strncmp(s, prefix, strlen(prefix));
}

/* destroy and freeAll aren't in the list: they run disposers, game code that can wait on other threads */
static int is_heap_function(const char* name) {
  static const char* const methods[] = { "8tryAllocE",     "4freeEPv",
                                         "10tryReallocE",  "11resizeFrontE",
                                         "10resizeBackE",  "6adjustE",
                                         "11getFreeSizeE", "21getMaxAllocatableSizeE",
                                         "13getAllocSizeE" };
  if (!starts_with(name, "_ZN4sead7ExpHeap") && !starts_with(name, "_ZNK4sead7ExpHeap"))
    return 0;
  for (size_t i = 0; i < sizeof methods / sizeof *methods; i++)
    if (strstr(name, methods[i]))
      return 1;
  return 0;
}

static void lock_heap_function(u64 addr, GuestFn* entry) {
  if (!*entry || *entry == run_heap_function_locked)
    return;
  if (!g_nlocked)
    pm_init(&g_heap_lock);
  g_locked[g_nlocked].addr = addr;
  g_locked[g_nlocked].fn = *entry;
  g_nlocked++;
  *entry = run_heap_function_locked;
}

/* ============================================================ install */
static void replace_symbol(const char* name, u64 addr) {
  if (addr < g_code_lo || addr >= g_code_hi || (addr & 3))
    return;
  GuestFn* entry = &g_disp[(addr - g_code_lo) / 4];
  if (is_heap_function(name) && g_nlocked < MAX_LOCKED_FUNCTIONS) {
    lock_heap_function(addr, entry);
    return;
  }
  if (!starts_with(name, "_ZN2nn3hid") || !strstr(name, "ShowController"))
    return;
  int gives_info = strstr(name, "ShowControllerSupport") && strstr(name, "ControllerSupportResultInfo");
  *entry = gives_info ? show_controller_support : show_controller_other;
  LOG("hle: %s at %llx\n", name, (unsigned long long)addr);
}

void hle_install(void) {
  if (getenv("SWR_NO_HLE"))
    return;
  guest_symbols_each(replace_symbol);
  if (g_nlocked)
    LOG("hle: %d sead::ExpHeap functions run under one lock (threads that share a core on the switch run at "
        "once here)\n",
        g_nlocked);
}
