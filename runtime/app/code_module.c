/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the game's recompiled code, GAME_code.dll or .so next to the exe. a build can also have it linked in */
#include "app.h"
#if !defined(_WIN32)
#include <dlfcn.h>
#endif

__attribute__((weak)) const SwrModule* swr_module_static(void);

const SwrModule* g_mod;
GuestFn* g_disp;
GuestFn swr_interp_entry;
int g_code_tcc;

#if defined(_WIN32)
/* the linker's version in the PE header tells the compiler: tcc writes 6.0 and gnu ld its own, 2.x */
static void find_compiler(const u8* image) {
  const IMAGE_NT_HEADERS* h = (const IMAGE_NT_HEADERS*)(image + ((const IMAGE_DOS_HEADER*)image)->e_lfanew);
  int major = h->OptionalHeader.MajorLinkerVersion, minor = h->OptionalHeader.MinorLinkerVersion;
  g_code_tcc = major == 6 && minor == 0;
  if (g_code_tcc)
    LOG("code: %s_code.dll was compiled with TCC. It runs several times slower than with GCC: recompile with "
        "GCC "
        "(SwitchRecomp, compiler GCC) for much better performance\n",
        g_exename);
  else
    LOG("code: %s_code.dll compiled with GCC (linker %d.%d)\n", g_exename, major, minor);
}
#endif

int code_module_load(void) {
  char path[1200];
  if (swr_module_static) {
    g_mod = swr_module_static();
    return g_mod ? 0 : -1;
  }
#if defined(_WIN32)
  snprintf(path, sizeof path, "%s%s_code.dll", g_exedir, g_exename);
#else
  snprintf(path, sizeof path, "%s%s_code.so", g_exedir, g_exename);
#endif
  void* library = plat_dl_open(path);
  if (!library) {
#if !defined(_WIN32)
    WARN("dlopen: %s\n", dlerror());
#endif
    WARN("Cannot find the recompiled code: %s\n", path);
    return -1;
  }
  const SwrModule* (*module)(void) = (const SwrModule* (*)(void))plat_dl_sym(library, "swr_module");
  if (!module) {
    WARN("%s is not a SwitchRecomp module\n", path);
    return -1;
  }
#if defined(_WIN32)
  find_compiler(library);
#endif
  g_mod = module();
  return 0;
}

/* a table with an entry per instruction, so a jump to any address finds its function right away */
void code_module_build_dispatch(void) {
  g_code_lo = g_mod->code_lo;
  g_code_hi = g_mod->code_hi;
  u64 count = (g_code_hi - g_code_lo) / 4;
  g_disp = calloc(count ? count : 1, sizeof *g_disp);
  for (u32 i = 0; i < g_mod->nentries; i++) {
    u64 address = g_mod->entry_addr[i];
    if (address >= g_code_lo && address < g_code_hi)
      g_disp[(address - g_code_lo) / 4] = g_mod->entry_fn[i];
  }
  swr_interp_entry = g_mod->interp;
}
