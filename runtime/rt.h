/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the runtime's shared header: everything below plus the game, input, video and GPU entry points */
#ifndef SWR_RT_H
#define SWR_RT_H
#include "platform.h"
#include "guest_mem.h"
#include "kernel/kernel.h"
#include "ipc.h"
#include "options.h"
#include "backend.h"
#include "guest_clock.h"

/* ======================================================= game */
enum { /* SwrModInfo.is_nro */
  MODULE_NSO,
  MODULE_NRO,
  MODULE_NRO_IN_ROMFS, /* the game maps it later, with ldr:ro */
};

typedef struct SwrModInfo {
  const char* name;
  u64 base, size;
  u8 build_id[32];
  u32 text_off, text_size, ro_off, ro_size, data_off, data_size, bss_size;
  u32 is_nro;
} SwrModInfo;

typedef struct SwrModule {
  u32 abi;
  u32 nmods;
  const SwrModInfo* mods;
  u32 nentries;
  const u64* entry_addr;
  const GuestFn* entry_fn;
  GuestFn interp;
  u64 code_lo, code_hi;
  const char* title;
  u64 title_id;
  u32 main_stack, main_prio, main_core;
  void (*init)(const RtAPI* rt);
  u64 (*step)(CPU* c, u32 w, u64 pc);
} SwrModule;

extern const SwrModule* g_mod;
extern GuestFn* g_disp;
extern char g_datadir[1024], g_exename[256], g_exedir[1024];
extern const RtAPI g_rtapi;
int loader_load(void);
extern u64 g_code_lo, g_code_hi;

/* romfs / files */
void romfs_init(void);
u64 romfs_size(void);
int romfs_read(u64 off, void* dst, u64 size); /* 0 ok */
void vp9_note_file(const char* path); /* video/vp9.c, a movie can be in this file */

/* ======================================================= frontend and input */
typedef struct {
  u64 buttons;
  i32 lx, ly, rx, ry;
  int touch, tx, ty;
} PadState;

extern PadState g_pad;
extern volatile int g_quit;
extern int g_frames; /* images shown */
void services_init(void);
void swr_audout_tick(void);

/* functions that aren't in the recompiled code and run in the interpreter, for GAME.hints */
void hints_save(void);

extern const char* g_runtime_version;
extern int g_code_tcc; /* the game's code was built with tcc */

/* ======================================================= hid / vi / nv */
void hid_update(void);
void vi_vsync_tick(void);
void nv_events_check(void);
/* gpu */
void gpu_init(void);
void gpu_submit(u64* entries, u32 n, u32 channel, u32 incs, u32 wait_id,
                u32 wait_val); /* wait_id ~0u: no fence to wait for */
void gpu_present(u64 gpu_addr_or_cpu, u32 nvmap_handle, u32 w, u32 h, u32 stride, u32 fmt, int is_blocklinear,
                 u32 block_h_log2, u64 cpu_addr);
u64 nvmap_addr(u32 handle);
u64 nvmap_addr_by_id(u32 id);
u32 nvmap_size(u32 handle);
u64 gmmu_translate(u64 gva);
u32 syncpt_read(u32 id);
void syncpt_incr(u32 id);
u32 syncpt_alloc(void);
int syncpt_wait(u32 id, u32 thresh, i64 timeout_ns);
extern volatile u64 g_gpu_submits;
/* an ioctl of the nvdec or vic channel, on the copy of its arguments. returns an nvhost error */
void host1x_init(void);
u32 host1x_ioctl(int is_vic, u32 cmd, u8* args, u32 size);
#endif
