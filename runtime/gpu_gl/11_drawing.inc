/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ drawing */
static u32 attr_count(u32 size) {
  switch (size) {
    case 0x01:
      return 4;
    case 0x02:
      return 3;
    case 0x03:
      return 4;
    case 0x04:
      return 2;
    case 0x05:
      return 3;
    case 0x0A:
      return 4;
    case 0x0F:
      return 2;
    case 0x12:
      return 1;
    case 0x13:
      return 3;
    case 0x18:
      return 2;
    case 0x1B:
      return 1;
    case 0x1D:
      return 1;
    case 0x30:
      return 4;
    case 0x31:
      return 3;
  }
  return 4;
}

static u32 attr_bits(u32 size) {
  switch (size) {
    case 0x01:
    case 0x02:
    case 0x04:
    case 0x12:
      return 32;
    case 0x03:
    case 0x05:
    case 0x0F:
    case 0x1B:
      return 16;
    case 0x30:
    case 0x31:
      return 0;
  }
  return 8;
}

static GLenum topo(u32 t) {
  switch (t) {
    case 0:
      return GL_POINTS;
    case 1:
      return GL_LINES;
    case 2:
      return GL_LINE_LOOP;
    case 3:
      return GL_LINE_STRIP;
    case 4:
      return GL_TRIANGLES;
    case 5:
      return GL_TRIANGLE_STRIP;
    case 6:
      return GL_TRIANGLE_FAN;
    case 10:
      return GL_LINES_ADJACENCY;
    case 11:
      return GL_LINE_STRIP_ADJACENCY;
    case 12:
      return GL_TRIANGLES_ADJACENCY;
    case 13:
      return GL_TRIANGLE_STRIP_ADJACENCY;
    case 14:
      return GL_PATCHES;
  }
  return GL_TRIANGLES;
}

void r3d_cb_bind_gl(GpuChannel* ch, int stage, u32 v) {
  u32* r = ch->r3d;
  u32 idx = (v >> 4) & 31;
  if (stage > 4 || idx >= 18)
    return;
  CbState* cs =
      &chan_cb(ch)->s; /* each channel keeps its own constant buffers, as each 3D context does on hardware */
  if (v & 1) {
    cs->cb[stage][idx] =
        ((u64)r[M3D_SET_CONSTANT_BUFFER_SELECTOR_B] << 32) | r[M3D_SET_CONSTANT_BUFFER_SELECTOR_C];
    cs->cbsize[stage][idx] = r[M3D_SET_CONSTANT_BUFFER_SELECTOR_A];
  } else {
    cs->cb[stage][idx] = 0;
    cs->cbsize[stage][idx] = 0;
  }
  if (g_cb_owner == (int)ch->id) {
    g_cb.cb[stage][idx] = cs->cb[stage][idx];
    g_cb.cbsize[stage][idx] = cs->cbsize[stage][idx];
  } else if (g_cb_owner < 0)
    cb_switch(ch);
}

/* NVN ssbo table at c0[0x110+16k]: u64 addr + u32 size, for LDG */
#ifndef GL_SHADER_STORAGE_BUFFER
#endif
static GLuint g_sbuf[3][8];
static GLuint buf_cached(GLenum target, u64 start, u64 len);
static int cs_gpu_src(u64 a, u64 n, GLuint* buf, u32* off);
static void cs_stage_push(GLuint src, u32 size, u64 addr, GLuint wmb, u32 wbase);
/* buffers a draw's shaders write (atomics, stores) go back to guest memory after the draw, same as compute
   output. tomodachi's depth pass does atomicMax per screen tile and the culling compute after it reads that,
   without it the compute only saw the reset values and objects popped in and out */
static struct {
  GLuint buf;
  u64 addr;
  u32 size, wbase;
  int slot;
} g_gw[24];
static int g_ngw;
static GLuint g_gwmb[3];
static int g_gw_full[3];
static void gbuf_writeback(void) {
  if (!g_ngw) {
    g_ngw = 0;
    return;
  }
  glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
  for (int k = 0; k < g_ngw; k++)
    cs_stage_push(g_gw[k].buf, g_gw[k].size, g_gw[k].addr, g_gw_full[g_gw[k].slot] ? 0 : g_gwmb[g_gw[k].slot],
                  g_gw[k].wbase);
  for (int k = 0; k < g_ngw; k++) { /* a fresh buffer for the next draw so it doesn't wait on this one */
    for (int s = 0; s < 3; s++)
      for (int i = 0; i < 8; i++)
        if (g_sbuf[s][i] == g_gw[k].buf) {
          glDeleteBuffers(1, &g_sbuf[s][i]);
          g_sbuf[s][i] = 0;
        }
  }
  g_ngw = 0;
}

static void bind_gbufs(int stage, Sh* s) {
  if (!s->si.ngbuf)
    return;
  int slot = stage == 0 ? 0 : stage == 4 ? 1 : 2;
  u64 cb0 = g_cb.cb[stage][0];
  static u8* tmp;
  static size_t cap;
  static u32* wm;
  static u32 wcap;
  u32 nw = 32, wbase[8] = { 0 }, wsize[8] = { 0 };
  for (int i = 0; i < s->si.ngbuf && i < 8; i++) {
    if (!g_sbuf[slot][i])
      glGenBuffers(1, &g_sbuf[slot][i]);
    u64 addr = 0;
    u32 size = 16;
    if (cb0) {
      u32 v[3];
      gmem_read(cb0 + s->si.gbuf_cbuf_off[i], v, 12);
      addr = ((u64)v[1] << 32) | v[0];
      size = v[2];
    }
    if (!size)
      size = 16;
    if (size > (16u << 20))
      size = 16u << 20;
    size = (size + 3) & ~3u;
    {
      static int nc = -1;
      if (nc < 0)
        nc = getenv("SWR_NO_SSBO_CACHE") != NULL;
      if (!nc && addr && !((s->si.gbuf_wmask >> i) & 1)) {
        GLuint id = buf_cached(GL_SHADER_STORAGE_BUFFER, addr, size);
        if (id) {
          glBindBufferBase(GL_SHADER_STORAGE_BUFFER, slot * 8 + i, id);
          continue;
        }
      }
    }
    int wr = addr && ((s->si.gbuf_wmask >> i) & 1);
    {
      GLuint gsb;
      u32 gso; /* a compute (or draw) result not read back yet: copy it on the GPU */
      if (wr && g_cs_any && cs_gpu_src(addr, size, &gsb, &gso)) {
        glBindBuffer(GL_COPY_WRITE_BUFFER, g_sbuf[slot][i]);
        glBufferData(GL_COPY_WRITE_BUFFER, size, NULL, GL_DYNAMIC_COPY);
        glBindBuffer(GL_COPY_READ_BUFFER, gsb);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, gso, 0, size);
      } else {
        if (cap < size) {
          tmp = realloc(tmp, size);
          cap = size;
        }
        if (addr)
          gmem_read(addr, tmp, size);
        else
          memset(tmp, 0, size);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, g_sbuf[slot][i]);
        glBufferData(GL_SHADER_STORAGE_BUFFER, size, tmp, GL_STREAM_DRAW);
      }
    }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, slot * 8 + i, g_sbuf[slot][i]);
    if (wr && g_ngw < 24) {
      wbase[i] = nw;
      wsize[i] = size / 4;
      nw += (size / 4 + 31) / 32;
      g_gw[g_ngw].buf = g_sbuf[slot][i];
      g_gw[g_ngw].addr = addr;
      g_gw[g_ngw].size = size;
      g_gw[g_ngw].wbase = wbase[i];
      g_gw[g_ngw].slot = slot;
      g_ngw++;
    }
  }
  if (s->si.gbuf_wmask) { /* header + bits (zeroed) for swr_wmark; with 8 buffers there's no binding left:
                             whole ranges go back */
    g_gw_full[slot] = s->si.ngbuf >= 8;
    if (!g_gw_full[slot]) {
      if (wcap < nw) {
        wm = realloc(wm, nw * 4);
        wcap = nw;
      }
      memset(wm, 0, nw * 4);
      for (int i = 0; i < 8; i++) {
        wm[i] = wbase[i];
        wm[16 + i] = wsize[i];
      } /* size 0: marks ignored */
      if (!g_gwmb[slot])
        glGenBuffers(1, &g_gwmb[slot]);
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, g_gwmb[slot]);
      glBufferData(GL_SHADER_STORAGE_BUFFER, nw * 4, wm, GL_DYNAMIC_COPY);
      glBindBufferBase(GL_SHADER_STORAGE_BUFFER, slot * 8 + s->si.ngbuf, g_gwmb[slot]);
    }
  }
}

/* persistent ring for cbufs (GL 4.4 buffer_storage): memcpy + glBindBufferRange, no 64K realloc on every
   update. fences per segment so nothing the gpu is still reading gets overwritten */
#define UR_SEGS 4
static GLuint g_ur;
static u8* g_ur_ptr;
static u32 g_ur_size, g_ur_head, g_ur_align = 256;
static u64 g_ur_abs;
static GLsync g_ur_f[UR_SEGS];
static PFNGLFENCESYNCPROC p_fs;
static PFNGLCLIENTWAITSYNCPROC p_cws;
static PFNGLDELETESYNCPROC p_ds;
static u64 st_ur_wait;
static u32 g_ub_bound[64];
static u32 g_sb_bound[64];

static int cb_ssbo_binding(int stage, Sh* s, int cb) {
  int slot = stage == 0 ? 0 : stage == 4 ? 1 : 2, rank = 0;
  for (int i = 0; i < cb; i++)
    if (s->si.cbuf_ssbo_mask & (1u << i))
      rank++;
  return 24 + slot * 4 + rank;
}

static void ur_init(void) {
  if (getenv("SWR_NO_UBO_RING"))
    return;
  PFNGLBUFFERSTORAGEPROC bs = (PFNGLBUFFERSTORAGEPROC)backend_gl_proc("glBufferStorage");
  PFNGLMAPBUFFERRANGEPROC mbr = (PFNGLMAPBUFFERRANGEPROC)backend_gl_proc("glMapBufferRange");
  p_fs = (PFNGLFENCESYNCPROC)backend_gl_proc("glFenceSync");
  p_cws = (PFNGLCLIENTWAITSYNCPROC)backend_gl_proc("glClientWaitSync");
  p_ds = (PFNGLDELETESYNCPROC)backend_gl_proc("glDeleteSync");
  if (!bs || !mbr || !p_fs || !p_cws || !p_ds)
    return;
  GLint al = 256, sal = 16;
  glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &al);
  glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &sal);
  if (sal > al)
    al = sal;
  if (al < 16)
    al = 16;
  g_ur_align = (u32)al; /* cbufs past the UBO limit get bound as storage blocks from the same ring */
  g_ur_size = 32u << 20;
  GLuint b = 0;
  glGenBuffers(1, &b);
  glBindBuffer(GL_UNIFORM_BUFFER, b);
  GLbitfield fl = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
  bs(GL_UNIFORM_BUFFER, (GLsizeiptr)g_ur_size + 65536, NULL, fl);
  u8* ptr =
      glGetError() == GL_NO_ERROR ? (u8*)mbr(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)g_ur_size + 65536, fl) : NULL;
  while (glGetError() != GL_NO_ERROR) {
  }
  if (!ptr)
    return;
  g_ur = b;
  g_ur_ptr = ptr;
}

static u32 ur_alloc(u32 sz) {
  u32 need = (sz + g_ur_align - 1) / g_ur_align * g_ur_align, seg = g_ur_size / UR_SEGS;
  u32 off = g_ur_head;
  if (off + need > g_ur_size) {
    g_ur_abs += g_ur_size - off;
    off = 0;
  }
  u32 cs = g_ur_head / seg;
  if (cs >= UR_SEGS)
    cs = UR_SEGS - 1;
  u32 es = (off + need - 1) / seg;
  if (es >= UR_SEGS)
    es = UR_SEGS - 1;
  while (cs != es) {
    if (g_ur_f[cs])
      p_ds(g_ur_f[cs]);
    g_ur_f[cs] = p_fs(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    cs = (cs + 1) % UR_SEGS;
    if (g_ur_f[cs]) {
      GLenum rr = p_cws(g_ur_f[cs], GL_SYNC_FLUSH_COMMANDS_BIT, 0);
      if (rr == GL_TIMEOUT_EXPIRED) {
        st_ur_wait++;
        p_cws(g_ur_f[cs], GL_SYNC_FLUSH_COMMANDS_BIT, 2000000000ull);
      }
      p_ds(g_ur_f[cs]);
      g_ur_f[cs] = 0;
    }
  }
  g_ur_head = off + need;
  g_ur_abs += need;
  return off;
}

typedef struct {
  u64 a, gen, abs;
  u32 sz, valid, epoch, off;
} UrC;

static UrC urc[4096];

static void upload_cbufs_ring(int stage, Sh* s) {
  int bb = (stage == 0 ? 0 : stage == 4 ? 1 : 2) * 18;
  for (int i = 0; i < 18; i++) {
    if (!(s->si.cbuf_mask & (1u << i)))
      continue;
    u64 a = g_cb.cb[stage][i];
    u32 sz = g_cb.cbsize[stage][i];
    if (sz > 65536)
      sz = 65536;
    if (!sz)
      sz = 16;
    if (s->si.cbuf_max[i] && sz > s->si.cbuf_max[i])
      sz = s->si.cbuf_max[i]; /* only the bytes the shader reads */
    /* reads past the bound size give 0 on hw. the ring had an older upload there: tomodachi's mii shaders
       read past a small bound buffer and got leftovers from other draws. indexed reads need the full 64K zero
       tail too, otherwise they sample the next upload */
    u32 tail = s->si.cbuf_max[i] > sz ? s->si.cbuf_max[i] - sz : 0;
    UrC* e = &urc[(u32)((a >> 4) ^ (a >> 16) ^ (a >> 28)) & 4095];
    u32 off;
    /* same submit/address, not GPU-written, ring hasn't wrapped: reuse */
    if (a && e->a == a && e->epoch == g_submit_epoch && e->valid == sz && e->sz >= sz + tail &&
        g_ur_abs - e->abs < g_ur_size / 2 && !gpu_mem_dirty_since(e->gen, a, sz)) {
      off = e->off;
      st_cb_skip++;
    } else {
      st_cb_bytes += sz;
      off = ur_alloc(sz + tail);
      u8* dst = g_ur_ptr + off;
      u8* src = a ? gmem_ptr(a, sz) : NULL;
      if (src)
        memcpy(dst, src, sz);
      else if (a)
        gmem_read(a, dst, sz);
      else
        memset(dst, 0, sz);
      if (tail)
        memset(dst + sz, 0, tail);
      if (a) {
        e->a = a;
        e->valid = sz;
        e->sz = sz + tail;
        e->epoch = g_submit_epoch;
        e->gen = g_gw_gen;
        e->off = off;
        e->abs = g_ur_abs;
      }
    }
    if (s->si.cbuf_ssbo_mask & (1u << i)) {
      int bind = cb_ssbo_binding(stage, s, i);
      if (g_sb_bound[bind] != off + 1) {
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER, bind, g_ur, off, 65536);
        g_sb_bound[bind] = off + 1;
      }
    } else if (g_ub_bound[bb + i] != off + 1) {
      glBindBufferRange(GL_UNIFORM_BUFFER, bb + i, g_ur, off, 65536);
      g_ub_bound[bb + i] = off + 1;
    }
  }
}

static void upload_cbufs(int stage, Sh* s) {
  if (g_ur_ptr) {
    upload_cbufs_ring(stage, s);
    return;
  }
  for (int i = 0; i < 18; i++) {
    if (!(s->si.cbuf_mask & (1u << i)))
      continue;
    u64 a = g_cb.cb[stage][i];
    u32 sz = g_cb.cbsize[stage][i];
    if (sz > 65536)
      sz = 65536;
    if (!sz)
      sz = 16;
    if (s->si.cbuf_max[i] && sz > s->si.cbuf_max[i])
      sz = s->si.cbuf_max[i]; /* only the bytes the shader reads */
    static u8* last[5][18];
    static u32 last_sz[5][18];
    if (!last[stage][i])
      last[stage][i] = calloc(1, 65536);
    { /* same submit/address, not written by the gpu: unchanged (games don't write while the gpu reads) */
      static u64 la[5][18], lg[5][18], le[5][18];
      static u32 lv[5][18];
      if (a && la[stage][i] == a && lv[stage][i] == sz && le[stage][i] == g_submit_epoch &&
          last_sz[stage][i] == sz + (s->si.cbuf_max[i] > sz ? s->si.cbuf_max[i] - sz : 0) &&
          !gpu_mem_dirty_since(lg[stage][i], a, sz)) {
        st_cb_skip++;
        if (s->si.cbuf_ssbo_mask & (1u << i))
          glBindBufferBase(GL_SHADER_STORAGE_BUFFER, cb_ssbo_binding(stage, s, i), g_ubuf[stage][i]);
        else
          glBindBufferBase(GL_UNIFORM_BUFFER,
                           (stage == 0   ? 0
                            : stage == 4 ? 1
                                         : 2) *
                                   18 +
                               i,
                           g_ubuf[stage][i]);
        continue;
      }
      la[stage][i] = a;
      lv[stage][i] = sz;
      lg[stage][i] = g_gw_gen;
      le[stage][i] = g_submit_epoch;
    }
    st_cb_bytes += sz;
    u32 tail = s->si.cbuf_max[i] > sz ? s->si.cbuf_max[i] - sz : 0; /* past the bound size reads 0 */
    u8* src = a ? gmem_ptr(a, sz) : NULL;
    u8 tmp_local[256];
    u8* tmp = NULL;
    if (!src || tail) {
      static u8 big[65536];
      tmp = sz + tail <= 256 ? tmp_local : big;
      if (src)
        memcpy(tmp, src, sz);
      else if (a)
        gmem_read(a, tmp, sz);
      else
        memset(tmp, 0, sz);
      memset(tmp + sz, 0, tail);
      src = tmp;
      sz += tail;
    }
    if (last_sz[stage][i] < sz || memcmp(last[stage][i], src, sz)) { /* exact compare */
      memcpy(last[stage][i], src, sz);
      last_sz[stage][i] = sz;
      glBindBuffer(GL_UNIFORM_BUFFER, g_ubuf[stage][i]);
      glBufferData(GL_UNIFORM_BUFFER, 65536, NULL, GL_STREAM_DRAW);
      glBufferSubData(GL_UNIFORM_BUFFER, 0, sz, src);
    }
    if (s->si.cbuf_ssbo_mask & (1u << i))
      glBindBufferBase(GL_SHADER_STORAGE_BUFFER, cb_ssbo_binding(stage, s, i), g_ubuf[stage][i]);
    else
      glBindBufferBase(GL_UNIFORM_BUFFER, (stage == 0 ? 0 : stage == 4 ? 1 : 2) * 18 + i, g_ubuf[stage][i]);
  }
}

/* multi-bind (GL 4.4): a stage's textures + samplers in two calls, none if nothing changed. other
   glBindTexture users (uploads, creation) use g_scratch_unit */
typedef void(APIENTRY* PFN_BT_)(GLuint, GLsizei, const GLuint*);
static PFN_BT_ p_bt, p_bs;
static int g_scratch_unit = -1;
static GLuint g_tb_last[3][32], g_sb_last[3][32];
static int g_tb_n[3], g_tb_ok[3];
static u64 st_tb_skip;

static void mb_init(void) {
  if (getenv("SWR_NO_MULTIBIND"))
    return;
  GLint mu = 0;
  glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &mu);
  if (mu < 65)
    return;
  p_bt = (PFN_BT_)backend_gl_proc("glBindTextures");
  p_bs = (PFN_BT_)backend_gl_proc("glBindSamplers");
  if (!p_bt || !p_bs) {
    p_bt = p_bs = NULL;
    return;
  }
  g_scratch_unit = mu - 1;
  glActiveTexture(GL_TEXTURE0 + g_scratch_unit);
}

/* sampler type mismatch (2D vs array, cube vs array): use a texture view */
static PFNGLTEXTUREVIEWPROC p_tview;
static u64 st_tex_view;

static GLuint tex_view(Tex* t, GLenum want) {
  if (!p_tview || !t)
    return 0;
  if (t->view && t->view_target == want)
    return t->view;
  GLenum a = t->target;
  u32 layers = a == GL_TEXTURE_2D ? 1 : a == GL_TEXTURE_CUBE_MAP ? 6 : t->d;
  u32 nl;
  int ok2d = a == GL_TEXTURE_2D || a == GL_TEXTURE_2D_ARRAY || a == GL_TEXTURE_CUBE_MAP ||
             a == GL_TEXTURE_CUBE_MAP_ARRAY;
  if (!ok2d)
    return 0;
  if (want == GL_TEXTURE_2D)
    nl = 1;
  else if (want == GL_TEXTURE_2D_ARRAY)
    nl = layers;
  else if (want == GL_TEXTURE_CUBE_MAP) {
    if (layers < 6)
      return 0;
    nl = 6;
  } else if (want == GL_TEXTURE_CUBE_MAP_ARRAY) {
    if (layers < 6)
      return 0;
    nl = layers / 6 * 6;
  } else
    return 0;
  if (t->f.fmt == 0 && !t->f.compressed)
    return 0;
  if (t->view) {
    glDeleteTextures(1, &t->view);
    t->view = 0;
    g_fb_sig_ok = 0;
  }
  GLuint v = 0;
  glGenTextures(1, &v);
  p_tview(v, want, t->id, t->f.ifmt, 0, t->levels, 0, nl);
  if (glGetError() != GL_NO_ERROR) {
    glDeleteTextures(1, &v);
    return 0;
  }
  t->view = v;
  t->view_target = want;
  st_tex_view++;
  t->vswz[0] = GL_RED;
  t->vswz[1] = GL_GREEN;
  t->vswz[2] = GL_BLUE;
  t->vswz[3] = GL_ALPHA;
  return v;
}

static void mb_reset(void) {
  g_tb_ok[0] = g_tb_ok[1] = g_tb_ok[2] = 0;
  if (g_scratch_unit >= 0)
    glActiveTexture(GL_TEXTURE0 + g_scratch_unit);
}

static int ifmt_signed(GLenum f) {
  return f == GL_RGBA8I || f == GL_RGBA16I || f == GL_RGBA32I || f == GL_RG8I || f == GL_RG16I ||
         f == GL_RG32I || f == GL_R8I || f == GL_R16I || f == GL_R32I;
}

/* FS key: integer textures (u/isampler) and integer RT outputs (u/ivec4) */
/* texture handle for a slot: read from the texture constant bank (tex_cb_index, 3D 0x982) at the slot's
   offset, or for bindless from the bank and offset the shader reads. split handles (tex | sampler) get
   combined the same way the shader does it. */
static u64 g_tic_base;
static u32 g_tic_lim; /* TIC pool of the draw being set up */

static int tic_in_pool(u32 h) {
  return !g_tic_lim || (h & 0xFFFFF) <= g_tic_lim;
}
static int tic_usable(u32 h) {
  if (!tic_in_pool(h))
    return 0;
  u32 w[8];
  gmem_read(g_tic_base + (h & 0xFFFFF) * 32ull, w, 32);
  return (w[1] | w[2] | w[4]) != 0;
} /* address or size set */

/* ---- relocated texture handles (Tomodachi Life, 2026 SDK)
   Every bound handle that game's shaders name reads ffffffff from the texture bank, past the TIC pool. the
   real handles sit at the same offset in another bank of the stage, or in the texture bank of another stage.
   the source gets picked from evidence:
   - only for a bound (not bindless) slot whose handle is past the pool, and only while none of the game's
   handles has resolved the normal way. in a game with working handles an invalid one is just an unused slot,
   so the search never runs there;
   - the same offset is read in the stage's other banks, then in the texture bank of the other stages, and the
     first place giving a handle inside the pool with a real header wins;
   - the choice (or "nowhere") is made once, after at most RELOC_MAX_TRIES draws, logged together with the
   stage's banks, and kept for the rest of the run. */
#define RELOC_MAX_TRIES 64
enum {
  RELOC_UNDECIDED = -2,
  RELOC_NONE = -1
}; /* any other value is stage*32+bank, stage RELOC_SAME_STAGE = "this stage" */
#define RELOC_SAME_STAGE 9
static int g_reloc = RELOC_UNDECIDED;
static int g_handles_resolve; /* a handle resolved the normal way at least once */

static void reloc_dump_banks(int stage, u32 bank, u32 off, u32 h) {
  LOG("gpu: texture handle %x (stage %d, bank %u + %#x) is past the TIC pool limit %x; constant banks of "
      "stage %d:\n",
      h, stage, bank, off, g_tic_lim, stage);
  for (int b = 0; b < 18; b++) {
    u64 c = g_cb.cb[stage][b];
    if (!c)
      continue;
    u32 w[8];
    gmem_read(c + (off & ~31u), w, sizeof w);
    LOG("   bank %2d at %llx+%#x: %08x %08x %08x %08x %08x %08x %08x %08x\n", b, (unsigned long long)c,
        off & ~31u, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
  }
}

static u32 reloc_read(int stage, int code, u32 off) {
  int s2 = code >> 5, b2 = code & 31;
  if (s2 == RELOC_SAME_STAGE)
    s2 = stage;
  u64 c = g_cb.cb[s2][b2];
  return c ? gmem_r32(c + off) : 0xFFFFFFFFu;
}

static u32 handle_relocated(int stage, u32 bank, u32 off, u32 h) {
  if (g_reloc >= 0) {
    u32 v = reloc_read(stage, g_reloc, off);
    return tic_usable(v) ? v : h;
  }
  if (g_reloc == RELOC_NONE)
    return h;
  if (g_handles_resolve) {
    g_reloc = RELOC_NONE;
    return h;
  }
  static int tries;
  if (tries++ >= RELOC_MAX_TRIES) {
    g_reloc = RELOC_NONE;
    LOG("gpu: no relocated texture handles found\n");
    return h;
  }
  if (tries == 1)
    reloc_dump_banks(stage, bank, off, h);
  for (int b = 0; b < 18; b++) {
    if ((u32)b == bank)
      continue;
    u32 v = reloc_read(stage, RELOC_SAME_STAGE * 32 + b, off);
    if (v != h && tic_usable(v)) {
      g_reloc = RELOC_SAME_STAGE * 32 + b;
      LOG("gpu: texture handles found in constant bank %d instead of %u (handle %x); using that bank from "
          "now on\n",
          b, bank, v);
      return v;
    }
  }
  for (int s2 = 0; s2 < 5; s2++) {
    if (s2 == stage)
      continue;
    u64 c = g_cb.cb[s2][bank];
    if (!c || c == g_cb.cb[stage][bank])
      continue;
    u32 v = gmem_r32(c + off);
    if (v != h && tic_usable(v)) {
      g_reloc = s2 * 32 + (int)bank;
      LOG("gpu: texture handles found in bank %u of stage %d instead of stage %d (handle %x); using it from "
          "now on\n",
          bank, s2, stage, v);
      return v;
    }
  }
  return h;
}

static u32 sh_tex_handle(int stage, u32 tcb, const ShTex* st) {
  u32 bank = (st->bindless ? st->bl_cbuf : tcb) & 31;
  if (bank >= 18)
    return 0; /* 18 banks per stage */
  u64 cba = g_cb.cb[stage][bank];
  u32 h = cba ? gmem_r32(cba + st->cbuf_off * 4) : 0;
  if (st->bindless && st->bl2) {
    u32 b2 = st->bl2_cbuf & 31;
    u64 c2 = b2 < 18 ? g_cb.cb[stage][b2] : 0;
    if (c2)
      h |= gmem_r32(c2 + st->bl2_off * 4);
  }
  if (!st->bindless && g_tic_base && g_tic_lim && !tic_in_pool(h) && g_reloc != RELOC_NONE)
    h = handle_relocated(stage, bank, st->cbuf_off * 4, h);
  return h;
}

static u64 g_fsk_tex_ns;
static Sh* fs_get_keyed(GpuChannel* ch, u64 addr) {
  u32* r = ch->r3d;
  u32 ctl = r[M3D_SET_CT_SELECT];
  u32 count = ctl & 15;
  if (count > 8)
    count = 8;
  u32 rm = 0, rs = 0;
  for (u32 i = 0; i < count; i++) {
    u32 idx = (ctl >> (4 + i * 3)) & 7;
    u32* rt = &r[M3D_SET_COLOR_TARGET_A(idx)];
    if (!rt[4])
      continue;
    GlFmt f = rt_format(rt[4]);
    if (f.is_int) {
      rm |= 1u << i;
      if (ifmt_signed(f.ifmt))
        rs |= 1u << i;
    }
  }
  g_fs_rtk = 0;
  g_fs_rtm = 0;
  g_fs_rts = 0;
  Sh* s0 = shader_get(addr, ST_FS, 0, 0);
  if (!s0)
    return s0;
  u32 tm = 0, ts = 0;
  int nt = s0->si.ntex;
  if (nt > 32)
    nt = 32;
  if (nt) {
    u32 tcb = r[M3D_SET_BINDLESS_TEXTURE];
    u64 tic_base = ((u64)r[M3D_SET_TEX_HEADER_POOL_A] << 32) | r[M3D_SET_TEX_HEADER_POOL_B];
    u64 cba = g_cb.cb[4][tcb & 31];
    g_tic_base = tic_base;
    g_tic_lim = r[M3D_SET_TEX_HEADER_POOL_C];
    for (int i = 0; i < nt; i++) {
      ShTex* st = &s0->si.tex[i];
      if (st->shadow)
        continue;
      u32 handle = sh_tex_handle(4, tcb, st);
      (void)cba;
      u32 tic[8];
      gmem_read(tic_base + (handle & 0xFFFFF) * 32ull, tic, 32);
      u32 ty = (tic[0] >> 7) & 7;
      u64 tt0 = plat_ns();
      Tex* t = tex_from_tic(tic);
      g_fsk_tex_ns += plat_ns() - tt0; /* texture loads: counted as textures, not shaders */
      if (t ? t->f.is_int : (ty == 3 || ty == 4)) {
        tm |= 1u << i;
        if ((t && ifmt_signed(t->f.ifmt)) || (!t && ty == 3))
          ts |= 1u << i;
      }
    }
  }
  rm &= s0->si.sph[18] ? 0xFF : 0;
  if (!tm && !rm)
    return s0;
  g_fs_rtm = rm;
  g_fs_rts = rs;
  g_fs_rtk = rm * 0x27D4EB2Fu ^ rs * 0x165667B1u ^ 0x5A5A0000u;
  Sh* s = shader_get(addr, ST_FS, tm, ts);
  g_fs_rtk = 0;
  g_fs_rtm = 0;
  g_fs_rts = 0;
  return s;
}

/* transparent 0,0,0,0 for bad TICs, an empty GL unit gives opaque black */
static GLuint null_tex(GLenum tg) {
  static GLuint n2, na, nc, nca;
  static const u8 z[4 * 6] = { 0 };
  GLuint* p = tg == GL_TEXTURE_2D               ? &n2
              : tg == GL_TEXTURE_2D_ARRAY       ? &na
              : tg == GL_TEXTURE_CUBE_MAP       ? &nc
              : tg == GL_TEXTURE_CUBE_MAP_ARRAY ? &nca
                                                : NULL;
  if (!p)
    return 0;
  if (*p)
    return *p;
  glGenTextures(1, p);
  glBindTexture(tg, *p);
  if (tg == GL_TEXTURE_2D) {
    glTexStorage2D(tg, 1, GL_RGBA8, 1, 1);
    glTexSubImage2D(tg, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, z);
  } else if (tg == GL_TEXTURE_CUBE_MAP) {
    glTexStorage2D(tg, 1, GL_RGBA8, 1, 1);
    for (int f = 0; f < 6; f++)
      glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, z);
  } else {
    int d = tg == GL_TEXTURE_CUBE_MAP_ARRAY ? 6 : 1;
    glTexStorage3D(tg, 1, GL_RGBA8, 1, 1, d);
    glTexSubImage3D(tg, 0, 0, 0, 0, 1, 1, d, GL_RGBA, GL_UNSIGNED_BYTE, z);
  }
  mb_reset();
  return *p;
}

static GLenum img_fmt(GLenum f);
/* an image (SUST) TIC can point at one mip of a chain: res_min_mip_level, TIC word 7 bits 0..3. sonic
   frontiers builds its depth pyramid (2D) and its light probe cubemaps (6 mips per dispatch, bound as 2D
   arrays) that way. writing every mip into mip 0 left the probe mips black, and the deferred pass reads rough
   surfaces from them */
static GLint img_level(const u32* tic, const Tex* t) {
  u32 l = tic[7] & 0xF;
  if (!l || !t || l >= t->levels)
    return 0;
  return (GLint)l;
}

/* images a fragment shader writes with SUST: bound like compute does, from the stage's texture cbuf */
static int bind_images(GpuChannel* ch, Sh* s) {
  if (!s || !s->si.nimg)
    return 0;
  u32* r = ch->r3d;
  u32 tcb = r[M3D_SET_BINDLESS_TEXTURE];
  u64 tic_base = ((u64)r[M3D_SET_TEX_HEADER_POOL_A] << 32) | r[M3D_SET_TEX_HEADER_POOL_B];
  int any = 0;
  for (int i = 0; i < s->si.nimg && i < 8; i++) {
    u32 bank = (s->si.img[i].bindless ? s->si.img[i].bl_cbuf : tcb) & 31;
    u64 cba = bank < 18 ? g_cb.cb[4][bank] : 0;
    u32 h = cba ? gmem_r32(cba + s->si.img[i].cbuf_off * 4) : 0;
    u32 tic[8];
    gmem_read(tic_base + (h & 0xFFFFF) * 32ull, tic, 32);
    Tex* t = tex_from_tic(tic);
    GLenum f = t ? img_fmt(t->f.ifmt) : 0;
    if (t && f) {
      int ty = s->si.img[i].type;
      glBindImageTexture(i, t->id, img_level(tic, t), (ty == 2 || ty == 4 || ty == 5) ? GL_TRUE : GL_FALSE, 0,
                         GL_WRITE_ONLY, f);
      t->gpu_written = 1;
      t->wgen++;
      any = 1;
      static int said;
      if (said < 4) {
        said++;
        LOG("gpu: fragment shader writes image %ux%u at %llx (format %x)\n", t->w, t->h,
            (unsigned long long)t->gva, f);
      }
    } else
      glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
  }
  return any;
}

static void bind_textures(GpuChannel* ch, int stage, Sh* s) {
  u32* r = ch->r3d;
  u32 tcb = r[M3D_SET_BINDLESS_TEXTURE];
  u64 tic_base = ((u64)r[M3D_SET_TEX_HEADER_POOL_A] << 32) | r[M3D_SET_TEX_HEADER_POOL_B],
      tsc_base = ((u64)r[M3D_SET_TEX_SAMPLER_POOL_A] << 32) | r[M3D_SET_TEX_SAMPLER_POOL_B];
  g_tic_base = tic_base;
  g_tic_lim = r[M3D_SET_TEX_HEADER_POOL_C];
  int mb = p_bt != NULL, slot = (stage == 0 ? 0 : stage == 4 ? 1 : 2), nt = s->si.ntex;
  if (nt > 32)
    nt = 32;
  GLuint tids[32], sids[32];
  for (int i = 0; i < nt; i++) {
    ShTex* st = &s->si.tex[i];
    u32 handle = sh_tex_handle(stage, tcb, st);
    u32 tic_id = handle & 0xFFFFF, tsc_id = (handle >> 20) & 0xFFF;
    u32 tic[8], tsc[8];
    gmem_read(tic_base + tic_id * 32ull, tic, 32);
    gmem_read(tsc_base + tsc_id * 32ull, tsc, 32);
    Tex* t = tex_from_tic(tic);
    /* SMO's bloom reads one mip of a chain it renders level by level, with the sampler clamped to that level
       (min LOD = max LOD = L). that level's own render target gets bound instead of going through the chain,
       on some drivers the level copies come back as garbage (blue screen) */
    if (t && t->is_rt && t->target == GL_TEXTURE_2D && t->levels > 1 && st->type <= 1 && !st->array) {
      u32 mn = tsc[2] & 0xFFF, mx = (tsc[2] >> 12) & 0xFFF;
      if (mn == mx && mn && !(mn & 0xFF) && (mn >> 8) < t->levels) {
        u32 L = mn >> 8, lw = t->w >> L, lh = t->h >> L;
        u64 off = 0;
        for (u32 l = 0; l < L; l++)
          off += bl_level_size(t->w, t->h, 1, &t->f, t->bh, 0, l, NULL);
        Tex* lv = tex_find_rt(t->gva + off);
        if (!lw)
          lw = 1;
        if (!lh)
          lh = 1;
        /* the level RTs can be wider than the level: SMO renders the 200x114 level into a 208x114 RT (rounded
           to a GOB row), 50x28 into 64x28 and so on, with the viewport at the real size, so only that corner
           gets read. the level copies are the other way and they come out as garbage on some GPUs: blue on
           some, NaN on others, and then the tonemap turns the whole screen black */
        if (lv && lv != t && lv->target == GL_TEXTURE_2D && lv->f.ifmt == t->f.ifmt && rt_w_fits(lv, lw) &&
            lv->h == lh) {
          lv->last_used = g_frame;
          t = lv->w == lw ? lv : rt_crop(lv, lw, lh);
          tsc[2] &= ~0xFFFFFFu;
          static int said;
          if (!said) {
            said = 1;
            LOG("gpu: mip %u of %ux%u read from its own render target (sampler pinned to that level)\n", L,
                lv->w, lv->h);
          }
        }
      }
    }
    int unit = (stage == 0 ? 0 : stage == 4 ? 1 : 2) * 32 + i;
    if (!mb)
      glActiveTexture(GL_TEXTURE0 + unit);
    /* the shader's sampler type wins */
    GLenum want = st->type == 2   ? GL_TEXTURE_3D
                  : st->type == 3 ? (st->array ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_CUBE_MAP)
                  : st->array     ? GL_TEXTURE_2D_ARRAY
                                  : GL_TEXTURE_2D;
    tids[i] = 0;
    GLuint zc_id = (st->shadow && t && want == GL_TEXTURE_2D && !t->f.depth) ? shadow_depth_copy(t) : 0;
    if (zc_id) {
      if (mb)
        tids[i] = zc_id;
      else
        glBindTexture(want, zc_id);
      st_tex_ok++;
      g_handles_resolve = 1;
    } else if (t && t->target == want && !(want == GL_TEXTURE_3D && t->zero3d && !t->is_rt)) {
      if (mb)
        tids[i] = t->id;
      else
        glBindTexture(want, t->id);
      if (t->is_rt)
        st_tex_rt++;
      else
        st_tex_ok++;
      g_handles_resolve = 1;
      if (want == GL_TEXTURE_3D) {
        static u64 seen3[16];
        static int n3;
        int k = 0;
        for (; k < n3; k++)
          if (seen3[k] == t->gva)
            break;
        if (k == n3 && n3 < 16) {
          seen3[n3++] = t->gva;
          LOG("gpu: 3D texture %ux%ux%u at %llx %s\n", t->w, t->h, t->d, (unsigned long long)t->gva,
              t->is_rt ? "rendered by the GPU (3D render target)" : "read from memory (has data)");
        }
      }
    } else if (want == GL_TEXTURE_3D) { /* 3D LUT with no data (whatever writes it isn't emulated yet): use a
                                           neutral table instead of black */
      /* identity table at the LUT's size. an sRGB->linear curve is the right thing in theory for float LUTs,
         but next to real hw it was way too dark and identity is close. SWR_LUT_LINEAR=1 for the curve */
      int lin_out = 0;
      static int force_lin = -1;
      if (force_lin < 0)
        force_lin = getenv("SWR_LUT_LINEAR") != NULL;
      if (force_lin && t &&
          (t->f.ifmt == GL_R11F_G11F_B10F || t->f.ifmt == GL_RGBA16F || t->f.ifmt == GL_RGBA32F))
        lin_out = 1;
      /* has to match the LUT's real size: the shader samples texel centers (c*(N-1)+0.5)/N, so a 32^3 read as
         8^3 lifts black to ~6% gray */
      int NN = t && t->w >= 2 && t->w <= 64 && t->w == t->h && t->d == t->w ? (int)t->w : 32;
      static GLuint lut_tex[65][2];
      GLuint* lt = &lut_tex[NN][lin_out];
      if (!*lt) {
        const int N = NN;
        float* px = malloc((size_t)N * N * N * 4 * 4);
        for (int z = 0; z < N; z++)
          for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) {
              float* q = px + ((size_t)(z * N + y) * N + x) * 4;
              int c3[3] = { x, y, z };
              for (int k = 0; k < 3; k++) {
                float v = (float)c3[k] / (float)(N - 1);
                if (lin_out)
                  v = v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
                q[k] = v;
              }
              q[3] = 1.f;
            }
        glGenTextures(1, lt);
        glBindTexture(GL_TEXTURE_3D, *lt);
        glTexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA16F, N, N, N);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, N, N, N, GL_RGBA, GL_FLOAT, px);
        free(px);
      }
      if (mb)
        tids[i] = *lt;
      else
        glBindTexture(GL_TEXTURE_3D, *lt);
      st_tex_mismatch++;
      {
        static u64 seenz[8];
        static int nz;
        int k = 0;
        u64 g = t ? t->gva : 0;
        for (; k < nz; k++)
          if (seenz[k] == g)
            break;
        if (k == nz && nz < 8) {
          seenz[nz++] = g;
          LOG("gpu: 3D texture (color LUT) %ux%ux%u at %llx (fmt %x) has no data: using a %s LUT "
              "(SWR_LUT_LINEAR=1: sRGB->linear)\n",
              t ? t->w : 0, t ? t->h : 0, t ? t->d : 0, (unsigned long long)g, t ? t->fkey : 0,
              lin_out ? "neutral sRGB->linear" : "identity");
        }
      }
    } else if (t && tex_view(t, want)) {
      GLuint v = t->view;
      if (mb)
        tids[i] = v;
      else
        glBindTexture(want, v);
    } else if (!t && null_tex(want)) {
      GLuint z = null_tex(want);
      if (mb)
        tids[i] = z;
      else
        glBindTexture(want, z);
      st_tex_null++;
      /* why a texture resolves to nothing: the handle (and where it came from), the TIC pool and if it's
         mapped. once per shader slot, only the first few */
      {
        static u64 seenn[12];
        static int nn;
        u64 sk = s->hash * 31 + (u64)i;
        int k = 0;
        for (; k < nn; k++)
          if (seenn[k] == sk)
            break;
        if (k == nn && nn < 12) {
          seenn[nn++] = sk;
          u32 bank = (st->bindless ? st->bl_cbuf : tcb) & 31;
          u64 cba = bank < 18 ? g_cb.cb[stage][bank] : 0;
          LOG("gpu: texture slot %d of shader %016llx (stage %d) has no texture: handle %x from cbuf "
              "%u+%#x%s (cbuf at %llx, %s), TIC pool %llx (cpu %llx, limit %x) entry %x: %08x %08x %08x %08x "
              "%08x %08x %08x %08x\n",
              i, (unsigned long long)s->hash, stage, handle, bank, st->cbuf_off * 4,
              st->bindless ? (st->bl2 ? " bindless, split" : " bindless") : "", (unsigned long long)cba,
              cba ? (gmmu_translate(cba) ? "mapped" : "NOT mapped") : "not bound",
              (unsigned long long)tic_base, (unsigned long long)(tic_base ? gmmu_translate(tic_base) : 0),
              r[M3D_SET_TEX_HEADER_POOL_C], tic_id, tic[0], tic[1], tic[2], tic[3], tic[4], tic[5], tic[6],
              tic[7]);
          if (nn == 1 && tic_base) { /* what the pool holds: the first valid looking entries */
            int nz = 0, shown = 0;
            for (u32 e = 0; e < 4096; e++) {
              u32 w8[8];
              gmem_read(tic_base + e * 32ull, w8, 32);
              if (!(w8[1] | w8[2] | w8[4]))
                continue;
              nz++;
              if (shown < 4) {
                shown++;
                LOG("      TIC %x: %08x %08x %08x %08x %08x %08x %08x %08x\n", e, w8[0], w8[1], w8[2], w8[3],
                    w8[4], w8[5], w8[6], w8[7]);
              }
            }
            LOG("      %d of the first 4096 TIC entries are non-zero\n", nz);
          }
        }
      }
    } else {
      if (!mb)
        glBindTexture(want, 0);
      if (!t)
        st_tex_null++;
      else {
        st_tex_mismatch++;
        static int said;
        if (said < 6) {
          said++;
          LOG("gpu: texture %ux%ux%u TIC type %u does not match the shader sampler (wants %x, has %x)\n",
              t->w, t->h, t->d, (tic[4] >> 23) & 0xF, want, t->target);
        }
      }
    }
    /* sRGB storage read through a non-sRGB TIC returns raw values on hw */
    /* sRGB storage read through a non-sRGB TIC gives raw values on hw. in GL the sampler's SRGB_DECODE wins
       over the texture's, so it's a sampler flag (tsc[7] bit 31) */
    int srgb_raw = t && t->f.ifmt == GL_SRGB8_ALPHA8 && !((tic[4] >> 22) & 1);
    /* compare mode comes from the shader's sampler type, a non-shadow sampler with compare on reads 0 in GL
     */
    if (st->shadow) {
      if (!((tsc[0] >> 9) & 1)) {
        tsc[0] |= 1u << 9;
        tsc[0] = (tsc[0] & ~(7u << 10)) | (3u << 10);
      }
    } else
      tsc[0] &= ~(1u << 9);
    if (t && t->f.is_int)
      tsc[1] = (tsc[1] & ~0xF3u) | 0x51u; /* int textures must be NEAREST, LINEAR makes them incomplete */
    if (srgb_raw)
      tsc[7] |= 0x80000000u;
    if (mb)
      sids[i] = sampler_get(tsc);
    else
      glBindSampler(unit, sampler_get(tsc));
    /* TIC swizzle */
    if (!zc_id && t && (t->target == want || (t->view && t->view_target == want))) {
      static const GLint sw[8] = { GL_ZERO, GL_ZERO, GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA, GL_ONE, GL_ONE };
      GLint m[4] = { sw[(tic[0] >> 19) & 7], sw[(tic[0] >> 22) & 7], sw[(tic[0] >> 25) & 7],
                     sw[(tic[0] >> 28) & 7] };
      if ((t->fkey & 0x7F) == 0x73)
        m[3] = GL_ONE; /* RGBX's padding component is opaque */
      /* RTs: only swizzles with constant 0/1 get applied (like an R8 HUD mask read as 1,1,1,R). pure reorders
         are left alone since the RT format already has the host order */
      /* RTs: the TIC swizzle is in memory component order but the GL texture is in logical order, so only RTs
         stored BGRA (A8R8G8B8 / X8R8G8B8) need R/B swapped. SMO reads its light buffer as GBAR and R8 masks
         as RRRR */
      if (t->is_rt) {
        u32 rf = t->fkey & 0xFF;
        int bgra = rf == 0xCF || rf == 0xD0 || rf == 0xE6 || rf == 0xE7;
        if (bgra)
          for (int k = 0; k < 4; k++) {
            if (m[k] == GL_RED)
              m[k] = GL_BLUE;
            else if (m[k] == GL_BLUE)
              m[k] = GL_RED;
          }
      } else if (t->is_rt) {
        int hc = 0;
        for (int k = 0; k < 4; k++)
          if (m[k] == GL_ZERO || m[k] == GL_ONE)
            hc = 1;
        if (!hc) {
          m[0] = GL_RED;
          m[1] = GL_GREEN;
          m[2] = GL_BLUE;
          m[3] = GL_ALPHA;
        }
      }
      if (t->f.depth) {
        m[0] = GL_RED;
        m[1] = GL_RED;
        m[2] = GL_RED;
        m[3] = GL_RED;
      }
      int isv = t->target != want;
      GLint* cur = isv ? t->vswz : t->swz;
      GLuint tid = isv ? t->view : t->id;
      if (memcmp(cur, m, sizeof m)) {
        memcpy(cur, m, sizeof m);
        if (mb)
          glBindTexture(want, tid); /* use the scratch unit */
        else
          glBindTexture(want, tid);
        glTexParameteriv(want, GL_TEXTURE_SWIZZLE_RGBA, m);
      }
    }
  }
  if (mb && nt > 0) {
    int base = slot * 32;
    if (g_tb_ok[slot] && g_tb_n[slot] == nt && !memcmp(g_tb_last[slot], tids, (size_t)nt * 4) &&
        !memcmp(g_sb_last[slot], sids, (size_t)nt * 4)) {
      st_tb_skip++;
      return;
    }
    if (!g_tb_ok[slot] || g_tb_n[slot] != nt || memcmp(g_tb_last[slot], tids, (size_t)nt * 4))
      p_bt(base, nt, tids);
    if (!g_tb_ok[slot] || g_tb_n[slot] != nt || memcmp(g_sb_last[slot], sids, (size_t)nt * 4))
      p_bs(base, nt, sids);
    memcpy(g_tb_last[slot], tids, (size_t)nt * 4);
    memcpy(g_sb_last[slot], sids, (size_t)nt * 4);
    g_tb_n[slot] = nt;
    g_tb_ok[slot] = 1;
  }
}

static u8* g_stage_buf;
static size_t g_stage_cap;
/* buffer cache keyed by guest range, validated once per submit */
typedef struct VbC {
  u64 start, len, hash, cpu;
  u32 epoch, used;
  GLuint id;
  struct VbC* next;
  u32 stable, chk_epoch;
  int dirty;
  u32 csseen;
  u64 shash;
  u32 schk;
} VbC;

/* 64K blocks (by gpu va, hashed) that got compute output, with a generation. a cached buffer on one of them
   gets read again, so the whole cache doesn't get walked on every compute result */
static u32 g_csblk[65536], g_csgen;

static int cs_blk_dirty(u64 a, u64 n, u32 seen) {
  if (g_csgen == seen)
    return 0;
  for (u64 b = a >> 16, e = (a + n - 1) >> 16; b <= e; b++)
    if (g_csblk[b & 0xFFFF] > seen)
      return 1;
  return 0;
}

static VbC* vbc[2048];
static u64 g_vbc_bytes, g_vbc_n; /* what the buffer cache holds (driver memory) */
/* write-watch generation per 64K block; untouched ranges skip the reread/hash */
static u32* g_cgen;
static int g_ww = -1;
static u64 st_ww_skip;
static int g_va_inval;
static void ww_touch(u64 cpu);

static void ww_mark(u64 off) {
  if (off < AS_SIZE)
    g_cgen[off >> 16] = g_submit_epoch;
}

static void ww_poll(void) {
  if (!g_ww)
    return;
  if (g_ww < 0) {
    g_ww = g_ww_ok ? 1 : 0;
    if (g_ww) {
      g_cgen = calloc((size_t)(AS_SIZE >> 16), 4);
      if (!g_cgen)
        g_ww = 0;
      else
        g_ww_touch = ww_touch;
    }
    if (!g_ww)
      return;
    LOG("gpu: write tracking active (unchanged buffers are not re-read)\n");
  }
  if (plat_ww_collect(g_mem, AS_SIZE, ww_mark)) {
    g_ww = 0;
    LOG("gpu: write watch not available\n");
  }
}

static void ww_touch(u64 cpu) {
  if (g_cgen && cpu < AS_SIZE)
    g_cgen[cpu >> 16] = g_submit_epoch + 1;
}

static int ww_dirty(u64 ga, u64 len, u32 since) {
  for (u64 c = ga >> 16, e = (ga + len - 1) >> 16; c <= e; c++)
    if (g_cgen[c] > since)
      return 1;
  return 0;
}

void cs_mem_need(u64 a, u64 n);

/* cheap check for big ranges: first/last 64 bytes + 62 spread out 32 byte blocks (~2K read). good for
   catching a new level loaded over old data, not small edits, the full check handles those */
static u64 sample_hash(u64 gva, u64 len) {
  u8 tmp[2048 + 128];
  u32 n = 0;
  if (len <= sizeof tmp) {
    gmem_read(gva, tmp, len);
    return fast_hash(tmp, len, 7);
  }
  gmem_read(gva, tmp, 64);
  n = 64;
  gmem_read(gva + len - 64, tmp + n, 64);
  n += 64;
  u64 step = (len - 32) / 62;
  for (int i = 0; i < 62; i++) {
    gmem_read(gva + (u64)i * step, tmp + n, 32);
    n += 32;
  }
  return fast_hash(tmp, n, 7);
}

static int g_nosample = -1;
/* range fully inside a compute result that didn't land in guest memory yet: copy gpu to gpu instead of
   waiting, reading back and uploading again (SMO particles hit this every frame) */
static int cs_gpu_src(u64 a, u64 n, GLuint* buf, u32* off);
static u64 st_cs_gpucopy, st_cs_sync, st_cs_sync_ns;

static GLuint buf_cached(GLenum target, u64 start, u64 len) {
  if (g_cs_any) {
    GLuint sb;
    u32 so;
    if (cs_gpu_src(start, len, &sb, &so)) {
      u32 k = (u32)((start >> 6) ^ (start >> 20) ^ len) & 2047;
      VbC* e = vbc[k];
      for (; e; e = e->next)
        if (e->start == start && e->len == len)
          break;
      if (!e) {
        e = calloc(1, sizeof *e);
        e->start = start;
        e->len = len;
        glGenBuffers(1, &e->id);
        e->next = vbc[k];
        vbc[k] = e;
        g_vbc_bytes += len;
        g_vbc_n++;
      } else if (e->epoch != g_submit_epoch)
        e->used++;
      glBindBuffer(GL_COPY_WRITE_BUFFER, e->id);
      glBufferData(GL_COPY_WRITE_BUFFER, (GLsizeiptr)len, NULL, GL_STATIC_DRAW);
      glBindBuffer(GL_COPY_READ_BUFFER, sb);
      glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, so, 0, (GLsizeiptr)len);
      /* the cpu side copy lands later (cs_apply marks the block) and the reread finds the same data */
      e->hash = ~0ull;
      e->stable = 0;
      e->epoch = g_submit_epoch;
      e->chk_epoch = g_submit_epoch;
      e->csseen = g_csgen;
      e->cpu = 0;
      st_cs_gpucopy++;
      {
        static int said;
        if (!said) {
          said = 1;
          LOG("gpu: compute results reused on the GPU (no wait for the readback)\n");
        }
      }
      glBindBuffer(target, e->id);
      return e->id;
    }
    cs_mem_need(start, len);
  }
  u32 k = (u32)((start >> 6) ^ (start >> 20) ^ len) & 2047;
  VbC* e = vbc[k];
  for (; e; e = e->next)
    if (e->start == start && e->len == len)
      break;
  if (e && e->csseen != g_csgen) {
    if (cs_blk_dirty(start, len, e->csseen)) {
      e->epoch = 0;
      e->chk_epoch = g_submit_epoch - 100000u;
      e->stable = 0;
    }
    e->csseen = g_csgen;
  } /* written by a compute, reread */
  if (e && e->epoch != g_submit_epoch && e->used < 0xFFFFFFFFu)
    e->used++; /* submits it was used in: 1 = a one-off range */
  if (e && e->epoch == g_submit_epoch) {
    glBindBuffer(target, e->id);
    return e->id;
  }
  /* nobody touched it since last time (still checked again every 240 submits) */
  if (e && g_ww > 0 && e->cpu && g_submit_epoch - e->chk_epoch < 240 && gmmu_translate(start) == e->cpu &&
      !ww_dirty(e->cpu, len, e->chk_epoch)) {
    e->epoch = g_submit_epoch;
    st_ww_skip++;
    glBindBuffer(target, e->id);
    return e->id;
  }
  /* big buffers that never changed (static geometry): check every 8 submits */
  if (e && g_ww <= 0 && e->stable >= 16 && len >= (64u << 10) && g_submit_epoch - e->chk_epoch < 8) {
    e->epoch = g_submit_epoch;
    glBindBuffer(target, e->id);
    return e->id;
  }
  if (e && g_ww <= 0 && e->stable >= 32 && len < (64u << 10) && g_submit_epoch - e->chk_epoch < 4) {
    e->epoch = g_submit_epoch;
    glBindBuffer(target, e->id);
    return e->id;
  }
  /* buffers stable for a long time: full check every 64/240 submits, sampled every 4 in between. there's no
     write tracking on proton/linux and without this the deck hashed ~9 MB of vertices a frame */
  if (g_nosample < 0)
    g_nosample = getenv("SWR_NO_SAMPLE_CHECK") != NULL;
  if (e && g_ww <= 0 && !g_nosample && e->stable >= 64 && len >= 4096 &&
      g_submit_epoch - e->chk_epoch < (e->stable >= 256 ? 240u : 64u)) {
    if (g_submit_epoch - e->schk < 4) {
      e->epoch = g_submit_epoch;
      glBindBuffer(target, e->id);
      return e->id;
    }
    u64 sh = sample_hash(start, len);
    e->schk = g_submit_epoch;
    st_vb_hashed += 2048;
    if (sh == e->shash) {
      e->epoch = g_submit_epoch;
      glBindBuffer(target, e->id);
      return e->id;
    }
  }
  u8* src = gmem_ptr(start, len);
  u64 cpu = src ? (u64)(src - g_mem) : 0;
  if (!src) {
    if (g_stage_cap < len) {
      u8* nb = realloc(g_stage_buf, len);
      if (!nb)
        return 0;
      g_stage_buf = nb;
      g_stage_cap = len;
    }
    gmem_read(start, g_stage_buf, len);
    src = g_stage_buf;
  }
  u64 h = fast_hash(src, len, 0);
  st_vb_hashed += len;
  if (!e) {
    e = calloc(1, sizeof *e);
    e->start = start;
    e->len = len;
    e->csseen = g_csgen;
    e->used = 1;
    glGenBuffers(1, &e->id);
    e->next = vbc[k];
    vbc[k] = e;
    e->hash = h ^ 1;
    g_vbc_bytes += len;
    g_vbc_n++;
  }
  glBindBuffer(target, e->id);
  if (e->hash != h) {
    e->hash = h;
    glBufferData(target, (GLsizeiptr)len, src, GL_STATIC_DRAW);
    st_vb_up += len;
    e->stable = 0;
  } else if (e->stable < 100000)
    e->stable++;
  if (e->stable >= 63 && len >= 4096) {
    e->shash = sample_hash(start, len);
    e->schk = g_submit_epoch;
  }
  e->cpu = cpu;
  e->epoch = g_submit_epoch;
  e->chk_epoch = g_submit_epoch;
  return e->id;
}
