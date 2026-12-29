/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* GL 4.3 renderer for the maxwell command stream. it runs on its own thread like the real gpu, the game
   submits pushbuffers, this runs them and signals the syncpoints. textures, buffers and shaders get
   translated once and cached */
#include "gpu.h"
#include "gpu_gl.h"
#include "audio.h"
#include "display.h"
#include "lsfg.h"
#include "rec.h"
#include "snxvk_glue.h"
#include "texture_decode.h"
#include "render_condition.h"
#include <time.h>
#include <math.h>
#include "glfn.h"
#include "shader.h"

int g_gl = 0; /* active renderer */
static int g_gl_ready;
#include "glq.h"

/* GL calls in this file go through glq when it's on */
#define backend_gl_proc glq_proc
#define backend_gl_swap glq_swap
#define backend_gl_worker_current glq_worker_current
u64 g_draws;
static u32 g_submit_epoch;
static __thread int t_gpu_thread; /* GL context owner */
static const char* volatile g_gpu_phase;
static volatile u64 g_gpu_phase_t0; /* what the GPU thread is on, for the stall report */
static void cs_complete(int wait);
static void cs_kick_async(void);
static int cs_inflight(void);
static void cs_submit_done(u32 id, u32 n);
static void cs_stale_check(void);
static u64 g_gpu_busy;
static u64 st_tex_ok, st_tex_null, st_tex_mismatch, st_tex_rt;

u64 gpu_busy_ns(void) {
  return __atomic_load_n(&g_gpu_busy, __ATOMIC_RELAXED);
}

static u64 st_compiling, st_cb_skip, st_cb_bytes, st_vb_hashed, st_vb_up, st_tex_up;
static u64 st_noshader, st_shfail, st_noprog, st_nort, st_drawn, st_clears, st_pres_rt, st_pres_cpu,
    st_shaders;
#include "render_scale.h"
static float g_draw_scale = 1.0f;
static void rs_update(void);
static float g_scale = 1.0f; /* internal res scale, 0.25..4 */
static u32 SC(u32 v) {
  return swr_scaled_dim(v, g_scale);
}

static u32 g_last_cw, g_last_ch; /* last color target size, used to spot shadow passes */
static float fabsf_(float x) {
  return x < 0 ? -x : x;
}

#define HALF_FLOAT_0_5 0x3800
#define HALF_FLOAT_ONE 0x3C00
#define HALF_FLOAT_INF 0x7C00

#include "gpu_gl/01_work_queue.inc"
#include "gpu_gl/02_formats.inc"
#include "gpu_gl/03_texture_cache.inc"
#include "gpu_gl/04_shaders_and_programs.inc"
#include "gpu_gl/05_shader_compile_thread.inc"
#include "gpu_gl/06_separable_programs.inc"
#include "gpu_gl/07_framebuffers.inc"
#include "gpu_gl/08_gpu_time_per_pass.inc"
#include "gpu_gl/09_rt_memory_gpu_2d_blits.inc"
#include "gpu_gl/10_fixed_state.inc"
#include "gpu_gl/11_drawing.inc"
#include "gpu_gl/12_f5_frame_trace.inc"
#include "gpu_gl/13_present.inc"
#include "gpu_gl/14_f8_full_res_screenshot.inc"
#include "gpu_gl/15_lsfg_frame_gen.inc"
#include "gpu_gl/16_shader_pack.inc"
#include "gpu_gl/17_startup_screen.inc"
#include "gpu_gl/18_compute.inc"
