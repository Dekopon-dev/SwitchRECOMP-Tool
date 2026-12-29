/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
#include <ctype.h>
/* GM20B SASS -> GLSL 4.30, instruction by instruction. the driver compiles the result and it gets cached */
#include "shader.h"
#include "options.h"
#include "gpu_gl.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

int g_glsl_version = 440;
int g_vs_layer_ext = 1;
int g_rs_binding = 83;
int g_gl_ubo_blocks[6] = { 18, 18, 18, 18, 18, 18 };
/* ---- runaway-loop bound
   A shader with jumps runs as a loop over its blocks (while(true) switch(pc)). A loop that never ends hangs
   the GPU on the console too; on a PC the driver resets the device and the game dies with it. so every such
   loop stops after g_loop_limit steps (loop_limit= in the ini), turning a hang into a wrong result. A shader
   that hits the bound has a real bug (a translation error, or garbage read past a buffer), so every hit gets
   counted: the shader bumps its slot of an atomic counter buffer before bailing out, and gpu_gl.c reads the
   counters back and logs the shader's hash and stage. gpu_gl.c sets g_loop_hit_ok[stage] when the driver
   offers atomic counters in that stage. */
int g_loop_hit_ok[6]; /* atomic counters usable in this stage */
u32 g_loop_hit_slots; /* counters in the buffer, 0 = no reporting */
u64 g_loop_hit_hash[SWR_LOOP_HIT_MAX_SLOTS]; /* last shader given each slot, for the log */
u8 g_loop_hit_stage[SWR_LOOP_HIT_MAX_SLOTS];
#define B(v, lo, n) ((u32)(((v) >> (lo)) & ((1ull << (n)) - 1)))

#include "shader/01_text.inc"
#include "shader/02_opcode_table.inc"
#include "shader/03_context.inc"
#include "shader/04_textures.inc"
#include "shader/05_per_instruction_translation.inc"
#include "shader/06_walk.inc"
