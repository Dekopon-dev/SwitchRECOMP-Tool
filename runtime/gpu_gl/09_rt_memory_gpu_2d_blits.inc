/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ RT <-> memory, GPU 2D blits */
static GLuint g_rfbo, g_dfbo;

static int rt_plain(Tex* t) {
  return t && !t->f.depth && !t->f.is_int && t->f.fmt == GL_RGBA && t->f.type == GL_UNSIGNED_BYTE &&
         t->f.bpp == 4;
}

static void trace_note(const char* fmt, ...);
/* write RT contents back to guest memory for cpu side DMA/2D */
static void state_dirty(void);

/* res scale != 1: GPU copy between the scaled RT and native size */
static GLuint rt_unscaled_copy(Tex* t, int to_real) {
  GLuint tmp = 0;
  glGenTextures(1, &tmp);
  glBindTexture(GL_TEXTURE_2D, tmp);
  glTexStorage2D(GL_TEXTURE_2D, 1, t->f.ifmt, t->w, t->h);
  if (to_real) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->id, 0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_dfbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tmp, 0);
    {
      GLenum b = GL_COLOR_ATTACHMENT0;
      glDrawBuffers(1, &b);
    }
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glColorMaski(0, 1, 1, 1, 1);
    state_dirty();
    glBlitFramebuffer(0, 0, (GLint)TW(t), (GLint)TH(t), 0, 0, (GLint)t->w, (GLint)t->h, GL_COLOR_BUFFER_BIT,
                      GL_LINEAR);
  }
  return tmp;
}

static void rt_scaled_put(Tex* t, GLuint tmp) {
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tmp, 0);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_dfbo);
  glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->id, 0);
  {
    GLenum b = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &b);
  }
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glColorMaski(0, 1, 1, 1, 1);
  state_dirty();
  glBlitFramebuffer(0, 0, (GLint)t->w, (GLint)t->h, 0, 0, (GLint)TW(t), (GLint)TH(t), GL_COLOR_BUFFER_BIT,
                    GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
}

/* any uncompressed color RT (R16F heightmaps, RG16F flow maps...), games render these once and DMA them into
   the final texture */
static int rt_flushable(Tex* t) {
  return t && !t->f.depth && !t->f.compressed && t->f.bpp > 0 && t->f.bpp <= 16 &&
         t->target == GL_TEXTURE_2D && !t->vol;
}

/* games that read a render target back every frame (auto exposure, mario tennis aces' 16x1 target) would make
   the GPU thread wait for the graphics card every single time, cpu and gpu taking turns. once the same target
   gets read 3 frames in a row it gets read into a buffer and the game gets the newest copy that's already
   done (1 or 2 frames old). one-off copies (a heightmap rendered once and copied) still wait and stay exact.
   SWR_SYNC_READBACK=1 turns it off */
#define RBN 3
typedef struct {
  u64 gva;
  u32 w, h, bp, fkey, streak, last_fr;
  GLuint pbo[RBN];
  const u8* map[RBN];
  GLsync fs[RBN];
  int cur;
} RBack;
static RBack g_rb[16];
static int g_rb_off = -1;
static PFNGLBUFFERSTORAGEPROC p_rb_bs;
static PFNGLMAPBUFFERRANGEPROC p_rb_map;
static PFNGLFENCESYNCPROC p_rb_fs;
static PFNGLCLIENTWAITSYNCPROC p_rb_cws;
static PFNGLDELETESYNCPROC p_rb_ds;

static void rb_free(RBack* rb) {
  for (int i = 0; i < RBN; i++)
    if (rb->fs[i]) {
      p_rb_ds(rb->fs[i]);
      rb->fs[i] = 0;
    }
  if (rb->pbo[0]) {
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glDeleteBuffers(RBN, rb->pbo);
  }
  memset(rb, 0, sizeof *rb);
}

static void rb_store(Tex* t, u64 gva, const u8* px) {
  u32 w = t->w, h = t->h, bp = t->f.bpp;
  u64 sz = t->bl ? bl_level_size(w, h, 1, &t->f, t->bh, 0, 0, NULL) : (u64)w * h * bp;
  u8* dst = gmem_ptr(gva, sz);
  if (dst) {
    if (t->bl)
      swizzle(dst, px, w * bp, w * bp, h, t->bh);
    else
      memcpy(dst, px, (size_t)w * h * bp);
  }
}

static int rb_async(Tex* t, u64 gva) {
  if (g_rb_off < 0) {
    g_rb_off = getenv("SWR_SYNC_READBACK") != NULL;
    if (!g_rb_off) {
      p_rb_bs = (PFNGLBUFFERSTORAGEPROC)backend_gl_proc("glBufferStorage");
      p_rb_map = (PFNGLMAPBUFFERRANGEPROC)backend_gl_proc("glMapBufferRange");
      p_rb_fs = (PFNGLFENCESYNCPROC)backend_gl_proc("glFenceSync");
      p_rb_cws = (PFNGLCLIENTWAITSYNCPROC)backend_gl_proc("glClientWaitSync");
      p_rb_ds = (PFNGLDELETESYNCPROC)backend_gl_proc("glDeleteSync");
      if (!p_rb_bs || !p_rb_map || !p_rb_fs || !p_rb_cws || !p_rb_ds)
        g_rb_off = 1;
    }
  }
  u32 w = t->w, h = t->h, bp = t->f.bpp;
  u64 size = (u64)w * h * bp;
  if (g_rb_off || size > (4u << 20))
    return 0;
  RBack* rb = NULL;
  for (int i = 0; i < 16; i++)
    if (g_rb[i].gva == gva) {
      rb = &g_rb[i];
      break;
    }
  if (!rb) {
    rb = &g_rb[0];
    for (int i = 1; i < 16; i++)
      if (g_rb[i].last_fr < rb->last_fr)
        rb = &g_rb[i];
    rb_free(rb);
    rb->gva = gva;
  }
  if (rb->w != w || rb->h != h || rb->bp != bp || rb->fkey != t->fkey) {
    rb_free(rb);
    rb->gva = gva;
    rb->w = w;
    rb->h = h;
    rb->bp = bp;
    rb->fkey = t->fkey;
  }
  if (rb->streak && (u32)g_frame - rb->last_fr <= 1)
    rb->streak++;
  else if (rb->last_fr != (u32)g_frame || !rb->streak)
    rb->streak = 1;
  rb->last_fr = (u32)g_frame;
  if (rb->streak < 3)
    return 0;
  if (!rb->pbo[0]) {
    glGenBuffers(RBN, rb->pbo);
    for (int i = 0; i < RBN; i++) {
      glBindBuffer(GL_PIXEL_PACK_BUFFER, rb->pbo[i]);
      p_rb_bs(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)size, NULL,
              GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
      rb->map[i] = (const u8*)p_rb_map(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)size,
                                       GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    for (int i = 0; i < RBN; i++)
      if (!rb->map[i]) {
        rb_free(rb);
        g_rb_off = 1;
        LOG("gpu: persistent pack buffers unavailable, render target readbacks stay synchronous\n");
        return 0;
      }
    LOG("gpu: rt %llx %ux%u is read back every frame: now asynchronous (the game gets a copy a frame or two "
        "old)\n",
        (unsigned long long)gva, w, h);
  }
  /* queue this frame's read. if the buffer about to be reused still has a copy nobody got (none finished in
     time), wait for it and hand it over, that keeps the data at most RBN-1 frames old */
  int k = rb->cur;
  if (rb->fs[k]) {
    GLenum r = p_rb_cws(rb->fs[k], GL_SYNC_FLUSH_COMMANDS_BIT, 100000000ull);
    if (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED)
      rb_store(t, gva, rb->map[k]);
    p_rb_ds(rb->fs[k]);
    rb->fs[k] = 0;
  }
  GLuint tmp = TS(t) != 1.0f ? rt_unscaled_copy(t, 1) : 0;
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tmp ? tmp : t->id, 0);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glPixelStorei(GL_PACK_ROW_LENGTH, 0);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, rb->pbo[k]);
  if (rt_plain(t))
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, (void*)0);
  else {
    glBindTexture(GL_TEXTURE_2D, tmp ? tmp : t->id);
    glGetTexImage(GL_TEXTURE_2D, 0, t->f.fmt, t->f.type, (void*)0);
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  rb->fs[k] = p_rb_fs(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  rb->cur = (k + 1) % RBN;
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  if (tmp)
    glDeleteTextures(1, &tmp);
  state_dirty();
  /* hand over the newest finished one, the older ones aren't needed anymore */
  for (int n = 1; n < RBN; n++) {
    int j = (k - n + RBN) % RBN;
    if (!rb->fs[j])
      continue;
    GLenum r = p_rb_cws(rb->fs[j], 0, 0);
    if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED)
      continue;
    rb_store(t, gva, rb->map[j]);
    for (int m = n; m < RBN; m++) {
      int o = (k - m + RBN) % RBN;
      if (rb->fs[o]) {
        p_rb_ds(rb->fs[o]);
        rb->fs[o] = 0;
      }
    }
    break;
  }
  t->hash = rt_sig(gva);
  trace_note("  (rt %llx -> memory, asynchronous)\n", (unsigned long long)gva);
  return 1;
}

void gpu_gl_rt_flush(u64 gva) {
  Tex* t = tex_find_rt(gva);
  if (!rt_flushable(t))
    return;
  {
    static int nlog;
    if (nlog < 40 && !rt_plain(t)) {
      nlog++;
      LOG("rt %llx %ux%u (fkey %x) copied to memory for a DMA/2D copy\n", (unsigned long long)gva, t->w, t->h,
          t->fkey);
    }
  }
  /* right before a DMA/2D copy reads or overwrites that memory, so it's synchronous: an async readback
     landing after the copy wrote an old RT image over smo's newer video/background pixels.
     SWR_ASYNC_RT_FLUSH=1 goes back */
  {
    static int async = -1;
    if (async < 0)
      async = getenv("SWR_ASYNC_RT_FLUSH") != NULL;
    if (async && rb_async(t, gva))
      return;
  }
  u32 w = t->w, h = t->h, bp = t->f.bpp;
  u8* px = malloc((size_t)w * h * bp);
  if (!px)
    return;
  GLuint tmp = TS(t) != 1.0f ? rt_unscaled_copy(t, 1) : 0;
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tmp ? tmp : t->id, 0);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glPixelStorei(GL_PACK_ROW_LENGTH, 0);
  if (rt_plain(t))
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, px);
  else {
    glBindTexture(GL_TEXTURE_2D, tmp ? tmp : t->id);
    glGetTexImage(GL_TEXTURE_2D, 0, t->f.fmt, t->f.type, px);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  if (tmp)
    glDeleteTextures(1, &tmp);
  state_dirty();
  u64 sz = t->bl ? bl_level_size(w, h, 1, &t->f, t->bh, 0, 0, NULL) : (u64)w * h * bp;
  u8* dst = gmem_ptr(gva, sz);
  if (dst) {
    if (t->bl)
      swizzle(dst, px, w * bp, w * bp, h, t->bh);
    else
      memcpy(dst, px, (size_t)w * h * bp);
  }
  free(px);
  t->hash = rt_sig(gva);
  t->gpu_written = 0;
  trace_note("  (rt %llx -> memory, %u bytes/px)\n", (unsigned long long)gva, bp);
}

/* CPU copy changed the memory, reload the RT */
void gpu_gl_rt_reload(u64 gva) {
  Tex* t = tex_find_rt(gva);
  /* DMA over an RT that can't be reloaded (R8 video luma etc): drop the RT and read memory instead */
  if (t && !rt_plain(t)) {
    t->gva = ~0ull;
    g_tmap_gen++;
    trace_note("  (new memory over rt %llx: rt discarded)\n", (unsigned long long)gva);
    return;
  }
  if (!rt_plain(t))
    return;
  u32 w = t->w, h = t->h;
  u64 sz = t->bl ? bl_level_size(w, h, 1, &t->f, t->bh, 0, 0, NULL) : (u64)w * h * 4;
  u8* src = gmem_ptr(gva, sz);
  if (!src)
    return;
  u8* lin = malloc((size_t)w * h * 4);
  if (t->bl)
    deswizzle(lin, w * 4, src, w * 4, h, t->bh);
  else
    memcpy(lin, src, (size_t)w * h * 4);
  GLuint tmp = TS(t) != 1.0f ? rt_unscaled_copy(t, 0) : 0;
  glBindTexture(GL_TEXTURE_2D, tmp ? tmp : t->id);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, lin);
  if (tmp) {
    rt_scaled_put(t, tmp);
    glDeleteTextures(1, &tmp);
  }
  free(lin);
  t->hash = rt_sig(gva);
  t->gpu_written = 0;
  t->wgen++;
  trace_note("  (memory -> rt %llx)\n", (unsigned long long)gva);
}

/* 2D blit from an RT, done on the GPU */
static void state_dirty(void);

int r3d_blit_gl(Surf2D* s, Surf2D* d, int dx, int dy, int dw, int dh, double sx, double sy, double sdx,
                double sdy) {
  state_dirty();
  Tex* st = tex_find_rt(s->addr);
  trace_note("BLIT2D %llx(%ux%u f%x%s) -> %llx(%ux%u f%x) dst(%d,%d %dx%d) src(%.1f,%.1f step %.3f,%.3f)\n",
             (unsigned long long)s->addr, s->width, s->height, s->format, st ? " RT" : "",
             (unsigned long long)d->addr, d->width, d->height, d->format, dx, dy, dw, dh, sx, sy, sdx, sdy);
  if (!st)
    return 0;
  u32 tile = (d->linear ? 0x1000u : 0) | (d->bh << 4);
  if (st->f.depth) {
    /* a depth buffer copied with the 2D engine (as a 32 bit color surface) to be read as a texture later.
       sonic frontiers does it right after the gbuffer and all its lighting reads that copy: done from memory
       it was all "far", so the lighting came out black. the copy stays on the GPU as a depth RT with the same
       format */
    if (sdx != 1.0 || sdy != 1.0 || !p_cis)
      return 0;
    Tex* dt = rt_texture(d->addr, d->width, d->height, st->fkey & 0xFFFF, tile, 1);
    if (!dt || dt == st || !dt->f.depth || dt->f.ifmt != st->f.ifmt)
      return 0;
    int x0 = (int)sx, y0 = (int)sy, w = dw, h = dh;
    if (x0 < 0 || y0 < 0 || dx < 0 || dy < 0)
      return 0;
    if (x0 + w > (int)st->w)
      w = (int)st->w - x0;
    if (y0 + h > (int)st->h)
      h = (int)st->h - y0;
    if (dx + w > (int)dt->w)
      w = (int)dt->w - dx;
    if (dy + h > (int)dt->h)
      h = (int)dt->h - dy;
    if (w <= 0 || h <= 0)
      return 0;
    if (TS(st) != TS(dt))
      return 0;
    p_cis(st->id, GL_TEXTURE_2D, 0, (GLint)TD(st, x0), (GLint)TD(st, y0), 0, dt->id, GL_TEXTURE_2D, 0,
          (GLint)TD(dt, dx), (GLint)TD(dt, dy), 0, (GLsizei)TD(st, w), (GLsizei)TD(st, h), 1);
    dt->last_used = g_frame;
    dt->wgen++;
    dt->gpu_written = 1;
    static int said;
    if (!said) {
      said = 1;
      LOG("gpu: depth buffer %llx copied to %llx on the GPU (2D engine copy of a depth RT)\n",
          (unsigned long long)st->gva, (unsigned long long)d->addr);
    }
    return 1;
  }
  Tex* dt = rt_texture(d->addr, d->width, d->height, d->format, tile, 0);
  if (!dt || dt == st || dt->f.depth)
    return 0;
  if (st->f.is_int != dt->f.is_int)
    return 0;
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, st->id, 0);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_dfbo);
  glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dt->id, 0);
  {
    GLenum b = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &b);
  }
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glColorMaski(0, 1, 1, 1, 1);
  float S = TS(st), D = TS(dt);
  int scaled = sdx != 1.0 || sdy != 1.0 || S != D;
  glBlitFramebuffer((GLint)(sx * S), (GLint)(sy * S), (GLint)((sx + sdx * dw) * S),
                    (GLint)((sy + sdy * dh) * S), (GLint)(dx * D), (GLint)(dy * D), (GLint)((dx + dw) * D),
                    (GLint)((dy + dh) * D), GL_COLOR_BUFFER_BIT,
                    (scaled && !st->f.is_int) ? GL_LINEAR : GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  dt->last_used = g_frame;
  dt->wgen++;
  return 1;
}
