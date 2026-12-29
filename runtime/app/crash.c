/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* what goes in the log when the game crashes */
#include "app.h"

#define FUNCTION_SIZE_MAX 0x100000 /* on the pc. further than that, the crash isn't in that function */
#define NULL_POINTER_RANGE 0x1000000

#ifdef _WIN32
#define RUNTIME_SIZE_MAX 0x10000000
extern char __ImageBase; /* from the linker */

static void report_runtime_offset(const void* host_pc) {
  u64 base = (u64)(size_t)&__ImageBase, pc = (u64)(size_t)host_pc;
  if (pc >= base && pc < base + RUNTIME_SIZE_MAX)
    WARN("  in the runtime itself (exe offset +%llx), thread %s\n", (unsigned long long)(pc - base),
         kthread_cur() ? "of the game" : "of the runtime (GPU, audio or window)");
}
#endif

/* the recompiled function that starts closest below the address */
static void report_game_function(const void* host_pc) {
  u64 pc = (u64)(size_t)host_pc, start = 0, game_address = 0;
  for (u32 i = 0; g_mod && i < g_mod->nentries; i++) {
    u64 function = (u64)(size_t)g_mod->entry_fn[i];
    if (function <= pc && function > start) {
      start = function;
      game_address = g_mod->entry_addr[i];
    }
  }
  if (start && pc - start < FUNCTION_SIZE_MAX)
    WARN("  inside the recompiled code of game function %llx (+%llx on the host)\n",
         (unsigned long long)game_address, (unsigned long long)(pc - start));
}

void crash_report(void* host_pc, void* address, int signal) {
  KThread* thread = kthread_cur();
  u64 game_address = (u64)((u8*)address - g_mem);
  char memory[200];
  WARN("\n*** Crash (signal %d) at host pc=%p, access to %p (game address %llx) ***\n", signal, host_pc,
       address, (unsigned long long)game_address);
  mem_report(memory, sizeof memory);
  WARN("  memory: %s\n", memory);
#ifdef _WIN32
  report_runtime_offset(host_pc);
#endif
  if (game_address && game_address < NULL_POINTER_RANGE)
    WARN("  the address is a null pointer plus an offset: the game probably got NULL from its allocator (out "
         "of "
         "memory?). If the game needs more memory than the console's 3.2 GB (Tears of the Kingdom), try "
         "memory_gb=6 in "
         "the .ini; older games can break with it, so leave it at 0 for those\n");
  report_game_function(host_pc);
  if (thread) {
    WARN("  thread %llu (%s)\n", (unsigned long long)thread->id, thread->name);
    kernel_dump_regs(&thread->cpu);
  }
  hints_save();
  fatal("The game crashed (invalid memory access). See the .log.");
}
