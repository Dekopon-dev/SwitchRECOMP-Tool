/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ framebuffers */
static GLuint g_fbo, g_vao, g_vbuf[32], g_ibuf, g_ubuf[5][18], g_scratch_vao;
typedef struct {
  u64 cb[5][18];
  u32 cbsize[5][18];
} CbState;

static CbState g_cb;

/* constant buffer bindings are per channel on hw (every NVN queue has its own 3D state). tomodachi life opens
   3 more channels and their queue setup binds bank 2 (the texture handles) to their own empty table every
   frame, with one global set the main channel read ffffffff for every texture. g_cb holds the set of the
   channel whose draw is being set up */
typedef struct {
  u32 id;
  int used;
  CbState s;
} ChanCb;
static ChanCb g_chcb[16];
static int g_cb_owner = -1;

static ChanCb* chan_cb(GpuChannel* ch) {
  int fr = -1;
  for (int i = 0; i < 16; i++) {
    if (g_chcb[i].used && g_chcb[i].id == ch->id)
      return &g_chcb[i];
    if (!g_chcb[i].used && fr < 0)
      fr = i;
  }
  if (fr < 0)
    return &g_chcb[15]; /* more than 16 channels: share the last one */
  g_chcb[fr].used = 1;
  g_chcb[fr].id = ch->id;
  memset(&g_chcb[fr].s, 0, sizeof g_chcb[fr].s);
  return &g_chcb[fr];
}

static void cb_switch(GpuChannel* ch) {
  if (g_cb_owner == (int)ch->id)
    return;
  static int said;
  if (g_cb_owner >= 0 && !said) {
    said = 1;
    LOG("gpu: several channels draw with 3D state; constant buffer bindings are kept per channel\n");
  }
  ChanCb* c = chan_cb(ch);
  memcpy(&g_cb, &c->s, sizeof g_cb);
  g_cb_owner = (int)ch->id;
}

static void sh_dump_cbs(u64 h) {
  char fp[200];
  FILE* f;
  for (int ci = 0; ci < 18; ci++) {
    u64 ca = g_cb.cb[g_sh_bind][ci];
    if (!ca)
      continue;
    u32 csz = g_cb.cbsize[g_sh_bind][ci];
    if (!csz || csz > 0x10000)
      csz = 0x10000;
    u8* cbb = malloc(csz);
    gmem_read(ca, cbb, csz);
    snprintf(fp, sizeof fp, "captures/failed/%016llx_cb%d.bin", (unsigned long long)h, ci);
    f = fopen(fp, "wb");
    if (f) {
      fwrite(cbb, 1, csz, f);
      fclose(f);
    }
    free(cbb);
  }
}

static int sh_cb_read(u32 idx, u32 off, u32* out) {
  if (idx >= 18)
    return 0;
  u64 a = g_cb.cb[g_sh_bind][idx];
  u32 sz = g_cb.cbsize[g_sh_bind][idx];
  if (!a || off + 4 > (sz ? sz : 65536))
    return 0;
  gmem_read(a + off, out, 4);
  return 1;
}

static Tex* g_rt[8];
static Tex* g_zt;
static int g_nrt;

/* RT memory signature, if the cpu or DMA overwrote it something else lives there now */
static Tex* rt_texture(u64 gva, u32 w, u32 h, u32 fmt, u32 tile, int depth) {
  GlFmt f = rt_format(fmt);
  u32 fkey = fmt | (depth ? 0x10000 : 0);
  for (Tex* t = texh[hkey(gva)]; t; t = t->next)
    if (t->gva == gva && t->is_rt && t->w == w && t->h == h && t->fkey == fkey) {
      t->last_used = g_frame;
      return t;
    }
  /* games reuse the same memory for RTs of different size/format inside a frame (SMO does it every frame).
     instead of destroying the old one it gets parked as an alias and reused when that size comes back,
     recreating it meant a GL sync plus a deswizzle every time */
  Tex* rv = NULL;
  for (Tex* t = texh[hkey(gva)]; t; t = t->next)
    if (t->gva == ~0ull && t->alias == gva && t->is_rt && t->w == w && t->h == h && t->fkey == fkey && !rv)
      rv = t;
  for (Tex* t = texh[hkey(gva)]; t; t = t->next)
    if (t->gva == gva && t->is_rt) {
      t->gva = ~0ull;
      t->alias = gva;
      g_tmap_gen++;
    }
  if (rv) {
    rv->gva = gva;
    rv->alias = 0;
    rv->last_used = g_frame;
    rv->hash = rt_sig(gva);
    rv->frame_checked = g_frame;
    return rv;
  }
  Tex* t = tex_create(gva, w, h, 1, 1, GL_TEXTURE_2D, f, fkey, !((tile >> 12) & 1), (tile >> 4) & 15,
                      (tile >> 8) & 15, 0, 1);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  /* seed from memory in case the CPU wrote it */
  if (!depth && !f.compressed && f.fmt == GL_RGBA && f.bpp == 4) {
    u64 sz = (u64)w * h * 4;
    u8* lin = malloc(sz);
    u8* src = gmem_ptr(gva, sz * 2);
    if (src && t->bl) {
      deswizzle(lin, w * 4, src, w * 4, h, t->bh);
      glBindTexture(GL_TEXTURE_2D, t->id);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, lin);
    }
    free(lin);
  }
  t->hash = rt_sig(gva);
  return t;
}

/* 3D RT (tile mode bit 16) or array (layers at 0x206), drawn in one pass with the VS picking the layer or
   slice by slice (base layer at 0x208). it's backed by a 3D/array texture that 3D/array TICs at the same
   address use directly (32^3 LUTs) */
static u64 st_rt_vol, st_waited;
int g_draw_layered;

static Tex* rt_vol(Tex* t, u32 dep, int is3d) {
  GLenum tg = is3d ? GL_TEXTURE_3D : GL_TEXTURE_2D_ARRAY;
  Tex* v = t->vol;
  u32 sw = TW(t), sh = TH(t);
  if (v && (v->d != dep || v->target != tg || v->pitch != sw || v->size != sh)) {
    glDeleteTextures(1, &v->id);
    if (v->view)
      glDeleteTextures(1, &v->view);
    free(v);
    v = t->vol = NULL;
    g_fb_sig_ok = 0;
    g_tmap_gen++;
    mb_reset();
  }
  if (!v) {
    v = calloc(1, sizeof *v);
    v->gva = t->gva;
    v->w = t->w;
    v->h = t->h;
    v->d = dep;
    v->levels = 1;
    v->target = tg;
    v->f = t->f;
    v->fkey = t->fkey;
    v->is_rt = 1;
    v->scale = TS(t);
    v->gpu_written = 1;
    v->bl = t->bl;
    v->bh = t->bh;
    v->pitch = sw;
    v->size = sh;
    v->swz[0] = GL_RED;
    v->swz[1] = GL_GREEN;
    v->swz[2] = GL_BLUE;
    v->swz[3] = GL_ALPHA;
    glGenTextures(1, &v->id);
    glBindTexture(tg, v->id);
    glTexStorage3D(tg, 1, t->f.ifmt, sw, sh, dep);
    glTexParameteri(tg, GL_TEXTURE_MAX_LEVEL, 0);
    glTexParameteri(tg, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(tg, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    t->vol = v;
    st_rt_vol++;
    static int said;
    if (said < 8) {
      said++;
      LOG("gpu: %s render target %ux%ux%u at %llx (fmt %x)\n", is3d ? "3D" : "array", t->w, t->h, dep,
          (unsigned long long)t->gva, t->fkey & 0xFFFF);
    }
  }
  return v;
}

/* current g_fbo attachments, skip reattaching if nothing changed since every change makes the driver
 * revalidate */
/* ============================================================ GPU watchdog
   every pass (render target change, compute dispatch, present) gets a number and a fence on the GL thread.
   the stall dump asks the GL thread to check them and names the first pass the GPU never finished, with its
   shaders. a shader that runs into the runaway-loop bound on every pixel takes seconds on a small GPU, and
   odyssey and tomodachi froze right when their 3D started on an intel HD */
#define WD_N 64
static struct {
  u64 gva, cs;
  u32 w, h, fmt, draws, nk, frame;
  u64 vs[4], fs[4], t0;
} g_wd[WD_N];
static u32 g_wd_n;
static u64 g_wd_d0;
static int g_wd_off = -1;

static void wd_pass(Tex* t, u64 cs) {
  if (g_wd_off < 0)
    g_wd_off = getenv("SWR_NO_GPU_WATCH") != NULL || !glq_active();
  if (g_wd_off)
    return;
  if (g_wd_n)
    g_wd[g_wd_n % WD_N].draws = (u32)(st_drawn - g_wd_d0);
  u32 id = ++g_wd_n;
  __typeof__(g_wd[0])* p = &g_wd[id % WD_N];
  memset(p, 0, sizeof *p);
  p->gva = t ? t->gva : 0;
  p->w = t ? t->w : 0;
  p->h = t ? t->h : 0;
  p->fmt = t ? t->fkey & 0xFFFF : 0;
  p->cs = cs;
  p->frame = g_frame;
  p->t0 = plat_ns();
  g_wd_d0 = st_drawn;
  glq_wd_mark(id);
}

static void wd_note(u64 vs, u64 fs) {
  if (g_wd_off || !g_wd_n)
    return;
  __typeof__(g_wd[0])* p = &g_wd[g_wd_n % WD_N];
  for (u32 i = 0; i < p->nk; i++)
    if (p->vs[i] == vs && p->fs[i] == fs)
      return;
  if (p->nk < 4) {
    p->vs[p->nk] = vs;
    p->fs[p->nk] = fs;
    p->nk++;
  }
}

static void wd_line(u32 id, u64 now) {
  __typeof__(g_wd[0])* p = &g_wd[id % WD_N];
  u32 dr = id == g_wd_n ? (u32)(st_drawn - g_wd_d0) : p->draws;
  if (p->cs)
    LOG("    pass %u (frame %u): compute %016llx", id, p->frame, (unsigned long long)p->cs);
  else if (p->gva)
    LOG("    pass %u (frame %u): rt %llx %ux%u f%x, %u draws", id, p->frame, (unsigned long long)p->gva, p->w,
        p->h, p->fmt, dr);
  else
    LOG("    pass %u (frame %u): present/copies", id, p->frame);
  LOG(", sent %.1f s ago\n", (now - p->t0) / 1e9);
  for (u32 i = 0; i < p->nk; i++)
    LOG("      vs=%016llx fs=%016llx\n", (unsigned long long)p->vs[i], (unsigned long long)p->fs[i]);
}

static void wd_report(void) {
  if (g_wd_off || !g_wd_n)
    return;
  u64 now = plat_ns();
  u32 last = g_wd_n;
  if (!glq_wd_probe()) {
    LOG("  GPU progress: the GL thread is inside the driver, it can't check the GPU. last passes sent:\n");
    for (u32 id = last > 3 ? last - 2 : 1; id <= last; id++)
      wd_line(id, now);
    return;
  }
  /* fence k signals when everything before pass k is done: the first one not signaled is right after the pass
     the GPU is still on */
  u32 lo = last > WD_N - 2 ? last - (WD_N - 2) : 1, first = 0;
  for (u32 id = lo; id <= last; id++) {
    int d = glq_wd_done(id);
    if (d == 0) {
      first = id;
      break;
    }
  }
  if (!first) {
    LOG("  GPU progress: the GPU finished everything sent to it (the stop is on the CPU side)\n");
    return;
  }
  if (first == lo) {
    LOG("  GPU progress: the GPU is more than %d passes behind, oldest one still running:\n", WD_N - 2);
    wd_line(first, now);
    return;
  }
  LOG("  GPU progress: the GPU has not finished this pass:\n");
  wd_line(first - 1, now);
  if (first <= last) {
    LOG("    then %u more pass(es) waiting, the next ones:\n", last - first + 1);
    for (u32 id = first; id <= last && id < first + 3; id++)
      wd_line(id, now);
  }
}
