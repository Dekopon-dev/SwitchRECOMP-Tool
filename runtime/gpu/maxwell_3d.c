/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the 3D engine: keeps what the game writes in its registers and starts the methods that do something */
#include "gpu.h"
#include "gpu_gl.h"

/* ============================================================ draws */
/* a draw with instances comes as one BEGIN and END per instance. they wait here and go to the renderer as a
 * single draw */
typedef struct {
  GpuChannel* ch;
  int is_indexed;
  u32 topology, first, count, base_vertex, base_instance;
} Draw;

static Draw g_pending;
static int g_has_pending;
static u32 g_pending_instances;
static u32 g_instance; /* the one between the current BEGIN and END */
u64 g_draws_merged;

int r3d_pending_on(void) {
  return g_has_pending;
}

void r3d_pending_flush(void) {
  const Draw* d = &g_pending;
  if (!g_has_pending)
    return;
  g_has_pending = 0;
  r3d_draw(d->ch, d->is_indexed, d->topology, d->first, d->count, d->base_vertex, d->base_instance,
           g_pending_instances);
}

static int is_next_instance(u32 begin) {
  return FIELD(M3D_BEGIN_INSTANCE_ID, begin) == M3D_BEGIN_INSTANCE_ID_SUBSEQUENT;
}

static void begin_draw(u32 value) {
  if (is_next_instance(value))
    g_instance++;
  else if (FIELD(M3D_BEGIN_INSTANCE_ID, value) == M3D_BEGIN_INSTANCE_ID_FIRST)
    g_instance = 0;
}

static Draw draw_from_registers(GpuChannel* ch) {
  const u32* r = ch->r3d;
  int is_indexed = r[M3D_DRAW_INDEX_BUFFER] != 0;
  return (Draw){
    .ch = ch,
    .is_indexed = is_indexed,
    .topology = FIELD(M3D_BEGIN_OP, r[M3D_BEGIN]),
    .first = r[is_indexed ? M3D_SET_INDEX_BUFFER_F : M3D_SET_VERTEX_ARRAY_START],
    .count = r[is_indexed ? M3D_DRAW_INDEX_BUFFER : M3D_DRAW_VERTEX_ARRAY],
    .base_vertex = is_indexed ? r[M3D_SET_GLOBAL_BASE_VERTEX_INDEX] : 0,
    .base_instance = r[M3D_SET_GLOBAL_BASE_INSTANCE_INDEX],
  };
}

static int is_same_draw(const Draw* a, const Draw* b) {
  return a->ch == b->ch && a->is_indexed == b->is_indexed && a->topology == b->topology &&
         a->first == b->first && a->count == b->count && a->base_vertex == b->base_vertex &&
         a->base_instance == b->base_instance;
}

static void end_draw(GpuChannel* ch) {
  Draw draw = draw_from_registers(ch);
  if (g_has_pending && is_next_instance(ch->r3d[M3D_BEGIN]) && is_same_draw(&draw, &g_pending)) {
    g_draws_merged++;
  } else {
    r3d_pending_flush();
    g_pending = draw;
    g_has_pending = 1;
  }
  g_pending_instances = g_instance + 1;
  /* a draw uses up the counts, or the next one without indices would find the ones of this */
  ch->r3d[M3D_DRAW_INDEX_BUFFER] = 0;
  ch->r3d[M3D_DRAW_VERTEX_ARRAY] = 0;
}

/* the pending draw can wait for more instances only while nothing that it uses changes */
static int keeps_pending(const GpuChannel* ch, u32 method, u32 value) {
  switch (method) {
    case M3D_BEGIN:
      return is_next_instance(value);
    case M3D_END:
    case M3D_SET_VERTEX_ARRAY_START:
    case M3D_DRAW_VERTEX_ARRAY:
    case M3D_SET_INDEX_BUFFER_F:
    case M3D_DRAW_INDEX_BUFFER:
      return 1;
    case M3D_LOAD_MME_INSTRUCTION_RAM_POINTER:
    case M3D_LOAD_MME_INSTRUCTION_RAM:
    case M3D_LOAD_MME_START_ADDRESS_RAM_POINTER:
    case M3D_LOAD_MME_START_ADDRESS_RAM:
    case M3D_LAUNCH_DMA:
    case M3D_LOAD_INLINE_DATA:
    case M3D_INCREMENT_SYNC_POINT:
    case M3D_CLEAR_SURFACE:
    case M3D_SET_REPORT_SEMAPHORE_D:
    case M3D_LOAD_CONSTANT_BUFFER(0)... M3D_LOAD_CONSTANT_BUFFER(15):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(0):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(1):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(2):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(3):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(4):
      return 0;
  }
  return ch->r3d[method] == value;
}

/* ============================================================ methods */
#define MACRO_METHODS M3D_CALL_MME_MACRO(0) /* from here on they call macros, two methods for each one */
#define METHOD_MASK (ARRAY_LEN(((GpuChannel*)0)->r3d) - 1)

/* the parameters can come in several words, the macro runs with the last one */
static void call_macro(GpuChannel* ch, u32 method, u32 value, int is_last) {
  MacroState* m = &ch->macros;
  if (!m->is_collecting) {
    m->is_collecting = 1;
    m->called = (method - MACRO_METHODS) / 2;
    m->param_count = 0;
  }
  if (m->param_count < MACRO_PARAMS_MAX)
    m->params[m->param_count++] = value;
  if (!is_last)
    return;
  m->is_collecting = 0;
  macro_run(ch, m->called, m->params, m->param_count);
  m->param_count = 0;
}

static void increment_syncpoint(u32 value) {
  if (FIELD(M3D_INCREMENT_SYNC_POINT_CONDITION, value) == M3D_INCREMENT_SYNC_POINT_CONDITION_ROP_WRITES_DONE)
    gpu_gl_stream_incr(FIELD(M3D_INCREMENT_SYNC_POINT_INDEX, value));
}

void maxwell3d_method(GpuChannel* ch, u32 method, u32 value, int is_last) {
  MacroState* macros = &ch->macros;
  if (method >= MACRO_METHODS) {
    call_macro(ch, method, value, is_last);
    return;
  }
  if (g_has_pending && (g_pending.ch != ch || !keeps_pending(ch, method, value)))
    r3d_pending_flush();
  ch->r3d[method] = value;
  switch (method) {
    case M3D_LOAD_MME_INSTRUCTION_RAM_POINTER:
      macros->code_pointer = value;
      break;
    case M3D_LOAD_MME_INSTRUCTION_RAM:
      macros->code[macros->code_pointer++ % MACRO_CODE_SIZE] = value;
      break;
    case M3D_LOAD_MME_START_ADDRESS_RAM_POINTER:
      macros->start_pointer = value;
      break;
    case M3D_LOAD_MME_START_ADDRESS_RAM:
      macros->start[macros->start_pointer++ % MACRO_COUNT] = value;
      break;
    case M3D_LAUNCH_DMA:
      inline_upload_start(ch, ch->r3d);
      break;
    case M3D_LOAD_INLINE_DATA:
      inline_upload_data(ch, value);
      break;
    case M3D_INCREMENT_SYNC_POINT:
      increment_syncpoint(value);
      break;
    case M3D_CLEAR_SURFACE:
      r3d_clear(ch, value);
      break;
    case M3D_SET_REPORT_SEMAPHORE_D:
      report_semaphore(ch->r3d, value);
      break;
    case M3D_BEGIN:
      begin_draw(value);
      break;
    case M3D_END:
      end_draw(ch);
      break;
    case M3D_LOAD_CONSTANT_BUFFER(0)... M3D_LOAD_CONSTANT_BUFFER(15):
      r3d_const_upload(ch, value);
      break;
    case M3D_BIND_GROUP_CONSTANT_BUFFER(0):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(1):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(2):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(3):
    case M3D_BIND_GROUP_CONSTANT_BUFFER(4):
      r3d_cb_bind(ch, (method - M3D_BIND_GROUP_CONSTANT_BUFFER(0)) / 8, value);
      break;
  }
}
