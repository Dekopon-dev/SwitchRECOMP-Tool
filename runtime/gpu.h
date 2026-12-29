/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the gpu's front end: channels, the engines that run the commands, and its view of memory. drawing is the
   renderer's job, in gpu_gl */
#ifndef SWR_GPU_H
#define SWR_GPU_H
#include "gpu_regs.h"
#include "rt.h"

/* ============================================================ channels, gpu/host.c */
/* pixels or data that come inside the commands (LAUNCH_DMA and LOAD_INLINE_DATA) */
typedef struct {
  u8* data;
  u32 capacity, size, received;
  u64 address;
  int is_pitch;
  u32 pitch, line_length, line_count;
  u32 block_height, block_depth; /* log2, in gobs */
  u32 width, height, layer, x, y; /* of the image. x and the width in bytes */
} InlineUpload;

/* a command header and its data. they can be in different entries of the gpfifo */
typedef struct {
  u32 operation, subchannel, method, count, done;
} MethodBatch;

enum {
  MACRO_CODE_SIZE = 0x2000,
  MACRO_COUNT = 0x100,
  MACRO_PARAMS_MAX = 0x10000
}; /* words */

typedef struct {
  u32 code[MACRO_CODE_SIZE], start[MACRO_COUNT];
  u32 code_pointer, start_pointer; /* where the next upload goes */
  int is_collecting; /* a call got here, but not all its parameters */
  u32 called, param_count, params[MACRO_PARAMS_MAX];
} MacroState;

typedef struct GpuChannel {
  u32 id;
  u32 classes[8]; /* by subchannel */
  u32 host[0x40];
  u32 r3d[0x1000]; /* what each engine got in its registers */
  u32 rcomp[0x1000];
  u32 r2d[0x400];
  u32 rdma[0x200];
  u32 ri2m[0x80];
  InlineUpload upload;
  MethodBatch batch;
  MacroState macros;
} GpuChannel;

void gpu_submit_now(u64* entries, u32 n, u32 channel);

/* ============================================================ gpu/memory.c */
int gmem_read(u64 gva, void* dst, u64 size);
int gmem_write(u64 gva, const void* src, u64 size);
u8* gmem_ptr(u64 gva, u64 size); /* NULL when it isn't contiguous on the host */
u32 gmem_r32(u64 gva);
void gmem_w32(u64 gva, u32 v);
void gmem_w64(u64 gva, u64 v);

/* a record of what the gpu wrote, to find out if a buffer changed without reading it */
extern u64 g_gw_gen; /* writes so far */
void gpu_mem_written(u64 gva, u64 size);
int gpu_mem_dirty_since(u64 generation, u64 gva, u64 size);

/* ============================================================ gpu/block_linear.c. heights and depths of
 * blocks in log2 */
u64 bl_offset(u32 x_bytes, u32 y, u32 z, u32 width_bytes, u32 height, u32 block_height, u32 block_depth);
void deswizzle(u8* dst, u32 dst_pitch, const u8* src, u32 width_bytes, u32 height, u32 block_height);
void swizzle(u8* dst, const u8* src, u32 src_pitch, u32 width_bytes, u32 height, u32 block_height);
u32 color_format_size(
    u32 format); /* bytes of a pixel. M3D_SET_COLOR_TARGET_FORMAT_V_* and the 2D engine's are the same */

/* ============================================================ semaphores and reports, gpu/semaphore.c */
u64 gpu_ticks(void); /* the time that goes in the reports */
extern volatile u64 g_gpu_sub_ns; /* when the running commands were submitted */
void gpu_sem_reduce(u64 address, u32 op, u32 payload, int is_signed); /* MHOST_SEMAPHORED_REDUCTION_* */
int gpu_report_is_estimate(u64 address);
void semaphore_release(u64 address, u64 value, int is_one_word); /* the four word kind has the time too */
void semaphore_reduce(u64 address, u32 op, u32 payload, int is_signed);
void report_semaphore(const u32* regs,
                      u32 command); /* SET_REPORT_SEMAPHORE_D of the 3D or the compute engine */

/* ============================================================ engines. each one takes the methods of its
 * class */
void maxwell3d_method(GpuChannel* ch, u32 method, u32 value, int is_last);
void compute_method(GpuChannel* ch, u32 method, u32 value, int is_last);
void kepler_i2m_method(GpuChannel* ch, u32 method, u32 value);
void fermi2d_method(GpuChannel* ch, u32 method, u32 value);
void dma_method(GpuChannel* ch, u32 method, u32 value);

/* gpu/inline_to_memory.c. three engines have it, with the same registers */
void inline_upload_start(GpuChannel* ch, const u32* regs);
void inline_upload_data(GpuChannel* ch, u32 value);

void macro_run(GpuChannel* ch, u32 index, const u32* params, u32 count); /* gpu/macro.c */

/* a draw waits for the next one, which can be the same with another instance */
void r3d_pending_flush(void);
int r3d_pending_on(void);

/* ============================================================ gpu/draw.c, work for the active renderer */
void r3d_draw(GpuChannel* ch, int indexed, u32 topology, u32 first, u32 count, u32 base_vertex,
              u32 base_instance, u32 instances);
void r3d_clear(GpuChannel* ch, u32 value);
void r3d_const_upload(GpuChannel* ch, u32 value);
void r3d_cb_bind(GpuChannel* ch, int stage, u32 value);

typedef struct { /* of the 2D engine */
  u32 format, linear, bh, pitch, width, height; /* bh is log2 */
  u64 addr;
} Surf2D;
/* 0 when the renderer leaves it to the software copy */
int r3d_blit(Surf2D* src, Surf2D* dst, int dx, int dy, int dw, int dh, double sx, double sy, double sdx,
             double sdy);
int r3d_blit_gl(Surf2D* src, Surf2D* dst, int dx, int dy, int dw, int dh, double sx, double sy, double sdx,
                double sdy);

/* ============================================================ for the profile */
extern u64 g_draws_merged;
extern volatile u64 g_compute_launches, g_dma_copies;
#endif
