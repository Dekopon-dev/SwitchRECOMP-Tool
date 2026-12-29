/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the opengl renderer, for the rest of the runtime. gpu_nogl.c has empty versions for the builds without a
 * window */
#ifndef SWR_GPU_GL_H
#define SWR_GPU_GL_H
#include "gpu.h"

extern int g_gl; /* it's the active renderer */
extern u64 g_draws;
void gpu_gl_start(void);

/* ============================================================ work from the 3D engine */
void r3d_clear_gl(GpuChannel* ch, u32 value);
void r3d_draw_gl(GpuChannel* ch, int indexed, u32 topology, u32 first, u32 count, u32 base_vertex,
                 u32 base_instance, u32 instances);
void r3d_cb_bind_gl(GpuChannel* ch, int stage, u32 value);
void gpu_gl_dispatch(GpuChannel* ch, const u32* qmd, u64 code);
void gpu_gl_note_compute(void);

/* 1 when the submit went to the GL thread, which counts its syncpoint increments */
int gpu_async_submit(u64* entries, u32 n, u32 syncpt, u32 incs, u32 wait_id, u32 wait_value);

/* ============================================================ results on their way back to guest memory */
extern volatile int g_cs_any; /* some compute result isn't in memory yet */
void cs_mem_need(u64 address, u64 size);
void gpu_gl_before_syncwait(void);
void gpu_gl_stream_incr(u32 syncpt);
/* 1 when the write waits behind those results, so it lands after them */
int gpu_gl_hold_write(u64 address, const void* data, u32 size);
int gpu_gl_hold_reduce(u64 address, u32 op, u32 payload, int is_signed);
void gpu_gl_rt_flush(u64 gva); /* render target to memory */
void gpu_gl_rt_reload(u64 gva); /* and back */

/* ============================================================ present and files */
void gpu_gl_present_buffer(u64 address, u32 width, u32 height, u32 pitch, u32 layout, u32 block_height_log2,
                           u32 pixel_format);
void gpu_gl_present_cpu(const u32* pixels, int width, int height, int stride);
u64 gpu_gl_screenshot(const char* path);
extern volatile int g_shot8_req; /* F8 was pressed */
void gpu_gl_rec_finish(void);

/* ============================================================ diagnostics */
u64 gpu_busy_ns(void);
void gpu_gl_dump_rts(void);
void gpu_gl_trace(const char* text);
void gpu_gl_stall_report(void);
void gpu_crash_note(void); /* a driver crash: notes the shader that was compiling */
#endif
