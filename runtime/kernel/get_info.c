/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* what the game can ask the kernel about: GetInfo, GetSystemInfo, resource limits */
#include "kernel_int.h"

int g_opt_mem_gb;
int g_profile_mem_gb;
u64 g_title_id = 0x0100000000001000ull;
u64 g_sysres_size;

#define MB (1ull << 20)
#define CONSOLE_APPLICATION_MEMORY (3285 * MB)
#define DEFAULT_MAIN_STACK (1 * MB)
#define USABLE_CORES 0xFull
#define USABLE_PRIORITIES 0xFFFFFFFFFFFFFFF0ull /* 4 to 63 */
#define MAX_APPLICATION_THREADS 96
#define AS36_END 0x1000000000ull
#define SYSTEM_RESOURCE_USED 0x80000

/* memory_gb= in the game's .ini can raise the console's 3.2 GB (yuzu calls this extended memory). 0 means
   automatic: the console's size, or whatever the game's entry in game_profiles.ini says. the list of games
   that need more lives in that file, each entry with its reason */
static u64 memory_for_gb(int gb) {
  if (gb >= 8)
    return CONSOLE_APPLICATION_MEMORY + 4096 * MB;
  if (gb >= 6)
    return CONSOLE_APPLICATION_MEMORY + 2048 * MB;
  return CONSOLE_APPLICATION_MEMORY;
}

u64 kernel_mem_total(void) {
  return memory_for_gb(g_opt_mem_gb ? g_opt_mem_gb : g_profile_mem_gb);
}

/* what the kernel counts before the game allocates anything: the loaded modules plus the main thread stack.
   mario wonder checks one of its HeapDef sizes (85 MB) against this at boot and aborts if the size isn't
   bigger, so it has to be the real number */
static u64 image_memory(void) {
  static u64 size;
  if (!size) {
    for (u32 i = 0; i < g_mod->nmods; i++)
      size += GUEST_PAGE_ALIGN(g_mod->mods[i].size);
    size += GUEST_PAGE_ALIGN(g_mod->main_stack ? g_mod->main_stack : DEFAULT_MAIN_STACK);
  }
  return size;
}

static u64 used_memory(void) {
  return image_memory() + g_heap_size + physical_memory_mapped();
}

void mem_report(char* out, int n) {
  snprintf(out, n, "heap %llu MB, mapped physical memory %llu MB, used %llu MB of %llu MB",
           (unsigned long long)(g_heap_size / MB), (unsigned long long)(physical_memory_mapped() / MB),
           (unsigned long long)(used_memory() / MB), (unsigned long long)(kernel_mem_total() / MB));
}

/* the ideal core of threads created with IDEAL_CORE_USE_PROCESS_VALUE (main.npdm) */
int default_core(void) {
  return g_mod ? (int)g_mod->main_core : 0;
}

/* games made for 3.2 GB size their heaps from this. smo and mk8d don't load if it reports more */
static u64 total_memory_size(void) {
  static int said;
  u64 total = kernel_mem_total();
  if (!said && g_opt_mem_gb > 4) {
    said = 1;
    WARN("memory_gb=%d: the game sees %llu MB instead of the console's 3285. Only a few games need this "
         "(Tears of the Kingdom); if this one crashes while loading, set memory_gb=0\n",
         g_opt_mem_gb, (unsigned long long)(total / MB));
  }
  return total;
}

static u64 random_entropy(u64 index) {
  return plat_ns() * 0x9E3779B97F4A7C15ull ^ (index * 0xC2B2AE3D27D4EB4Full);
}

static u64 user_exception_context(void) {
  static u64 addr;
  if (!addr)
    addr = kmem_alloc(GUEST_PAGE_SIZE, MS_TLS, PERM_RW);
  return addr;
}

/* unity skips its job threads if this is 0 */
static u64 free_thread_count(void) {
  int live = 0;
  for (int i = 0; i < kthread_count(); i++)
    live += kthread_at(i) != NULL;
  return live < MAX_APPLICATION_THREADS ? MAX_APPLICATION_THREADS - live : 0;
}

/* the system counter runs at 19.2 MHz */
static u64 ns_to_ticks(u64 ns) {
  return ns * 192 / 10000;
}

static u64 info_value(u32 type, u64 subtype) {
  switch (type) {
    case INFO_CORE_MASK:
      return USABLE_CORES;
    case INFO_PRIORITY_MASK:
      return USABLE_PRIORITIES;
    case INFO_ALIAS_REGION_ADDRESS:
      return ALIAS_BASE;
    case INFO_ALIAS_REGION_SIZE:
      return ALIAS_SIZE;
    case INFO_HEAP_REGION_ADDRESS:
      return HEAP_BASE;
    case INFO_HEAP_REGION_SIZE:
      return HEAP_SIZE;
    case INFO_ASLR_REGION_ADDRESS:
      return AS_BASE;
    case INFO_ASLR_REGION_SIZE:
      return (g_as36 ? AS36_END : AS_SIZE) - AS_BASE;
    case INFO_STACK_REGION_ADDRESS:
      return STACK_BASE;
    case INFO_STACK_REGION_SIZE:
      return STACK_SIZE;
    case INFO_TOTAL_MEMORY_SIZE:
      return total_memory_size();
    case INFO_TOTAL_NON_SYSTEM_MEMORY_SIZE:
      return kernel_mem_total();
    case INFO_USED_MEMORY_SIZE:
    case INFO_USED_NON_SYSTEM_MEMORY_SIZE:
      return used_memory();
    case INFO_SYSTEM_RESOURCE_SIZE_TOTAL:
      return g_sysres_size;
    case INFO_SYSTEM_RESOURCE_SIZE_USED:
      return g_sysres_size ? SYSTEM_RESOURCE_USED : 0;
    case INFO_RANDOM_ENTROPY:
      return random_entropy(subtype);
    case INFO_PROGRAM_ID:
      return g_title_id;
    case INFO_USER_EXCEPTION_CONTEXT_ADDRESS:
      return user_exception_context();
    case INFO_FREE_THREAD_COUNT:
      return free_thread_count();
    case INFO_THREAD_TICK_COUNT_DEPRECATED:
      return ns_to_ticks(plat_ns());
    case INFO_IS_APPLICATION:
    case INFO_IS_SVC_PERMITTED:
      return 1;
    case INFO_DEBUGGER_ATTACHED:
    case INFO_RESOURCE_LIMIT:
    case INFO_IDLE_TICK_COUNT:
    case INFO_INITIAL_PROCESS_ID_RANGE:
    case INFO_IO_REGION_HINT:
    case INFO_ALIAS_REGION_EXTRA_SIZE:
      return 0;
    default:
      WARN("GetInfo %u/%llu not implemented\n", type, (unsigned long long)subtype);
      return 0;
  }
}

u32 get_info(u32 type, u64 subtype, u64* out) {
  static u8 seen[64];
  *out = info_value(type, subtype);
  if (type < sizeof seen && !seen[type]) {
    seen[type] = 1;
    LOG("GetInfo %u/%llu -> %llx\n", type, (unsigned long long)subtype, (unsigned long long)*out);
  }
  return 0;
}

/* newer SDKs abort on boot if this returns 0 */
u64 get_system_info(u32 type, u64 subtype) {
  switch (type) {
    case SYSTEM_INFO_TOTAL_PHYSICAL_MEMORY_SIZE:
      switch (subtype) {
        case PHYSICAL_MEMORY_SYSTEM_INFO_APPLICATION:
          return kernel_mem_total();
        case PHYSICAL_MEMORY_SYSTEM_INFO_APPLET:
          return 507 * MB;
        case PHYSICAL_MEMORY_SYSTEM_INFO_SYSTEM:
          return 669 * MB;
        default:
          return 96 * MB;
      }
    case SYSTEM_INFO_USED_PHYSICAL_MEMORY_SIZE:
      return subtype == PHYSICAL_MEMORY_SYSTEM_INFO_APPLICATION ? used_memory() : 16 * MB;
    case SYSTEM_INFO_INITIAL_PROCESS_ID_RANGE:
      return subtype == INITIAL_PROCESS_ID_RANGE_MINIMUM ? 1 : 0x50;
    default:
      return 0;
  }
}

u64 resource_limit_value(u32 which) {
  switch (which) {
    case LIMITABLE_RESOURCE_MEMORY:
      return kernel_mem_total();
    case LIMITABLE_RESOURCE_THREADS:
    case LIMITABLE_RESOURCE_EVENTS:
      return 800;
    case LIMITABLE_RESOURCE_TRANSFER_MEMORIES:
      return 256;
    default:
      return 64;
  }
}

u64 resource_limit_current(u32 which) {
  switch (which) {
    case LIMITABLE_RESOURCE_MEMORY:
      return used_memory();
    case LIMITABLE_RESOURCE_THREADS:
      return (u64)kthread_count();
    default:
      return 16;
  }
}
