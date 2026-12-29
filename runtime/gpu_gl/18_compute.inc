/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ compute (kepler compute class, QMD)
   SMO fires ~25 dispatches a frame (particles, sims) that touch global memory and a 3D texture. QMD ->
   compute GLSL, bind cbufs, textures and ssbos ({addr,size} in c0), and copy back whatever got written to
   guest memory after */
/* compute output goes gpu side into a staging buffer and gets read back in one go: before the next draw, at
   the end of the submit, or earlier if another dispatch reads that memory */
/* moff: where the dispatch's write bits for this buffer sit in the same staging buffer (0 = none, copy it
 * all) */
typedef struct {
  u64 addr;
  u32 off, size, moff;
} CsPend;
static GLuint g_cs_stage;
static u32 g_cs_stage_cap, g_cs_stage_used;
static int g_cs_npend;
static CsPend g_cs_pend[256];

/* only the words a dispatch stored to go back to guest memory, like on hw. the rest of the bound range is a
   copy from dispatch time and the cpu may have written there since, copying it all back undid those writes a
   frame late. the shader sets one bit per stored word (swr_wmark). */

/* the readback is async: at the end of every submit the staging copy gets a fence and gets picked up once
   it's signaled. only a real read of that memory (draw, texture, DMA, another compute) has to wait */
static struct {
  GLuint buf;
  u32 cap, used;
  GLsync fence;
  int n;
  CsPend p[256];
} g_cs_fl; /* in flight */

static u64 g_cs_lo = ~0ull, g_cs_hi; /* bounds of everything pending/in flight, for a quick reject */
static u64 g_cs_fl_t0; /* when the copy in flight was kicked */
static int g_cs_busy;
volatile int g_cs_any; /* g_cs_any: anything pending/in flight (gmem_ptr/gmem_read check it) */
/* what has to wait for the results in flight, in stream order: syncpoint incrs (kind 0), semaphore writes (1)
   and semaphore reductions (2: id=op, n=payload, len=signed) */
typedef struct {
  u8 kind, len;
  u32 id, n;
  u64 addr;
  u8 data[16];
} CsHeld;
static CsHeld g_cs_incs[64];
static int g_cs_nincs;

/* the words whose bit is set, in runs */
static void cs_put_marked(u64 addr, const u8* src, const u32* bits, u32 size) {
  u8* dst = gmem_ptr(addr, size);
  u32 nw = size / 4;
  for (u32 w = 0; w < nw;) {
    if (!bits[w >> 5]) {
      w = (w | 31) + 1;
      continue;
    }
    if (!((bits[w >> 5] >> (w & 31)) & 1)) {
      w++;
      continue;
    }
    u32 e = w + 1;
    while (e < nw && ((bits[e >> 5] >> (e & 31)) & 1))
      e++;
    if (dst)
      memcpy(dst + w * 4, src + w * 4, (e - w) * 4);
    else
      gmem_write(addr + w * 4, src + w * 4, (e - w) * 4);
    w = e;
  }
}

static void cs_apply(const u8* tmp, const CsPend* p, int n) {
  g_cs_busy = 1;
  /* cached vertex/storage buffers on this range are stale */
  g_csgen++;
  for (int i = 0; i < n; i++)
    for (u64 b = p[i].addr >> 16, e = (p[i].addr + p[i].size - 1) >> 16; b <= e; b++)
      g_csblk[b & 0xFFFF] = g_csgen;
  for (int i = 0; i < n; i++) {
    u8* dst = gmem_ptr(p[i].addr, p[i].size);
    if (p[i].moff)
      cs_put_marked(p[i].addr, tmp + p[i].off, (const u32*)(tmp + p[i].moff), p[i].size);
    else if (dst)
      memcpy(dst, tmp + p[i].off, p[i].size);
    else
      gmem_write(p[i].addr, tmp + p[i].off, p[i].size);
    if (dst)
      for (u64 c = (u64)(dst - g_mem), ce = c + p[i].size; c < ce; c = (c | 0xFFFF) + 1)
        ww_touch(c);
    gpu_mem_written(p[i].addr, p[i].size);
  } /* constant buffers cached this submit too */
  g_cs_busy = 0;
}

static u8* cs_tmp(u32 n) {
  static u8* tmp;
  static u32 cap;
  if (cap < n) {
    tmp = realloc(tmp, n);
    cap = n;
  }
  return tmp;
}

static void cs_release_held(void) {
  for (int i = 0; i < g_cs_nincs; i++) {
    CsHeld* h = &g_cs_incs[i];
    if (h->kind == 0)
      for (u32 k = 0; k < h->n; k++)
        syncpt_incr(h->id);
    else if (h->kind == 1)
      gmem_write(h->addr, h->data, h->len);
    else
      gpu_sem_reduce(h->addr, h->id, h->n, h->len);
  }
  g_cs_nincs = 0;
}

/* next free slot while something is in flight. with every slot taken it waits for the readback, which frees
   them. only lost GPU work (cs_complete) leaves them taken, and then they get released so nothing writes past
   g_cs_incs */
static CsHeld* cs_hold_slot(void) {
  if (!g_cs_fl.fence)
    return NULL;
  if (g_cs_nincs >= 64) {
    cs_complete(1);
    if (g_cs_nincs >= 64)
      cs_release_held();
    if (!g_cs_fl.fence)
      return NULL;
  }
  CsHeld* h = &g_cs_incs[g_cs_nincs++];
  memset(h, 0, sizeof *h);
  return h;
}

/* waiting for the compute readback in flight.
   wait=0 only polls. wait=1 blocks on the fence with glClientWaitSync until the GPU signals it, so the
   results and the fence writes held behind them (cs_hold_*) only go out after the GPU really finished, in
   stream order. the wait runs in CS_WAIT_SLICE_NS slices just to log progress. A fence still unsignaled after
   CS_GPU_LOST_NS means lost GPU work: every driver resets a GPU busy that long (Windows TDR kicks in at 2 s).
   the game would wait on those fences forever, so the held writes go out with an error in the log. late
   results, if any, still land whenever the fence signals. */
#define CS_WAIT_SLICE_NS 1000000000ull /* progress log interval */
#define CS_GPU_LOST_NS 10000000000ull /* well past any driver's GPU reset timeout */
static void cs_complete(int wait) {
  if (!g_cs_fl.fence)
    return;
  if (!p_cws)
    goto done; /* no sync objects: GL runs synchronously here, the copy is complete */
  for (;;) {
    GLenum r = p_cws(g_cs_fl.fence, GL_SYNC_FLUSH_COMMANDS_BIT, wait ? CS_WAIT_SLICE_NS : 0);
    if (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED)
      break;
    if (r == GL_WAIT_FAILED) {
      static int nl;
      if (nl++ < 4)
        LOG("gpu: ERROR waiting for the compute readback (GL_WAIT_FAILED): GPU lost, releasing %d held fence "
            "write(s)\n",
            g_cs_nincs);
      cs_release_held();
      return;
    }
    if (!wait)
      return; /* GL_TIMEOUT_EXPIRED on a poll: not done yet */
    u64 waited = plat_ns() - g_cs_fl_t0;
    if (waited >= CS_GPU_LOST_NS) {
      static int nl;
      if (nl++ < 4)
        LOG("gpu: ERROR compute readback not signaled after %.0f s: the GPU work was lost (driver "
            "hang/reset). Releasing %d held fence write(s) so the game doesn't wait forever\n",
            waited / 1e9, g_cs_nincs);
      cs_release_held();
      return;
    }
    {
      static int nl;
      if (nl++ < 8)
        LOG("gpu: compute readback still running after %.1f s, waiting\n", waited / 1e9);
    }
  }
done:
  if (p_ds)
    p_ds(g_cs_fl.fence);
  g_cs_fl.fence = 0;
  u8* tmp = cs_tmp(g_cs_fl.used);
  glBindBuffer(GL_COPY_READ_BUFFER, g_cs_fl.buf);
  glGetBufferSubData(GL_COPY_READ_BUFFER, 0, g_cs_fl.used, tmp);
  cs_apply(tmp, g_cs_fl.p, g_cs_fl.n);
  g_cs_fl.n = 0;
  g_cs_fl.used = 0;
  g_cs_any = g_cs_npend > 0;
  if (!g_cs_any) {
    g_cs_lo = ~0ull;
    g_cs_hi = 0;
  }
  /* submits that finished while this was in flight only count as done now, the game waits on them before
   * reading */
  cs_release_held();
}

/* syncpoint incrs of a submit get held back (in order) while compute results are in flight */
static void cs_submit_done(u32 id, u32 n) {
  CsHeld* h = cs_hold_slot();
  if (h) {
    h->id = id;
    h->n = n;
    return;
  }
  for (u32 k = 0; k < n; k++)
    syncpt_incr(id);
}

/* semaphore writes from the stream wait for the compute results before them too. NVN fences are semaphores:
   the cpu checks the word and when it moved takes the GPU's output as done. tomodachi got its culling results
   that way before the readback landed, read nothing visible and dropped every house, tree and mii for a frame
   (only the island and some shadows left). 1 = held, the caller doesn't write */
static CsHeld* cs_hold_sem(void) {
  if (!t_gpu_thread)
    return NULL;
  if (g_cs_npend)
    cs_kick_async();
  return cs_hold_slot();
}

int gpu_gl_hold_write(u64 addr, const void* data, u32 len) {
  if (len > 16)
    return 0;
  CsHeld* h = cs_hold_sem();
  if (!h)
    return 0;
  h->kind = 1;
  h->len = (u8)len;
  h->addr = addr;
  memcpy(h->data, data, len);
  return 1;
}

int gpu_gl_hold_reduce(u64 addr, u32 op, u32 payload, int is_signed) {
  CsHeld* h = cs_hold_sem();
  if (!h)
    return 0;
  h->kind = 2;
  h->addr = addr;
  h->id = op;
  h->n = payload;
  h->len = (u8)(is_signed != 0);
  return 1;
}

/* an incr inside the stream means everything before it is done, so it has to go after any pending compute
 * results */
void gpu_gl_stream_incr(u32 id) {
  if (!t_gpu_thread) {
    syncpt_incr(id);
    return;
  }
  if (g_cs_npend)
    cs_kick_async();
  cs_submit_done(id, 1);
}

/* the stream is about to wait on a syncpoint: flush everything in flight */
void gpu_gl_before_syncwait(void) {
  if (t_gpu_thread && g_cs_fl.fence)
    cs_complete(1);
}

static int cs_inflight(void) {
  return g_cs_fl.fence != 0;
}

/* idle GPU thread: nothing calls cs_complete(1) here, so this checks whether the readback in flight got lost
   (see cs_complete). A normal readback gets picked up by the cs_complete(0) poll that runs right before this
 */
static void cs_stale_check(void) {
  if (!g_cs_fl.fence || !g_cs_nincs || plat_ns() - g_cs_fl_t0 < CS_GPU_LOST_NS)
    return;
  cs_complete(0);
  if (!g_cs_fl.fence || !g_cs_nincs)
    return;
  static int nl;
  if (nl++ < 4)
    LOG("gpu: ERROR compute readback in flight for %.0f s with the GPU thread idle: the GPU work was lost. "
        "Releasing %d held fence write(s)\n",
        (plat_ns() - g_cs_fl_t0) / 1e9, g_cs_nincs);
  cs_release_held();
}

/* stall dump: what the GPU side is doing when the game stops presenting */
void gpu_gl_stall_report(void) {
  if (!g_gl)
    return;
  u64 now = plat_ns();
  const char* ph = g_gpu_phase;
  u64 p0 = g_gpu_phase_t0;
  LOG("  gpu thread: %s", ph ? ph : "idle");
  if (ph)
    LOG(" for %.0f ms", (now - p0) / 1e6);
  LOG(" | compute: %d held fence write(s), readback %s", g_cs_nincs, g_cs_fl.fence ? "in flight" : "none");
  if (g_cs_fl.fence)
    LOG(" for %.0f ms", (now - g_cs_fl_t0) / 1e6);
  LOG("\n");
  {
    char b[300];
    glq_stall_report(b, sizeof b);
    LOG("  GL thread: %s\n", b);
  }
  {
    const char* w = g_wk_phase;
    u64 w0 = g_wk_t0;
    if (g_worker == 1) {
      LOG("  compile thread: %s", w ? w : "idle");
      if (w)
        LOG(" for %.0f ms", (now - w0) / 1e6);
      LOG("%s\n", g_excl ? " (driver exclusive mode)" : "");
    }
  }
  wd_report();
}

/* sync path: land everything pending/in flight in guest memory now */
void cs_flush_pending(void) {
  cs_complete(1);
  if (!g_cs_npend) {
    g_cs_any = 0;
    g_cs_lo = ~0ull;
    g_cs_hi = 0;
    return;
  }
  glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
  glBindBuffer(GL_COPY_READ_BUFFER, g_cs_stage);
  u8* tmp = cs_tmp(g_cs_stage_used);
  glGetBufferSubData(GL_COPY_READ_BUFFER, 0, g_cs_stage_used, tmp);
  cs_apply(tmp, g_cs_pend, g_cs_npend);
  g_cs_npend = 0;
  g_cs_stage_used = 0;
  g_cs_any = 0;
  g_cs_lo = ~0ull;
  g_cs_hi = 0;
}

/* end of submit: pending copy goes in flight with a fence */
static void cs_kick_async(void) {
  if (!g_cs_npend)
    return;
  static int sync = -1;
  if (sync < 0)
    sync = getenv("SWR_CS_SYNC") != NULL || !p_fs || !p_cws || !p_ds;
  if (sync) {
    cs_flush_pending();
    return;
  }
  cs_complete(1); /* one in flight at a time */
  if (g_cs_fl.fence) {
    if (p_ds)
      p_ds(g_cs_fl.fence);
    g_cs_fl.fence = 0;
    g_cs_fl.n = 0;
    cs_release_held();
  } /* timed out: drop it, don't leak it */
  glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
  GLuint b = g_cs_fl.buf;
  u32 c = g_cs_fl.cap;
  g_cs_fl.buf = g_cs_stage;
  g_cs_fl.cap = g_cs_stage_cap;
  g_cs_fl.used = g_cs_stage_used;
  g_cs_fl.n = g_cs_npend;
  memcpy(g_cs_fl.p, g_cs_pend, sizeof(CsPend) * g_cs_npend);
  g_cs_fl.fence = p_fs(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  g_cs_fl_t0 = plat_ns();
  glFlush();
  g_cs_stage = b;
  g_cs_stage_cap = c; /* the other staging buffer (0 = create on next use) */
  g_cs_npend = 0;
  g_cs_stage_used = 0;
  g_cs_any = 1;
}

/* gmem_ptr/gmem_read on the GPU thread hit memory a compute wrote that didn't land yet, pull it now */
void cs_mem_need(u64 a, u64 n) {
  if (a >= g_cs_hi || a + n <= g_cs_lo)
    return;
  if (g_cs_busy || !t_gpu_thread)
    return; /* GL from the GPU thread only */
  int hit = 0;
  for (int i = 0; i < g_cs_fl.n && !hit; i++)
    if (a < g_cs_fl.p[i].addr + g_cs_fl.p[i].size && g_cs_fl.p[i].addr < a + n)
      hit = 1;
  for (int i = 0; i < g_cs_npend && !hit; i++)
    if (a < g_cs_pend[i].addr + g_cs_pend[i].size && g_cs_pend[i].addr < a + n)
      hit = 1;
  if (hit) {
    u64 t0 = plat_ns();
    cs_flush_pending();
    st_cs_sync++;
    st_cs_sync_ns += plat_ns() - t0;
    static int nl;
    if (nl < 6) {
      nl++;
      LOG("gpu: waited %.1f ms for compute output at %llx (%llx bytes read)\n", (plat_ns() - t0) / 1e6,
          (unsigned long long)a, (unsigned long long)n);
    }
    trace_note("  (waited %.1f ms for compute output at %llx, %llx bytes)\n", (plat_ns() - t0) / 1e6,
               (unsigned long long)a, (unsigned long long)n);
  }
}

static int cs_pending_overlaps(u64 a, u32 n) {
  for (int i = 0; i < g_cs_npend; i++)
    if (a < g_cs_pend[i].addr + g_cs_pend[i].size && g_cs_pend[i].addr < a + n)
      return 1;
  return 0;
}

/* the newest overlapping result has to cover all of [a,a+n) (pending is newer than in flight) */
static int cs_gpu_src(u64 a, u64 n, GLuint* buf, u32* off) {
  static int off_ = -1;
  if (off_ < 0)
    off_ = getenv("SWR_CS_NO_GPUCOPY") != NULL;
  if (off_)
    return 0;
  if (!t_gpu_thread || g_cs_busy || a >= g_cs_hi || a + n <= g_cs_lo || n == 0)
    return 0;
  for (int i = g_cs_npend - 1; i >= 0; i--) {
    u64 pa = g_cs_pend[i].addr, pe = pa + g_cs_pend[i].size;
    if (a < pe && pa < a + n) {
      if (a >= pa && a + n <= pe && g_cs_stage) {
        *buf = g_cs_stage;
        *off = g_cs_pend[i].off + (u32)(a - pa);
        return 1;
      }
      return 0;
    }
  }
  if (g_cs_fl.fence)
    for (int i = g_cs_fl.n - 1; i >= 0; i--) {
      u64 pa = g_cs_fl.p[i].addr, pe = pa + g_cs_fl.p[i].size;
      if (a < pe && pa < a + n) {
        if (a >= pa && a + n <= pe && g_cs_fl.buf) {
          *buf = g_cs_fl.buf;
          *off = g_cs_fl.p[i].off + (u32)(a - pa);
          return 1;
        }
        return 0;
      }
    }
  return 0;
}

/* a buffer the GPU wrote (compute or a draw) goes into the staging buffer to be read back: the data, then its
   write bits (wmb at word wbase, 0 = no bits: the whole range goes back) */
static void cs_stage_push(GLuint src, u32 size, u64 addr, GLuint wmb, u32 wbase) {
  u32 mb = wmb ? (size / 4 + 31) / 32 * 4 : 0, dsz = (size + 15) & ~15u;
  if (g_cs_npend >= 256 || g_cs_stage_used + dsz + mb > (32u << 20))
    cs_flush_pending();
  u32 need = g_cs_stage_used + dsz + mb;
  if (!g_cs_stage || need > g_cs_stage_cap) { /* growing: read back what's pending first */
    cs_flush_pending();
    u32 nc = g_cs_stage_cap ? g_cs_stage_cap * 2 : (1u << 20);
    while (nc < dsz + mb)
      nc *= 2;
    if (!g_cs_stage)
      glGenBuffers(1, &g_cs_stage);
    glBindBuffer(GL_COPY_WRITE_BUFFER, g_cs_stage);
    glBufferData(GL_COPY_WRITE_BUFFER, nc, NULL, GL_DYNAMIC_READ);
    g_cs_stage_cap = nc;
  }
  glBindBuffer(GL_COPY_READ_BUFFER, src);
  glBindBuffer(GL_COPY_WRITE_BUFFER, g_cs_stage);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, g_cs_stage_used, size);
  if (wmb) {
    glBindBuffer(GL_COPY_READ_BUFFER, wmb);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, (GLintptr)wbase * 4, g_cs_stage_used + dsz,
                        mb);
  }
  CsPend* q = &g_cs_pend[g_cs_npend++];
  q->addr = addr;
  q->off = g_cs_stage_used;
  q->size = size;
  q->moff = wmb ? g_cs_stage_used + dsz : 0;
  g_cs_any = 1;
  if (addr < g_cs_lo)
    g_cs_lo = addr;
  if (addr + size > g_cs_hi)
    g_cs_hi = addr + size;
  g_cs_stage_used = (g_cs_stage_used + dsz + mb + 255) & ~255u;
}

/* format class for raw SUST.D / SULD.D: 0 f32, 1 f16, 2 unorm8, 3 unorm16 */
static int fmt_cls(GLenum f) {
  switch (f) {
    case GL_R16F:
    case GL_RG16F:
    case GL_RGBA16F:
      return 1;
    case GL_R8:
    case GL_RG8:
    case GL_RGBA8:
    case GL_SRGB8_ALPHA8:
      return 2;
    case GL_R16:
    case GL_RG16:
    case GL_RGBA16:
      return 3;
    default:
      return 0;
  }
}

static GLenum img_fmt(GLenum f) {
  switch (f) {
    case GL_SRGB8_ALPHA8:
      return GL_RGBA8;
    case GL_RGBA32F:
    case GL_RGBA16F:
    case GL_RG32F:
    case GL_RG16F:
    case GL_R11F_G11F_B10F:
    case GL_R32F:
    case GL_R16F:
    case GL_RGBA32UI:
    case GL_RGBA16UI:
    case GL_RGB10_A2UI:
    case GL_RGBA8UI:
    case GL_RG32UI:
    case GL_RG16UI:
    case GL_RG8UI:
    case GL_R32UI:
    case GL_R16UI:
    case GL_R8UI:
    case GL_RGBA32I:
    case GL_RGBA16I:
    case GL_RGBA8I:
    case GL_RG32I:
    case GL_RG16I:
    case GL_RG8I:
    case GL_R32I:
    case GL_R16I:
    case GL_R8I:
    case GL_RGBA16:
    case GL_RGB10_A2:
    case GL_RGBA8:
    case GL_RG16:
    case GL_RG8:
    case GL_R16:
    case GL_R8:
    case GL_RGBA16_SNORM:
    case GL_RGBA8_SNORM:
    case GL_RG16_SNORM:
    case GL_RG8_SNORM:
    case GL_R16_SNORM:
    case GL_R8_SNORM:
      return f;
    default:
      return 0;
  }
}

typedef struct CsProg {
  u64 key;
  GLuint prog;
  int failed;
  ShaderInfo si;
  struct CsProg* next;
  GLint loc[4];
  int loc_ok;
  char* src;
  int tr_dumped;
} CsProg;

static CsProg* g_csp[256];
static u64 st_cs_run, st_cs_fail;
static u8 g_cs_cb_[8][0x10000];
static u32 g_cs_cbn[8];

static int cs_cb_read(u32 idx, u32 off, u32* out) {
  if (idx < 8 && off + 4 <= g_cs_cbn[idx]) {
    memcpy(out, g_cs_cb_[idx] + off, 4);
    return 1;
  }
  return 0;
}

void gpu_gl_dispatch(GpuChannel* ch, const u32* q, u64 code) {
  if (getenv("SWR_NO_COMPUTE"))
    return;
  r3d_pending_flush();
  u32* rc = ch->rcomp;
  u64 prog = code + q[8];
  u32 gx = q[12] & 0x7FFFFFFF, gy = q[13] & 0xFFFF, gz = q[13] >> 16, lx = q[18] >> 16, ly = q[19] & 0xFFFF,
      lz = q[19] >> 16, shm = q[17] & 0x3FFFF;
  if (!gx || !gy || !gz || !lx || !ly || !lz)
    return;
  /* cbufs from the QMD */
  u64 cba[8] = { 0 };
  for (int i = 0; i < 8; i++)
    if ((q[20] >> i) & 1) {
      cba[i] = ((u64)(q[30 + 2 * i] & 0xFF) << 32) | q[29 + 2 * i];
      u32 sz = (q[30 + 2 * i] >> 15) & 0x1FFFF;
      if (!sz || sz > 0x10000)
        sz = 0x10000;
      g_cs_cbn[i] = sz;
      gmem_read(cba[i], g_cs_cb_[i], sz);
    } else
      g_cs_cbn[i] = 0;
  static u8 buf[0x10000 + 80];
  memset(buf, 0, 80);
  gmem_read(prog, buf + 80, 0x10000);
  u64 key =
      fast_hash(buf + 80, 0x4000, 0) ^ ((u64)lx << 40) ^ ((u64)ly << 48) ^ ((u64)lz << 56) ^ ((u64)shm << 20);
  CsProg* p = g_csp[key & 255];
  while (p && p->key != key)
    p = p->next;
  if (!p) {
    p = calloc(1, sizeof *p);
    p->key = key;
    p->next = g_csp[key & 255];
    g_csp[key & 255] = p;
    memset(&p->si, 0, sizeof p->si);
    p->si.cs_local[0] = lx;
    p->si.cs_local[1] = ly;
    p->si.cs_local[2] = lz;
    p->si.shared_size = (int)shm;
    int (*old)(u32, u32, u32*) = g_shader_cb_read;
    g_shader_cb_read = cs_cb_read;
    char* src = shader_to_glsl(buf, sizeof buf, ST_CS, &p->si);
    g_shader_cb_read = old;
    if (!src || p->si.unsupported) {
      p->failed = 1;
      LOG("compute %016llx: not translated (%d instructions, first %s)\n", (unsigned long long)key,
          p->si.unsupported, p->si.first_unsupported);
      static int nd;
      if (g_opt_diag && nd < 16) {
        nd++;
        char fp[200];
        plat_mkdir("captures");
        plat_mkdir("captures/failed");
        snprintf(fp, sizeof fp, "captures/failed/%016llx_cs.bin", (unsigned long long)key);
        FILE* f = fopen(fp, "wb");
        if (f) {
          fwrite(buf + 80, 1, 0x10000, f);
          fclose(f);
        }
      }
    } else {
      char err[4096];
      GLuint sh = compile(GL_COMPUTE_SHADER, src, err, sizeof err);
      if (!sh) {
        p->failed = 1;
        LOG("compute %016llx failed to compile: %.600s\n", (unsigned long long)key, err);
      } else {
        GLuint pr = glCreateProgram();
        glAttachShader(pr, sh);
        glLinkProgram(pr);
        GLint ok = 0;
        glGetProgramiv(pr, GL_LINK_STATUS, &ok);
        glDeleteShader(sh);
        if (!ok) {
          glGetProgramInfoLog(pr, sizeof err, NULL, err);
          LOG("compute %016llx failed to link: %.600s\n", (unsigned long long)key, err);
          glDeleteProgram(pr);
          p->failed = 1;
        } else {
          p->prog = pr;
          static int said;
          if (said < 12) {
            said++;
            LOG("compute %016llx ready: block %ux%ux%u, %d global buffers, %d textures\n",
                (unsigned long long)key, lx, ly, lz, p->si.ngbuf, p->si.ntex);
          }
        }
      }
    }
    if (src && getenv("SWR_DUMP_SHADERS")) {
      char pth[128];
      snprintf(pth, sizeof pth, "shader_%016llx_cs.glsl", (unsigned long long)key);
      FILE* f = fopen(pth, "w");
      if (f) {
        fputs(src, f);
        fclose(f);
      }
    }
    p->src = src;
  } /* kept for F5 traces */
  if (p->failed || !p->prog) {
    st_cs_fail++;
    trace_note("COMPUTE %016llx (not translated: %d, first %s)\n", (unsigned long long)key, p->si.unsupported,
               p->si.first_unsupported);
    return;
  }
  glUseProgram(p->prog);
  g_pipe_on = 0;
  /* cbufs at binding 36+i (translator's 'other stages' range) */
  static GLuint ub[8];
  for (int i = 0; i < 8; i++)
    if (p->si.cbuf_mask & (1u << i)) {
      if (!ub[i])
        glGenBuffers(1, &ub[i]);
      glBindBuffer(GL_UNIFORM_BUFFER, ub[i]);
      static u8 z[0x10000];
      u32 n = g_cs_cbn[i];
      if (n) {
        if (n < 0x10000) {
          memcpy(z, g_cs_cb_[i], n);
          memset(z + n, 0, 0x10000 - n);
          glBufferData(GL_UNIFORM_BUFFER, 0x10000, z, GL_STREAM_DRAW);
        } else
          glBufferData(GL_UNIFORM_BUFFER, 0x10000, g_cs_cb_[i], GL_STREAM_DRAW);
      } else {
        memset(z, 0, sizeof z);
        glBufferData(GL_UNIFORM_BUFFER, 0x10000, z, GL_STREAM_DRAW);
      }
      glBindBufferRange(GL_UNIFORM_BUFFER, 36 + i, ub[i], 0, 0x10000);
      g_ub_bound[36 + i] = 0;
    }
  /* texture handles come from bank tex_cb_index (0x982) of the compute engine */
  GLint tcls[32] = { 0 }, tbpp[32] = { 0 }, icls[8] = { 0 }, ibpp[8] = { 0 };
  int nimg_ok = 0;
  {
    u64 tic_base = ((u64)rc[MCP_SET_TEX_HEADER_POOL_A] << 32) | rc[MCP_SET_TEX_HEADER_POOL_B],
        tsc_base = ((u64)rc[MCP_SET_TEX_SAMPLER_POOL_A] << 32) | rc[MCP_SET_TEX_SAMPLER_POOL_B];
    u32 tcb = rc[MCP_SET_BINDLESS_TEXTURE] & 7;
    for (int i = 0; i < p->si.ntex && i < 32; i++) {
      ShTex* st = &p->si.tex[i];
      u32 cb = st->bindless ? (st->bl_cbuf & 7) : tcb;
      u32 h = 0;
      cs_cb_read(cb, st->cbuf_off * 4, &h);
      if (st->bindless && st->bl2) {
        u32 h2 = 0;
        cs_cb_read(st->bl2_cbuf & 7, st->bl2_off * 4, &h2);
        h |= h2;
      }
      u32 tic[8], tsc[8];
      gmem_read(tic_base + (h & 0xFFFFF) * 32ull, tic, 32);
      gmem_read(tsc_base + ((h >> 20) & 0xFFF) * 32ull, tsc, 32);
      GLenum want = st->type == 2   ? GL_TEXTURE_3D
                    : st->type == 3 ? (st->array ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_CUBE_MAP)
                    : st->array     ? GL_TEXTURE_2D_ARRAY
                                    : GL_TEXTURE_2D;
      Tex* t = tex_from_tic(tic);
      GLuint id = t && t->target == want ? t->id : (t && tex_view(t, want) ? t->view : null_tex(want));
      glActiveTexture(GL_TEXTURE0 + 64 + i);
      glBindTexture(want, id);
      glBindSampler(64 + i, sampler_get(tsc));
      tcls[i] = t ? fmt_cls(t->f.ifmt) : 0;
      tbpp[i] = t && t->f.bpp ? (int)t->f.bpp : 4;
    }
    /* SUST targets */
    for (int i = 0; i < p->si.nimg && i < 8; i++) {
      u32 cb = p->si.img[i].bindless ? (p->si.img[i].bl_cbuf & 7) : tcb;
      u32 h = 0;
      cs_cb_read(cb, p->si.img[i].cbuf_off * 4, &h);
      u32 tic[8];
      gmem_read(tic_base + (h & 0xFFFFF) * 32ull, tic, 32);
      Tex* t = tex_from_tic(tic);
      GLenum f = t ? img_fmt(t->f.ifmt) : 0;
      icls[i] = t ? fmt_cls(t->f.ifmt) : 0;
      ibpp[i] = t && t->f.bpp ? (int)t->f.bpp : 4;
      if (t && f) {
        int ty = p->si.img[i].type;
        GLint lv = img_level(tic, t);
        glBindImageTexture(i, t->id, lv, (ty == 2 || ty == 4 || ty == 5) ? GL_TRUE : GL_FALSE, 0,
                           GL_WRITE_ONLY, f);
        t->gpu_written = 1;
        t->wgen++;
        nimg_ok++;
        trace_note("  image %d: %llx %ux%u mip %d of %u (tic levels %u..%u)%s\n", i,
                   (unsigned long long)t->gva, t->w, t->h, lv, t->levels, tic[7] & 0xF, (tic[7] >> 4) & 0xF,
                   t->is_rt ? " RT" : "");
        static int said;
        if (said < 8) {
          said++;
          LOG("compute: writes image %ux%ux%u at %llx (format %x, mip %d)\n", t->w, t->h, t->d,
              (unsigned long long)t->gva, f, lv);
        }
      } else {
        glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        static int said;
        if (said < 4) {
          said++;
          LOG("compute: image %d without a usable texture (tic %x)\n", i, h);
        }
      }
    }
    { /* cache the uniform locations per program, a glGet per dispatch stalls mesa_glthread */
      if (!p->loc_ok) {
        p->loc[0] = glGetUniformLocation(p->prog, "swr_ic");
        p->loc[1] = glGetUniformLocation(p->prog, "swr_ib");
        p->loc[2] = glGetUniformLocation(p->prog, "swr_tc");
        p->loc[3] = glGetUniformLocation(p->prog, "swr_tb");
        p->loc_ok = 1;
      }
      if (p->loc[0] >= 0)
        glUniform1iv(p->loc[0], 8, icls);
      if (p->loc[1] >= 0)
        glUniform1iv(p->loc[1], 8, ibpp);
      if (p->loc[2] >= 0)
        glUniform1iv(p->loc[2], 32, tcls);
      if (p->loc[3] >= 0)
        glUniform1iv(p->loc[3], 32, tbpp);
    }
    mb_reset();
  }
  wd_pass(NULL, key);
  gp_compute_begin(key, gx * gy * gz, 0); /* the buffer uploads below count for the compute too */
  /* ssbos */
  static GLuint sb[16];
  u64 sa[16];
  u32 ss[16];
  for (int i = 0; i < p->si.ngbuf && i < 16; i++) {
    if (!sb[i])
      glGenBuffers(1, &sb[i]);
    u32 v[3] = { 0, 0, 0 };
    cs_cb_read(0, p->si.gbuf_cbuf_off[i], &v[0]);
    cs_cb_read(0, p->si.gbuf_cbuf_off[i] + 4, &v[1]);
    cs_cb_read(0, p->si.gbuf_cbuf_off[i] + 8, &v[2]);
    sa[i] = ((u64)v[1] << 32) | v[0];
    ss[i] = v[2];
    if (!ss[i])
      ss[i] = 16;
    if (ss[i] > (16u << 20))
      ss[i] = 16u << 20;
    ss[i] = (ss[i] + 3) & ~3u;
    {
      GLuint gsb;
      u32 gso;
      if (sa[i] && g_cs_any && cs_gpu_src(sa[i], ss[i], &gsb, &gso)) {
        glBindBuffer(GL_COPY_WRITE_BUFFER, sb[i]);
        glBufferData(GL_COPY_WRITE_BUFFER, ss[i], NULL, GL_DYNAMIC_COPY);
        glBindBuffer(GL_COPY_READ_BUFFER, gsb);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, gso, 0, ss[i]);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, sb[i]);
        st_cs_gpucopy++;
        continue;
      }
    }
    if (sa[i] && cs_pending_overlaps(sa[i], ss[i])) {
      u64 t0 = plat_ns();
      cs_flush_pending();
      st_cs_sync++;
      st_cs_sync_ns += plat_ns() - t0;
    }
    static u8* tmp;
    static u32 cap;
    if (cap < ss[i]) {
      tmp = realloc(tmp, ss[i]);
      cap = ss[i];
    }
    if (sa[i])
      gmem_read(sa[i], tmp, ss[i]);
    else
      memset(tmp, 0, ss[i]);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, sb[i]);
    glBufferData(GL_SHADER_STORAGE_BUFFER, ss[i], tmp, GL_DYNAMIC_COPY);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, sb[i]);
  }
  /* write bits (swr_wmark): header with each buffer's bit offset and size in words, then the bits, all zero
   */
  static GLuint wmb;
  u32 wbase[16] = { 0 };
  if (p->si.gbuf_wmask) {
    static u32* wm;
    static u32 wcap;
    u32 nw = 32;
    for (int i = 0; i < p->si.ngbuf && i < 16; i++)
      if ((p->si.gbuf_wmask >> i) & 1) {
        wbase[i] = nw;
        nw += (ss[i] / 4 + 31) / 32;
      }
    if (wcap < nw) {
      wm = realloc(wm, nw * 4);
      wcap = nw;
    }
    memset(wm, 0, nw * 4);
    for (int i = 0; i < p->si.ngbuf && i < 16; i++)
      if ((p->si.gbuf_wmask >> i) & 1) {
        wm[i] = wbase[i];
        wm[16 + i] = ss[i] / 4;
      }
    if (!wmb)
      glGenBuffers(1, &wmb);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, wmb);
    glBufferData(GL_SHADER_STORAGE_BUFFER, nw * 4, wm, GL_DYNAMIC_COPY);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, p->si.ngbuf, wmb);
  }
  if (g_gp_cs.on) {
    u64 mbs = 0;
    for (int i = 0; i < p->si.ngbuf && i < 16; i++)
      mbs += ss[i];
    g_gp_p[g_gp_n - 1].mb = (u32)((mbs + (1u << 19)) >> 20);
  }
  glDispatchCompute(gx, gy, gz);
  st_cs_run++;
  if (nimg_ok)
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT |
                    GL_TEXTURE_UPDATE_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT |
                    GL_PIXEL_BUFFER_BARRIER_BIT); /* images -> textures, copies, fbos */
  trace_note("COMPUTE %016llx grid %ux%ux%u block %ux%ux%u buffers %d (writes %x)\n", (unsigned long long)key,
             gx, gy, gz, lx, ly, lz, p->si.ngbuf, p->si.gbuf_wmask);
  if (g_tr_on) {
    for (int i = 0; i < p->si.ngbuf && i < 16; i++)
      trace_note("  buffer %d: %llx size %x%s\n", i, (unsigned long long)sa[i], ss[i],
                 ((p->si.gbuf_wmask >> i) & 1) ? " (written)" : "");
    if (p->src && p->tr_dumped != g_tr_gen) {
      p->tr_dumped = g_tr_gen;
      char pth[200];
      snprintf(pth, sizeof pth, "%s/cs_%016llx.glsl", g_tr_dir, (unsigned long long)key);
      FILE* f = fopen(pth, "w");
      if (f) {
        fputs(p->src, f);
        fclose(f);
      }
    }
  }
  if (p->si.gbuf_wmask) {
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    for (int i = 0; i < p->si.ngbuf && i < 16; i++)
      if (((p->si.gbuf_wmask >> i) & 1) && sa[i])
        cs_stage_push(sb[i], ss[i], sa[i], wmb, wbase[i]);
    /* fresh SSBOs for the next dispatch so it doesn't wait on these */
    for (int i = 0; i < p->si.ngbuf && i < 16; i++)
      if ((p->si.gbuf_wmask >> i) & 1) {
        glDeleteBuffers(1, &sb[i]);
        sb[i] = 0;
      }
  }
  gp_compute_end();
  glUseProgram(0);
  state_dirty();
}
