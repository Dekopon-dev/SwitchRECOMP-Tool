/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ F5 frame trace */
static int g_tr_arm, g_tr_on, g_tr_n, g_tr_img;
static FILE* g_tr;
static Tex* g_tr_tex[2048];
static int g_tr_ntex;
static u64 g_tr_sh[1024];
static int g_tr_nsh;
static int g_tr_gen;
/* every F5 gets its own folder: captures/traces/1, 2... */
static char g_tr_dir[64] = "captures/traces";
/* constant buffers of every draw, each distinct content once */
static FILE* g_tr_cbf;
static u64 g_tr_cbpos;
static u64 g_tr_cbh[8192];
static u64 g_tr_cbo[8192];
static GLuint g_tr_fb, g_tr_tx;
#define TRW 256
#define TRH 144

static void trace_note(const char* fmt, ...) {
  if (!g_tr_on || !g_tr)
    return;
  va_list ap;
  va_start(ap, fmt);
  vfprintf(g_tr, fmt, ap);
  va_end(ap);
}

void gpu_gl_note_compute(void) {
}

void gpu_gl_trace(const char* s) {
  trace_note("%s", s);
}

/* color | alpha side by side, row 0 at the top */
static void tr_save(const char* path, const u8* rgba, u32 w, u32 h) {
  FILE* f = fopen(path, "wb");
  if (!f)
    return;
  fprintf(f, "P6\n%u %u\n255\n", w * 2, h);
  u8* row = malloc((size_t)w * 6);
  for (u32 y = 0; y < h; y++) {
    const u8* q = rgba + (size_t)y * w * 4;
    for (u32 x = 0; x < w; x++) {
      row[x * 3] = q[x * 4];
      row[x * 3 + 1] = q[x * 4 + 1];
      row[x * 3 + 2] = q[x * 4 + 2];
      u8 a = q[x * 4 + 3];
      row[(w + x) * 3] = a;
      row[(w + x) * 3 + 1] = a;
      row[(w + x) * 3 + 2] = a;
    }
    fwrite(row, 1, (size_t)w * 6, f);
  }
  free(row);
  fclose(f);
}

static void tr_thumb(Tex* t, char* out) {
  state_dirty();
  strcpy(out, "-");
  if (!t || t->f.depth || t->f.is_int || g_tr_img >= 2500)
    return;
  if (!g_tr_fb) {
    glGenFramebuffers(1, &g_tr_fb);
    glGenTextures(1, &g_tr_tx);
    glBindTexture(GL_TEXTURE_2D, g_tr_tx);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, TRW, TRH);
  }
  GLboolean sc = glIsEnabled(GL_SCISSOR_TEST), sr = glIsEnabled(GL_FRAMEBUFFER_SRGB);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glColorMaski(0, 1, 1, 1, 1);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->id, 0);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_tr_fb);
  glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_tr_tx, 0);
  {
    GLenum b = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &b);
  }
  glBlitFramebuffer(0, 0, (GLint)TW(t), (GLint)TH(t), 0, 0, TRW, TRH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
  static u8 px[TRW * TRH * 4];
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_tr_fb);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, TRW, TRH, GL_RGBA, GL_UNSIGNED_BYTE, px);
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  if (sc)
    glEnable(GL_SCISSOR_TEST);
  if (sr)
    glEnable(GL_FRAMEBUFFER_SRGB);
  u64 h = fast_hash(px, sizeof px, 0);
  if (h == t->tr_last) {
    strcpy(out, "(no change)");
    return;
  }
  t->tr_last = h;
  char p[128];
  snprintf(p, sizeof p, "%s/d%04d.ppm", g_tr_dir, g_tr_n);
  tr_save(p, px, TRW, TRH);
  g_tr_img++;
  snprintf(out, 32, "d%04d.ppm", g_tr_n);
}

static int tr_tex_id(Tex* t) {
  if (!t)
    return -1;
  for (int i = 0; i < g_tr_ntex; i++)
    if (g_tr_tex[i] == t)
      return i;
  if (g_tr_ntex < 2048) {
    g_tr_tex[g_tr_ntex] = t;
    return g_tr_ntex++;
  }
  return -1;
}

static void tr_shader(u64 addr, Sh* sh, int stage) {
  if (!sh)
    return;
  for (int i = 0; i < g_tr_nsh; i++)
    if (g_tr_sh[i] == sh->hash)
      return;
  if (g_tr_nsh >= 1024)
    return;
  g_tr_sh[g_tr_nsh++] = sh->hash;
  u8* b = malloc(0x8000);
  gmem_read(addr, b, 0x8000);
  char p[128];
  snprintf(p, sizeof p, "%s/sh_%016llx_%s.bin", g_tr_dir, (unsigned long long)sh->hash,
           stage == ST_VS ? "vs" : "fs");
  FILE* f = fopen(p, "wb");
  if (f) {
    fwrite(b, 1, 0x8000, f);
    fclose(f);
  }
  ShaderInfo si;
  memset(&si, 0, sizeof si);
  si.attr_int_mask = sh->si.attr_int_mask;
  si.attr_sint_mask = sh->si.attr_sint_mask;
  char* g = shader_to_glsl(b, 0x8000, stage, &si);
  if (g) {
    snprintf(p, sizeof p, "%s/sh_%016llx_%s.glsl", g_tr_dir, (unsigned long long)sh->hash,
             stage == ST_VS ? "vs" : "fs");
    f = fopen(p, "wb");
    if (f) {
      fputs(g, f);
      fclose(f);
    }
    free(g);
  }
  free(b);
  trace_note("  shader %016llx %s: %d untranslated%s%s, failed=%d\n", (unsigned long long)sh->hash,
             stage == ST_VS ? "vs" : "fs", sh->si.unsupported, sh->si.unsupported ? " first: " : "",
             sh->si.first_unsupported, sh->failed);
}

static void tr_rt_history(Tex* t);

static void tr_shader_at(u64 addr, u64 hash, int stage) {
  for (int i = 0; i < g_tr_nsh; i++)
    if (g_tr_sh[i] == hash)
      return;
  if (g_tr_nsh >= 1024)
    return;
  g_tr_sh[g_tr_nsh++] = hash;
  u8* b = malloc(0x8000);
  if (!b)
    return;
  gmem_read(addr, b, 0x8000);
  ShaderInfo si;
  memset(&si, 0, sizeof si);
  char* gl = shader_to_glsl(b, 0x8000, stage, &si);
  free(b);
  if (gl) {
    char p[128];
    snprintf(p, sizeof p, "%s/sh_%016llx_%s.glsl", g_tr_dir, (unsigned long long)hash,
             stage == ST_VS ? "vs" : "fs");
    FILE* f = fopen(p, "wb");
    if (f) {
      fputs(gl, f);
      fclose(f);
    }
    free(gl);
  }
}

static void tr_textures(GpuChannel* ch, int stage, Sh* sh) {
  u32* r = ch->r3d;
  u32 tcb = r[M3D_SET_BINDLESS_TEXTURE];
  u64 tic_base = ((u64)r[M3D_SET_TEX_HEADER_POOL_A] << 32) | r[M3D_SET_TEX_HEADER_POOL_B],
      tsc_base = ((u64)r[M3D_SET_TEX_SAMPLER_POOL_A] << 32) | r[M3D_SET_TEX_SAMPLER_POOL_B];
  for (int i = 0; i < sh->si.ntex; i++) {
    ShTex* st = &sh->si.tex[i];
    u32 handle = sh_tex_handle(stage, tcb, st);
    u32 tic[8], tsc[8];
    gmem_read(tic_base + (handle & 0xFFFFF) * 32ull, tic, 32);
    gmem_read(tsc_base + ((handle >> 20) & 0xFFF) * 32ull, tsc, 32);
    Tex* t = tex_from_tic(tic);
    trace_note("  %s tex%d: sampler type%u%s%s  tic fmt=%05x %ux%ux%u type=%u levels=%u srgb=%u addr=%llx "
               "swz=%03x -> %s #%d %ux%u  tsc %08x %08x %08x\n",
               stage == 0 ? "vs" : "fs", i, st->type, st->array ? " array" : "", st->shadow ? " shadow" : "",
               tic[0] & 0x7FFFF, (tic[4] & 0xFFFF) + 1, (tic[5] & 0xFFFF) + 1, ((tic[5] >> 16) & 0x3FFF) + 1,
               (tic[4] >> 23) & 0xF, ((tic[3] >> 28) & 0xF) + 1, (tic[4] >> 22) & 1,
               (unsigned long long)(((u64)(tic[2] & 0xFFFF) << 32) | tic[1]), (tic[0] >> 19) & 0xFFF,
               t ? (t->is_rt ? "RT" : "tex") : "NULL", tr_tex_id(t), t ? t->w : 0, t ? t->h : 0, tsc[0],
               tsc[1], tsc[2]);
    if (t && t->is_rt) {
      Tex* w = t->wfs ? t : t->lay && t->lay->wfs ? t->lay : NULL;
      Tex* src = w ? w : tex_find_rt(t->gva);
      if (src && src->wfs)
        trace_note("     written by fs %016llx, frame %u (now %u)\n", (unsigned long long)src->wfs,
                   src->wframe, g_frame);
      tr_rt_history(src ? src : t);
    }
  }
}

/* diag: remember which fragment shader last wrote each RT, and keep the code of the ones that write small
   targets (cubemap faces, LUTs), those are usually drawn once at load way before a capture */
static float g_last_at[4]; /* last alpha test uniform, the layer-by-layer path reuses it */
static void rt_note_writer(GpuChannel* ch, Sh* fs, u64 code) {
  u32* r = ch->r3d;
  static u64 dumped[64];
  static int nd;
  for (int i = 0; i < g_nrt; i++) {
    Tex* t = g_rt[i];
    if (!t)
      continue;
    t->wfs = fs->hash;
    t->wframe = g_frame;
    if (t->vol) {
      t->vol->wfs = fs->hash;
      t->vol->wframe = g_frame;
    }
    if (t->w > 256 || t->h > 256 || !(r[M3D_SET_PIPELINE_SHADER(5)] & 1))
      continue;
    int seen = 0;
    for (int k = 0; k < nd; k++)
      if (dumped[k] == fs->hash)
        seen = 1;
    if (seen || nd >= 64)
      continue;
    dumped[nd++] = fs->hash;
    plat_mkdir("captures");
    plat_mkdir("captures/rtw");
    char p[200];
    snprintf(p, sizeof p, "captures/rtw/sh_%016llx_fs.bin", (unsigned long long)fs->hash);
    u8* b = malloc(0x10000);
    if (!b)
      return;
    gmem_read(code + r[M3D_SET_PIPELINE_PROGRAM(5)], b, 0x10000);
    FILE* f = fopen(p, "wb");
    if (f) {
      fwrite(b, 1, 0x10000, f);
      fclose(f);
    }
    free(b);
    LOG("diag: fs %016llx writes %ux%u RT %llx (frame %u)\n", (unsigned long long)fs->hash, t->w, t->h,
        (unsigned long long)t->gva, g_frame);
  }
}

/* every constant buffer the shader reads: where, bound size, how far the shader reads, and its bytes in
   cbdata.bin (same content stored once). "reads past the end" means the shader goes beyond what the game
   bound (hw gives 0) */
static void tr_cb_at(const char* who, int ci, u64 ca, u32 bound, u32 rd) {
  u32 n = bound && bound <= 0x10000 ? bound : 0x10000;
  if (rd && rd < 65536 && n > rd)
    n = rd;
  u8* b = malloc(n);
  if (!b)
    return;
  gmem_read(ca, b, n);
  u64 h = fast_hash(b, n, 0) ^ n;
  u32 k = (u32)(h % 8192);
  u64 off = ~0ull;
  for (u32 j = 0; j < 8192; j++) {
    u32 s = (k + j) % 8192;
    if (g_tr_cbh[s] == h) {
      off = g_tr_cbo[s];
      break;
    }
    if (!g_tr_cbh[s]) {
      if (g_tr_cbf && g_tr_cbpos < (64u << 20)) {
        fwrite(b, 1, n, g_tr_cbf);
        g_tr_cbh[s] = h;
        g_tr_cbo[s] = off = g_tr_cbpos;
        g_tr_cbpos += n;
      }
      break;
    }
  }
  free(b);
  trace_note("  %s cb%d @%llx bound=%x reads=%x%s data=cbdata.bin+%llx (%x bytes)\n", who, ci,
             (unsigned long long)ca, bound, rd,
             rd > bound && rd < 65536 ? " (reads past the end)"
             : rd >= 65536            ? " (indexed)"
                                      : "",
             (unsigned long long)off, n);
}

static void tr_cbufs(Sh* sh, int stg) {
  if (!sh)
    return;
  for (int ci = 0; ci < 18; ci++)
    if (sh->si.cbuf_mask & (1u << ci)) {
      u64 ca = g_cb.cb[stg][ci];
      u32 bound = g_cb.cbsize[stg][ci], rd = sh->si.cbuf_max[ci];
      if (!ca) {
        trace_note("  %s cb%d: not bound (reads %x)\n", stg ? "fs" : "vs", ci, rd);
        continue;
      }
      tr_cb_at(stg ? "fs" : "vs", ci, ca, bound, rd);
    }
}

/* the last draws into each small render target. a trace only sees one frame, and things like the mii face
   texture are drawn once in some earlier frame; when a trace samples such a target it prints how it was made
 */
#define RTH_N 12
typedef struct RtHist {
  u32 frame, count;
  u64 vs, fs, vsa, fsa;
  u64 cb[6];
  u32 cbsz[6], cbrd[6];
  u8 cbi[6], ncb, ntx;
  u64 tx[6];
  u32 txf[6], txw[6], txh[6];
  u32 blend[8];
} RtHist;
static void rt_hist_note(GpuChannel* ch, Sh* vs, Sh* fs, u64 vsa, u64 fsa, u32 count) {
  for (int i = 0; i < g_nrt && i < 8; i++) {
    Tex* t = g_rt[i];
    if (!t || (u64)t->w * t->h > 768u * 768u)
      continue;
    if (!t->hist) {
      t->hist = calloc(RTH_N, sizeof(RtHist));
      if (!t->hist)
        continue;
    }
    RtHist* h = &t->hist[t->nhist++ % RTH_N];
    memset(h, 0, sizeof *h);
    u32* r = ch->r3d;
    h->frame = g_frame;
    h->count = count;
    h->vs = vs ? vs->hash : 0;
    h->fs = fs ? fs->hash : 0;
    h->vsa = vsa;
    h->fsa = fsa;
    h->blend[0] = r[M3D_SET_BLEND_STATE_PER_TARGET];
    h->blend[1] = r[M3D_SET_BLEND(i)];
    h->blend[2] = r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(i) + 1]; /* color_op */
    h->blend[3] = r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(i) + 2]; /* color_source_coeff */
    h->blend[4] = r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(i) + 3]; /* color_dest_coeff */
    h->blend[5] = r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(i) + 4]; /* alpha_op */
    h->blend[6] = r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(i) + 5]; /* alpha_source_coeff */
    h->blend[7] = r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(i) + 6]; /* alpha_dest_coeff */
    if (fs && fsa) {
      for (int ci = 0; ci < 18 && h->ncb < 6; ci++)
        if (fs->si.cbuf_mask & (1u << ci)) {
          int k = h->ncb++;
          h->cbi[k] = (u8)ci;
          h->cb[k] = g_cb.cb[4][ci];
          h->cbsz[k] = g_cb.cbsize[4][ci];
          h->cbrd[k] = fs->si.cbuf_max[ci];
        }
      u32 tcb = r[M3D_SET_BINDLESS_TEXTURE];
      u64 tic_base = ((u64)r[M3D_SET_TEX_HEADER_POOL_A] << 32) | r[M3D_SET_TEX_HEADER_POOL_B];
      for (int k = 0; k < fs->si.ntex && k < 6; k++) {
        u32 hd = sh_tex_handle(4, tcb, &fs->si.tex[k]);
        u32 tic[8];
        gmem_read(tic_base + (hd & 0xFFFFF) * 32ull, tic, 32);
        h->tx[k] = ((u64)(tic[2] & 0xFFFF) << 32) | tic[1];
        h->txf[k] = tic[0] & 0x7FFFF;
        h->txw[k] = (tic[4] & 0xFFFF) + 1;
        h->txh[k] = (tic[5] & 0xFFFF) + 1;
        h->ntx = (u8)(k + 1);
      }
    }
  }
}

static void tr_cb_at(const char* who, int ci, u64 ca, u32 bound, u32 rd);
static void tr_shader_at(u64 addr, u64 hash, int stage);

/* a sampled render target that wasn't drawn in this frame: how it was drawn last time */
static void tr_rt_history(Tex* t) {
  if (!t || !t->hist || !t->nhist || t->hist[(t->nhist - 1) % RTH_N].frame == g_frame)
    return; /* drawn this frame: the trace has it */
  static Tex* done[256];
  static int ndone, gen;
  if (gen != g_tr_gen) {
    gen = g_tr_gen;
    ndone = 0;
  }
  for (int i = 0; i < ndone; i++)
    if (done[i] == t)
      return;
  if (ndone < 256)
    done[ndone++] = t;
  u32 n = t->nhist < RTH_N ? t->nhist : RTH_N;
  trace_note("     last %u draws into %llx (%ux%u fmt=%x), oldest first:\n", n, (unsigned long long)t->gva,
             t->w, t->h, t->fkey);
  for (u32 j = 0; j < n; j++) {
    RtHist* h = &t->hist[(t->nhist - n + j) % RTH_N];
    trace_note("     - frame %u count=%u vs=%016llx fs=%016llx blend indep=%u en=%u eq=%x src=%x dst=%x "
               "eqa=%x srca=%x dsta=%x\n",
               h->frame, h->count, (unsigned long long)h->vs, (unsigned long long)h->fs, h->blend[0],
               h->blend[1], h->blend[2], h->blend[3], h->blend[4], h->blend[5], h->blend[6], h->blend[7]);
    for (int k = 0; k < h->ntx; k++)
      trace_note("         tex%d %llx %ux%u fmt=%05x\n", k, (unsigned long long)h->tx[k], h->txw[k],
                 h->txh[k], h->txf[k]);
    for (int k = 0; k < h->ncb; k++)
      if (h->cb[k])
        tr_cb_at("    fs", h->cbi[k], h->cb[k], h->cbsz[k], h->cbrd[k]);
    if (h->vsa)
      tr_shader_at(h->vsa, h->vs, ST_VS);
    if (h->fsa)
      tr_shader_at(h->fsa, h->fs, ST_FS);
  }
}

static void tr_draw(GpuChannel* ch, Sh* vs, Sh* fs, u64 vsa, u64 fsa, int indexed, u32 topology, u32 count,
                    u32 instances) {
  if (!g_tr_on || g_tr_n >= 6000)
    return;
  u32* r = ch->r3d;
  g_tr_n++;
  float vt[6];
  memcpy(vt, &r[M3D_SET_VIEWPORT_SCALE_X(0)], 24);
  float ref;
  memcpy(&ref, &r[M3D_SET_ALPHA_REF], 4);
  trace_note("#%d DRAW vs=%016llx fs=%016llx count=%u inst=%u topo=%u idx=%d\n", g_tr_n,
             (unsigned long long)vs->hash, (unsigned long long)fs->hash, count, instances, topology, indexed);
  for (int i = 0; i < g_nrt; i++)
    if (g_rt[i])
      trace_note("  rt%d %llx %ux%u fmt=%x%s\n", i, (unsigned long long)g_rt[i]->gva, g_rt[i]->w, g_rt[i]->h,
                 g_rt[i]->fkey,
                 g_rt[i]->vol ? (g_fb_lay[i] == -1 ? " (volume: all layers)" : " (volume: one layer)") : "");
  if (g_zt) {
    float dn, df;
    memcpy(&dn, &r[M3D_SET_VIEWPORT_CLIP_MIN_Z(0)], 4);
    memcpy(&df, &r[M3D_SET_VIEWPORT_CLIP_MAX_Z(0)], 4);
    trace_note("  z %llx %ux%u fmt=%x test=%u func=%x write=%u stencil=%u zscale=%.9g ztrans=%.9g "
               "range=%.9g..%.9g mode=%u\n",
               (unsigned long long)g_zt->gva, g_zt->w, g_zt->h, g_zt->fkey, r[M3D_SET_DEPTH_TEST],
               r[M3D_SET_DEPTH_FUNC], r[M3D_SET_DEPTH_WRITE], r[M3D_SET_STENCIL_TEST], vt[2], vt[5], dn, df,
               r[M3D_SET_VIEWPORT_Z_CLIP] & 1);
  }
  trace_note(
      "  blend en=%u,%u indep=%u common[sep=%u eq=%x src=%x dst=%x eqa=%x srca=%x dsta=%x] ind0[%x %x "
      "%x %x %x %x %x] mask=%x/%x common=%u srgb=%u alphatest=%u f=%x ref=%.3f cull=%u/%x front=%x "
      "vp(%.0f,%.0f,%.0f,%.0f) origin=%x yctl=%x vpctl=%x\n",
      r[M3D_SET_BLEND(0)], r[M3D_SET_BLEND(1)], r[M3D_SET_BLEND_STATE_PER_TARGET],
      r[M3D_SET_BLEND_SEPARATE_FOR_ALPHA], r[M3D_SET_BLEND_COLOR_OP], r[M3D_SET_BLEND_COLOR_SOURCE_COEFF],
      r[M3D_SET_BLEND_COLOR_DEST_COEFF], r[M3D_SET_BLEND_ALPHA_OP], r[M3D_SET_BLEND_ALPHA_SOURCE_COEFF],
      r[M3D_SET_BLEND_ALPHA_DEST_COEFF], r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(0)],
      r[M3D_SET_BLEND_PER_TARGET_COLOR_OP(0)], r[M3D_SET_BLEND_PER_TARGET_COLOR_SOURCE_COEFF(0)],
      r[M3D_SET_BLEND_PER_TARGET_COLOR_DEST_COEFF(0)], r[M3D_SET_BLEND_PER_TARGET_ALPHA_OP(0)],
      r[M3D_SET_BLEND_PER_TARGET_ALPHA_SOURCE_COEFF(0)], r[M3D_SET_BLEND_PER_TARGET_ALPHA_DEST_COEFF(0)],
      r[M3D_SET_CT_WRITE(0)], r[M3D_SET_CT_WRITE(1)], r[M3D_SET_SINGLE_CT_WRITE_CONTROL],
      r[M3D_SET_ALPHA_TO_COVERAGE_DITHER_CONTROL], r[M3D_SET_ALPHA_TEST], r[M3D_SET_ALPHA_FUNC], ref,
      r[M3D_OGL_SET_CULL], r[M3D_OGL_SET_CULL_FACE], r[M3D_OGL_SET_FRONT_FACE], vt[0], vt[1], vt[3], vt[4],
      r[M3D_SET_WINDOW_ORIGIN], r[M3D_SET_AAM_VERSION], r[M3D_SET_VIEWPORT_Z_CLIP]);
  tr_shader(vsa, vs, ST_VS);
  if (fsa)
    tr_shader(fsa, fs, ST_FS);
  tr_textures(ch, 0, vs);
  if (fsa)
    tr_textures(ch, 4, fs);
  if (count <= 6) { /* fullscreen passes (tonemap, fog, lighting): dump their constants */
    for (int st = 0; st < 2; st++) {
      Sh* sh = st ? fs : vs;
      int stg = st ? 4 : 0;
      if (!sh || (st && !fsa))
        continue;
      for (int ci = 0; ci < 18; ci++)
        if (sh->si.cbuf_mask & (1u << ci)) {
          u64 ca = g_cb.cb[stg][ci];
          if (!ca)
            continue;
          float v[64];
          gmem_read(ca, v, sizeof v);
          trace_note("  %s cb%d:", st ? "fs" : "vs", ci);
          for (int k = 0; k < 16; k++)
            trace_note(" d[%d]=(%.4g,%.4g,%.4g,%.4g)", k, v[k * 4], v[k * 4 + 1], v[k * 4 + 2], v[k * 4 + 3]);
          trace_note("\n");
        }
    }
  }
  tr_cbufs(vs, 0);
  if (fsa)
    tr_cbufs(fs, 4);
  char nm[40];
  tr_thumb(g_rt[0], nm);
  trace_note("  result rt0: %s\n", nm);
}

/* the GL texture can be bigger than the guest one (a texture that reads part of a bigger render target, or
   BCn stored rounded up to whole blocks), and glGetTexImage wrote past the buffer and broke the heap (BOTW
   and others crashed right after F5). glGetnTexImage takes the buffer size and refuses instead */
static int tr_teximage(GLenum tg, GLenum fmt, GLenum type, size_t cap, void* px) {
  typedef void(APIENTRY * PFN_GNTI)(GLenum, GLint, GLenum, GLenum, GLsizei, void*);
  static PFN_GNTI p;
  static int init;
  if (!init) {
    init = 1;
    p = (PFN_GNTI)backend_gl_proc("glGetnTexImage");
  }
  memset(px, 0, cap);
  if (!p || cap > 0x7FFFFFFF)
    return 0;
  while (glGetError() != GL_NO_ERROR) {
  }
  p(tg, 0, fmt, type, (GLsizei)cap, px);
  return glGetError() == GL_NO_ERROR;
}

/* small textures go through an FBO and glReadPixels, layer by layer for 3D. glGetnTexImage gave zeros with no
   error, so white exposure textures and LUTs all read 0 */
static int tr_read_small(Tex* t, u32 W, u32 H, u32 D, float* px) {
  memset(px, 0, (size_t)W * H * D * 16);
  GLuint fb = 0;
  glGenFramebuffers(1, &fb);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
  int ok = 1;
  for (u32 z = 0; z < D && ok; z++) {
    if (t->target == GL_TEXTURE_3D)
      glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t->id, 0, (GLint)z);
    else
      glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->id, 0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    if (glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      ok = 0;
      break;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, (GLsizei)W, (GLsizei)H, GL_RGBA, GL_FLOAT, px + (size_t)z * W * H * 4);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  glDeleteFramebuffers(1, &fb);
  state_dirty();
  mb_reset();
  return ok;
}

static void trace_frame(void) {
  if (g_tr_on) {
    trace_note("==== end of frame. textures used: %d ====\n", g_tr_ntex);
    for (int i = 0; i < g_tr_ntex; i++) {
      Tex* t = g_tr_tex[i];
      trace_note("tex #%d %llx %ux%ux%u fmt=%x target=%x levels=%u rt=%d\n", i, (unsigned long long)t->gva,
                 t->w, t->h, t->d, t->fkey, t->target, t->levels, t->is_rt);
      /* cubemaps and arrays: mean and max of every mip. a level left black (or NaN) shows up here, frontiers
         lights everything from a 128x128 sky cubemap and its shadow cascades are an array */
      if (!t->f.is_int && !t->f.compressed &&
          (t->target == GL_TEXTURE_CUBE_MAP || t->target == GL_TEXTURE_CUBE_MAP_ARRAY ||
           t->target == GL_TEXTURE_2D_ARRAY) &&
          (u64)TW(t) * TH(t) * t->d <= 1024 * 1024 * 4) {
        glBindTexture(t->target, t->id);
        GLint ml = 0;
        glGetTexParameteriv(t->target, GL_TEXTURE_MAX_LEVEL, &ml);
        for (u32 l = 0; l < t->levels && l < 16; l++) {
          u32 w = TW(t) >> l, h = TH(t) >> l;
          if (!w)
            w = 1;
          if (!h)
            h = 1;
          u32 nl = t->target == GL_TEXTURE_CUBE_MAP ? 6 : t->d;
          size_t n = (size_t)w * h * nl;
          float* px = malloc(n * 16);
          if (!px)
            break;
          if (t->f.depth) {
            glGetTexImage(t->target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X : t->target,
                          (GLint)l, GL_DEPTH_COMPONENT, GL_FLOAT, px);
            for (size_t k = n; k-- > 0;) {
              float v = px[k];
              px[k * 4] = v;
              px[k * 4 + 1] = v;
              px[k * 4 + 2] = v;
              px[k * 4 + 3] = 1;
            }
            if (t->target == GL_TEXTURE_CUBE_MAP)
              n /= 6;
          } else if (t->target == GL_TEXTURE_CUBE_MAP) {
            n /= 6;
            glGetTexImage(GL_TEXTURE_CUBE_MAP_POSITIVE_X, (GLint)l, GL_RGBA, GL_FLOAT, px);
          } else
            glGetTexImage(t->target, (GLint)l, GL_RGBA, GL_FLOAT, px);
          double m[3] = { 0 };
          float mx = 0;
          u32 nan = 0;
          for (size_t k = 0; k < n; k++)
            for (int c = 0; c < 3; c++) {
              float v = px[k * 4 + c];
              if (v != v) {
                nan++;
                continue;
              }
              m[c] += v;
              if (v > mx)
                mx = v;
            }
          trace_note("   mip %u%s: mean=(%.4g,%.4g,%.4g) max=%.4g%s\n", l,
                     (int)l > ml ? " (past max level)" : "", m[0] / n, m[1] / n, m[2] / n, mx,
                     nan ? " NaN" : "");
          if (t->target == GL_TEXTURE_2D_ARRAY && l == 0 && nl <= 8) {
            size_t per = (size_t)w * h; /* per layer: one shadow cascade each */
            for (u32 y = 0; y < nl; y++) {
              double s = 0;
              float lo = 1e30f, hi = -1e30f;
              for (size_t k = 0; k < per; k++) {
                float v = px[(y * per + k) * 4];
                s += v;
                if (v < lo)
                  lo = v;
                if (v > hi)
                  hi = v;
              }
              trace_note("     layer %u: mean=%.4g min=%.4g max=%.4g\n", y, s / per, lo, hi);
            }
          }
          free(px);
        }
        mb_reset();
      }
      if (!t->f.depth && !t->f.is_int && !t->f.compressed && (u64)t->w * t->h * t->d <= 4096 &&
          (t->target == GL_TEXTURE_2D || t->target == GL_TEXTURE_3D)) {
        /* small textures (exposure, LUTs): first texel + average */
        u32 W = TW(t), H = TH(t), D = t->target == GL_TEXTURE_3D ? t->d : 1;
        float* px = malloc((size_t)W * H * D * 16);
        if (px && !tr_read_small(t, W, H, D, px)) {
          free(px);
          px = NULL;
          trace_note("   (not read: the driver refused it as a framebuffer)\n");
        }
        if (px) {
          double m[4] = { 0 };
          for (u32 k = 0; k < W * H * D; k++)
            for (int c = 0; c < 4; c++)
              m[c] += px[k * 4 + c];
          trace_note("   texel0=(%.4g,%.4g,%.4g,%.4g) mean=(%.4g,%.4g,%.4g,%.4g)\n", px[0], px[1], px[2],
                     px[3], m[0] / (W * H * D), m[1] / (W * H * D), m[2] / (W * H * D), m[3] / (W * H * D));
          free(px);
          mb_reset();
        }
      }
      if (t->f.depth || t->f.is_int || (t->target != GL_TEXTURE_2D && t->target != GL_TEXTURE_2D_ARRAY))
        continue;
      /* GPU downsizes to max 512 and only that gets read; layer 0 for arrays */
      u32 w = TW(t), h = TH(t);
      u32 st = 1;
      while (w / st > 512 || h / st > 512)
        st *= 2;
      u32 ow = w / st ? w / st : 1, oh = h / st ? h / st : 1;
      u8* o = malloc((size_t)ow * oh * 4);
      if (!o)
        continue;
      int ok = 0;
      if (!t->f.compressed) {
        GLuint tt = 0, fb = 0;
        glGenTextures(1, &tt);
        glBindTexture(GL_TEXTURE_2D, tt);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, ow, oh);
        glGenFramebuffers(1, &fb);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
        if (t->target == GL_TEXTURE_2D_ARRAY)
          glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t->id, 0, 0);
        else
          glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->id, 0);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tt, 0);
        if (glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
            glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
          glDisable(GL_SCISSOR_TEST);
          glDisable(GL_FRAMEBUFFER_SRGB);
          glColorMaski(0, 1, 1, 1, 1);
          {
            GLenum bb = GL_COLOR_ATTACHMENT0;
            glDrawBuffers(1, &bb);
          }
          glBlitFramebuffer(0, 0, (GLint)w, (GLint)h, 0, 0, (GLint)ow, (GLint)oh, GL_COLOR_BUFFER_BIT,
                            GL_LINEAR);
          glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
          glReadBuffer(GL_COLOR_ATTACHMENT0);
          glPixelStorei(GL_PACK_ALIGNMENT, 1);
          glReadPixels(0, 0, ow, oh, GL_RGBA, GL_UNSIGNED_BYTE, o);
          ok = 1;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
        glDeleteFramebuffers(1, &fb);
        glDeleteTextures(1, &tt);
        state_dirty();
        mb_reset();
      }
      if (!ok && t->target == GL_TEXTURE_2D && (u64)w * h <= (1u << 20)) {
        u8* px = malloc((size_t)w * h * 4);
        if (px) {
          glBindTexture(GL_TEXTURE_2D, t->id);
          glPixelStorei(GL_PACK_ALIGNMENT, 1);
          if (tr_teximage(GL_TEXTURE_2D, GL_RGBA, GL_UNSIGNED_BYTE, (size_t)w * h * 4, px)) {
            for (u32 y = 0; y < oh; y++)
              for (u32 x = 0; x < ow; x++)
                memcpy(o + ((size_t)y * ow + x) * 4, px + ((size_t)y * st * w + x * st) * 4, 4);
            ok = 1;
          }
          free(px);
        }
      }
      if (ok) {
        char p[160];
        snprintf(p, sizeof p, "%s/tex%03d_%llx_%ux%u_f%x%s.ppm", g_tr_dir, i, (unsigned long long)t->gva,
                 t->w, t->h, t->fkey, t->is_rt ? "_rt" : "");
        tr_save(p, o, ow, oh);
      }
      free(o);
    }
    fclose(g_tr);
    g_tr = NULL;
    g_tr_on = 0;
    if (g_tr_cbf) {
      fclose(g_tr_cbf);
      g_tr_cbf = NULL;
    }
    LOG("trace: frame saved in %s (%d draws, %d images)\n", g_tr_dir, g_tr_n, g_tr_img);
    fflush(NULL);
  }
  {
    static int envf = -2;
    if (envf == -2) {
      const char* e = getenv("SWR_TRACE");
      envf = e ? atoi(e) : -1;
    }
    if (envf >= 0 && (int)g_frame == envf)
      g_tr_arm = 1;
  }
  if (g_tr_arm) {
    g_tr_arm = 0;
    plat_mkdir("captures");
    plat_mkdir("captures/traces");
    for (int n = 1; n < 10000; n++) {
      char p[96];
      snprintf(g_tr_dir, sizeof g_tr_dir, "captures/traces/%d", n);
      snprintf(p, sizeof p, "%s/trace.txt", g_tr_dir);
      FILE* e = fopen(p, "rb");
      if (!e)
        break;
      fclose(e);
    }
    plat_mkdir(g_tr_dir);
    {
      char p[96];
      snprintf(p, sizeof p, "%s/trace.txt", g_tr_dir);
      g_tr = fopen(p, "w");
      snprintf(p, sizeof p, "%s/cbdata.bin", g_tr_dir);
      g_tr_cbf = fopen(p, "wb");
    }
    g_tr_cbpos = 0;
    memset(g_tr_cbh, 0, sizeof g_tr_cbh);
    g_tr_on = g_tr != NULL;
    g_tr_n = 0;
    g_tr_img = 0;
    g_tr_ntex = 0;
    g_tr_nsh = 0;
    g_tr_gen++;
    {
      const char* v = (const char*)glGetString(GL_VENDOR);
      const char* r = (const char*)glGetString(GL_RENDERER);
      const char* x = (const char*)glGetString(GL_VERSION);
      trace_note("runtime %s, GL: %s / %s / %s, render scale %.2f, frame %u\n", g_runtime_version,
                 v ? v : "?", r ? r : "?", x ? x : "?", g_draw_scale, g_frame);
    }
    for (int k = 0; k < TEXH; k++)
      for (Tex* t = texh[k]; t; t = t->next)
        t->tr_last = 0;
    LOG("trace: recording the next frame into %s...\n", g_tr_dir);
  }
}

static void lsfg_pump(void);
static int g_lfn;
void cs_flush_pending(void);

static u32 gs_vertices_for_topology(u32 topology) {
  switch (topology) {
    case 0:
      return 1;
    case 1:
    case 2:
    case 3:
      return 2;
    case 10:
    case 11:
      return 4;
    case 12:
    case 13:
      return 6;
    default:
      return 3;
  }
}

/* fps_target 30 / 20: the game still runs 60 steps a second (normal speed) but only every 2nd / 3rd frame
   gets drawn and shown. compute, copies and clears still run, so the game's state on the gpu stays right */
int g_opt_frame_skip;
static int g_skip_frame;
/* fps_limit=30: every other image is skipped too, the game keeps its 60 steps a second */
static int frame_skip_count(void) {
  int n = g_opt_frame_skip;
  if (g_opt_fps == 30 && n < 1)
    n = 1;
  return n;
}

void r3d_draw_gl(GpuChannel* ch, int indexed, u32 topology, u32 first, u32 count, u32 base_vertex,
                 u32 base_instance, u32 instances) {
  if (!swr_render_enabled(ch->r3d)) {
    static int said;
    if (said < 4) {
      said++;
      u32* q = ch->r3d;
      LOG("gpu: draw skipped by render enable (modes %u/%u, override %u)\n",
          q[M3D_SET_GLOBAL_RENDER_ENABLE_C] & 7, q[M3D_SET_RENDER_ENABLE_C] & 7,
          q[M3D_SET_RENDER_ENABLE_OVERRIDE] & 3);
    }
    return;
  }
  if (g_cb_owner != (int)ch->id)
    cb_switch(ch);
  u32* r = ch->r3d;
  g_draws++;
  if (g_skip_frame)
    return;
  if (g_lfn && !(g_draws & 15))
    lsfg_pump(); /* push pending generated frames out on time even mid-frame */
  if (!count)
    return;
  /* shaders */
  u64 code = ((u64)r[M3D_SET_PROGRAM_REGION_A] << 32) | r[M3D_SET_PROGRAM_REGION_B];
  Sh* vs = NULL;
  Sh* gs = NULL;
  Sh* fs = NULL;
  u32 attr_int = 0, attr_sint = 0;
  for (int i = 0; i < 32; i++) {
    u32 a = r[M3D_SET_VERTEX_ATTRIBUTE_A(i)];
    u32 ty = (a >> 27) & 7;
    if (ty == 3 || ty == 4) {
      attr_int |= 1u << i;
      if (ty == 3)
        attr_sint |= 1u << i;
    }
  }
  /* stage slots: 0 VertexA, 1 VertexB, 2 TessCtrl, 3 TessEval, 4 Geometry, 5 Fragment. VertexB is always on
     even with the enable bit clear (NVN doesn't set it) */
  g_last_r3d = r;
  g_gs_input_vertices = gs_vertices_for_topology(topology);
  for (int i = 1; i < 6; i += 4) {
    u32 cfg = r[M3D_SET_PIPELINE_SHADER(i)];
    if (i != 1 && !(cfg & 1))
      continue;
    u64 addr = code + r[M3D_SET_PIPELINE_PROGRAM(i)];
    if (i == 1)
      TM(TM_SH, vs = shader_get(addr, ST_VS, attr_int, attr_sint));
    else {
      g_fsk_tex_ns = 0;
      TM(TM_SH, fs = fs_get_keyed(ch, addr));
      g_tm[TM_SH] -= g_fsk_tex_ns;
      g_tm[TM_TEX] += g_fsk_tex_ns;
    }
  }
  int gs_on = (r[M3D_SET_PIPELINE_SHADER(4)] & 1) != 0;
  if (gs_on && g_sep > 0)
    TM(TM_SH, gs = shader_get(code + r[M3D_SET_PIPELINE_PROGRAM(4)], ST_GS, 0, 0));
  if ((r[M3D_SET_PIPELINE_SHADER(2)] | r[M3D_SET_PIPELINE_SHADER(3)]) & 1 ||
      (gs_on && g_sep <= 0)) { /* tessellation is not translated; geometry needs separable programs */
    static u64 gseen[16];
    static int ng;
    u64 ga = code + r[M3D_SET_PIPELINE_PROGRAM(4)];
    int k = 0;
    for (; k < ng; k++)
      if (gseen[k] == ga)
        break;
    if (k == ng && ng < 16) {
      gseen[ng++] = ga;
      LOG("gpu: draw uses unsupported stages:%s%s%s (gs at %llx, rt0 %ux%u layers %u 3d %u) - drawn without "
          "them\n",
          (r[M3D_SET_PIPELINE_SHADER(2)] & 1) ? " TessCtrl" : "",
          (r[M3D_SET_PIPELINE_SHADER(3)] & 1) ? " TessEval" : "",
          (r[M3D_SET_PIPELINE_SHADER(4)] & 1) ? " Geometry" : "", (unsigned long long)ga,
          r[M3D_SET_COLOR_TARGET_WIDTH(0)], r[M3D_SET_COLOR_TARGET_HEIGHT(0)],
          r[M3D_SET_COLOR_TARGET_THIRD_DIMENSION(0)] & 0xFFFF, (r[M3D_SET_COLOR_TARGET_MEMORY(0)] >> 16) & 1);
      if (gs_on && g_sep <= 0) {
        plat_mkdir("captures");
        char fp[160];
        snprintf(fp, sizeof fp, "captures/gs_%02d.bin", ng);
        u8* b = malloc(0x8000);
        if (b) {
          gmem_read(ga, b, 0x8000);
          FILE* f = fopen(fp, "wb");
          if (f) {
            fwrite(b, 1, 0x8000, f);
            fclose(f);
          }
          free(b);
        }
      }
    }
    trace_note("WARNING: unsupported stages enabled (tess/geometry)\n");
  }
  if (vs && !fs) { /* depth-only passes: use an empty FS */
    static Sh nullfs;
    static char nsrc[64];
    if (!nullfs.gl && !nullfs.failed) {
      char e[512];
      snprintf(nsrc, sizeof nsrc, "#version %d core\nvoid main(){}\n", g_glsl_version);
      nullfs.stage = ST_FS;
      nullfs.hash = 0x4E554C4C46530001ull;
      nullfs.src = nsrc;
      nullfs.gl = compile(GL_FRAGMENT_SHADER, nsrc, e, sizeof e);
      if (!nullfs.gl)
        nullfs.failed = 1;
    }
    fs = &nullfs;
  }
  if (!vs || !fs) {
    st_noshader++;
    trace_note("DRAW SKIPPED: no shader\n");
    return;
  }
  if (vs->failed || fs->failed || (gs && gs->failed)) {
    st_shfail++;
    trace_note("DRAW SKIPPED: failed shader vs=%016llx(%d) gs=%016llx(%d) fs=%016llx(%d)\n",
               (unsigned long long)vs->hash, vs->failed, (unsigned long long)(gs ? gs->hash : 0),
               gs ? gs->failed : 0, (unsigned long long)fs->hash, fs->failed);
    return;
  }
  Prog* p = NULL;
  GLuint vpp = 0, gsp = 0, atp = 0;
  GLint vpl = -1, glp = -1, atl = -1;
  /* draws into tables (3D/array RTs, or <= 64x64) usually happen once at level load. skipping one while its
     shader compiles leaves the table empty, so the compile gets waited on here (one hitch) */
  int must_wait = 0;
  {
    u32 ctl = r[M3D_SET_CT_SELECT];
    if ((ctl & 15) >= 1) {
      u32* q = &r[M3D_SET_COLOR_TARGET_A(((ctl >> 4) & 7))];
      if (q[0] | q[1]) {
        if (((q[5] >> 16) & 1) || (q[6] & 0xFFFF) > 1 || (q[2] && q[3] && q[2] <= 128 && q[3] <= 128))
          must_wait = 1;
      }
    }
  }
  if (must_wait && g_sep > 0) {
    u64 t0 = plat_ns();
    while ((!sh_sep_ready(vs) || (gs && !sh_sep_ready(gs)) || !sh_sep_ready(fs)) &&
           plat_ns() - t0 < 3000000000ull)
      plat_sleep_ns(500000);
    st_waited++;
  }
  if (g_sep > 0) {
    int rv, rg = 1, rf;
    TM(TM_SHREADY, (rv = sh_sep_ready(vs), rg = gs ? sh_sep_ready(gs) : 1, rf = sh_sep_ready(fs)));
    if (!rv || !rg || !rf) {
      st_compiling++;
      trace_note("DRAW SKIPPED: compiling\n");
      return;
    }
    if (!vs->sp || (gs && !gs->sp) || !fs->sp) {
      st_noprog++;
      trace_note("DRAW SKIPPED: shader without program vs=%016llx gs=%016llx fs=%016llx\n",
                 (unsigned long long)vs->hash, (unsigned long long)(gs ? gs->hash : 0),
                 (unsigned long long)fs->hash);
      return;
    }
    vpp = vs->sp;
    vpl = vs->uloc;
    if (gs) {
      gsp = gs->sp;
      glp = gs->uloc;
    }
    atp = fs->sp;
    atl = fs->uloc;
  } else {
    p = program_get(vs, fs);
    if (must_wait) {
      u64 t0 = plat_ns();
      while (!program_ready(p) && plat_ns() - t0 < 3000000000ull)
        plat_sleep_ns(500000);
      st_waited++;
    }
    if (!program_ready(p)) {
      st_compiling++;
      trace_note("DRAW SKIPPED: compiling\n");
      return;
    }
    vpp = atp = p->p;
    vpl = p->vp_loc;
    atl = p->at_loc;
    if (!p->p) {
      st_noprog++;
      {
        static int said;
        if (said < 5) {
          said++;
          LOG("gpu: program not linked vs=%016llx fs=%016llx active stages:%s%s%s%s%s%s\n",
              (unsigned long long)vs->hash, (unsigned long long)fs->hash,
              (r[M3D_SET_PIPELINE_SHADER(0)] & 1) ? " VertexA" : "",
              (r[M3D_SET_PIPELINE_SHADER(1)] & 1) ? " VertexB" : "",
              (r[M3D_SET_PIPELINE_SHADER(2)] & 1) ? " TessCtrl" : "",
              (r[M3D_SET_PIPELINE_SHADER(3)] & 1) ? " TessEval" : "",
              (r[M3D_SET_PIPELINE_SHADER(4)] & 1) ? " Geometry" : "",
              (r[M3D_SET_PIPELINE_SHADER(5)] & 1) ? " Fragment" : "");
        }
      }
      trace_note("DRAW SKIPPED: link failed vs=%016llx fs=%016llx\n", (unsigned long long)vs->hash,
                 (unsigned long long)fs->hash);
      return;
    }
  }
  g_draw_layered = vs->si.writes_layer || (gs && gs->si.writes_layer);
  TM(TM_STATE, bind_framebuffer(ch));
  if (g_opt_diag)
    rt_note_writer(ch, fs, code);
  if (g_nrt && g_rt[0]) {
    g_last_cw = g_rt[0]->w;
    g_last_ch = g_rt[0]->h;
  }
  if (!g_opt_shadows && !g_nrt && g_zt && (g_zt->w != g_last_cw || g_zt->h != g_last_ch)) {
    trace_note("DRAW SKIPPED: shadow\n");
    /* ...and clear the map to far once a frame so it reads as fully lit and not black. far is 0 with
       reversed Z (GREATER/GEQUAL test): sonic frontiers' shadow maps cleared to 1.0 put the whole world in
       shadow */
    {
      if (g_zt->skipclr != g_frames + 1) {
        g_zt->skipclr = g_frames + 1;
        GLenum zf = r[M3D_SET_DEPTH_TEST] ? cmp_func(r[M3D_SET_DEPTH_FUNC]) : GL_LESS;
        float fz = (zf == GL_GREATER || zf == GL_GEQUAL) ? 0.0f : 1.0f;
        static PFNGLCLEARTEXIMAGEPROC p_cz;
        if (!p_cz)
          p_cz = (PFNGLCLEARTEXIMAGEPROC)backend_gl_proc("glClearTexImage");
        if (p_cz) {
          if (g_zt->f.fmt == GL_DEPTH_STENCIL) {
            struct {
              float d;
              u32 s;
            } ds = { fz, 0 };
            p_cz(g_zt->id, 0, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, &ds);
          } else
            p_cz(g_zt->id, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &fz);
          g_zt->wgen++;
        }
      }
    }
    return;
  }
  if (!g_nrt && !g_zt) {
    st_nort++;
    trace_note("DRAW SKIPPED: no target\n");
    return;
  }
  st_drawn++;
  wd_note(vs->hash, fs->hash);
  if (g_sep > 0) {
    if (!g_pipe_on) {
      glUseProgram(0);
      p_bpp(g_pipe);
      g_pipe_on = 1;
    }
    if (g_pipe_vs != vpp) {
      p_ups(g_pipe, 0x00000001 /* VERTEX_SHADER_BIT */, vpp);
      g_pipe_vs = vpp;
    }
    if (g_pipe_gs != gsp) {
      p_ups(g_pipe, 0x00000004 /* GEOMETRY_SHADER_BIT */, gsp);
      g_pipe_gs = gsp;
    }
    if (g_pipe_fs != atp) {
      p_ups(g_pipe, 0x00000002 /* FRAGMENT_SHADER_BIT */, atp);
      g_pipe_fs = atp;
    }
  } else
    glUseProgram(p->p);
  TM(TM_STATE, apply_state(ch));
  {
    float vt[2];
    memcpy(vt, &r[M3D_SET_VIEWPORT_SCALE_X(0)], 8);
    float fl[4] = { (vt[1] < 0) != (origin_flip_h(r) != 0) ? -1.f : 1.f,
                    p_clip ? 0.f : (float)(r[M3D_SET_VIEWPORT_Z_CLIP] & 1), 0, 0 };
    if (vpl >= 0) {
      if (g_sep > 0) {
        if (!vs->lu_ok || memcmp(vs->lu, fl, 16)) {
          memcpy(vs->lu, fl, 16);
          vs->lu_ok = 1;
          glProgramUniform4fv(vpp, vpl, 1, fl);
        }
      } else
        glProgramUniform4fv(vpp, vpl, 1, fl);
    }
    if (glp >= 0 && gs && (!gs->lu_ok || memcmp(gs->lu, fl, 16))) {
      memcpy(gs->lu, fl, 16);
      gs->lu_ok = 1;
      glProgramUniform4fv(gsp, glp, 1, fl);
    }
  }
  if (atl >= 0) { /* alpha test: 0x4BB enable, 0x4C4 ref, 0x4C5 func (GL 0x200.. or D3D 1..8) */
    u32 fn = r[M3D_SET_ALPHA_FUNC];
    int f = fn >= 0x200 && fn <= 0x207 ? (int)(fn - 0x200) : fn >= 1 && fn <= 8 ? (int)fn - 1 : 7;
    float ref;
    memcpy(&ref, &r[M3D_SET_ALPHA_REF], 4);
    float at[4] = { (r[M3D_SET_ALPHA_TEST] & 1) ? 1.f : 0.f, (float)f, ref, 0 };
    memcpy(g_last_at, at, 16);
    if (g_sep > 0) {
      if (!fs->lu_ok || memcmp(fs->lu, at, 16)) {
        memcpy(fs->lu, at, 16);
        fs->lu_ok = 1;
        glProgramUniform4fv(atp, atl, 1, at);
      }
    } else
      glProgramUniform4fv(atp, atl, 1, at);
  }
  TM(TM_CB, (upload_cbufs(0, vs), gs ? upload_cbufs(3, gs) : (void)0, upload_cbufs(4, fs)));
  g_ngw = 0;
  TM(TM_GB, (bind_gbufs(0, vs), gs ? bind_gbufs(3, gs) : (void)0, bind_gbufs(4, fs)));
  int fs_imgs = 0;
  TM(TM_TEX, (bind_textures(ch, 0, vs), gs ? bind_textures(ch, 3, gs) : (void)0, bind_textures(ch, 4, fs),
              fs_imgs = bind_images(ch, fs)));
  /* vertex attribs */
  u64 tb0_ = plat_ns();
  glBindVertexArray(g_vao);
  u32 used = vs->si.in_mask;
  /* attrib state cache for g_vao */
  static u32 va_en;
  static u32 va_key[16][8];
  static int va_const[16];
  if (g_va_inval) {
    g_va_inval = 0;
    memset(va_key, 0, sizeof va_key);
  }
#define VA_OFF(i_)                                                                                           \
  do {                                                                                                       \
    if (va_en & (1u << (i_))) {                                                                              \
      glDisableVertexAttribArray(i_);                                                                        \
      va_en &= ~(1u << (i_));                                                                                \
    }                                                                                                        \
  } while (0)
  for (int i = 0; i < 16; i++) {
    if (!(used & (1u << i))) {
      VA_OFF(i);
      continue;
    }
    u32 a = r[M3D_SET_VERTEX_ATTRIBUTE_A(i)];
    u32 buf = a & 31;
    int constant = (a >> 6) & 1;
    u32 off = (a >> 7) & 0x3FFF;
    u32 size = (a >> 21) & 0x3F, ty = (a >> 27) & 7;
    int bgra = (a >> 31) & 1;
    u32* va = &r[M3D_SET_VERTEX_STREAM_A_FORMAT(buf)];
    if (constant || !(va[0] & 0x1000)) {
      VA_OFF(i);
      if (!va_const[i]) {
        glVertexAttrib4f(i, 0, 0, 0, 1);
        va_const[i] = 1;
      }
      continue;
    }
    u64 start = ((u64)va[1] << 32) | va[2];
    u64 lim = ((u64)r[M3D_SET_VERTEX_STREAM_LIMIT_A_A(buf)] << 32) | r[M3D_SET_VERTEX_STREAM_LIMIT_A_B(buf)];
    u32 stride = va[0] & 0xFFF;
    u64 len = lim >= start ? lim - start + 1 : 0;
    if (len > 64u << 20)
      len = 64u << 20;
    if (!len) {
      VA_OFF(i);
      continue;
    }
    GLuint vbid = buf_cached(GL_ARRAY_BUFFER, start, len);
    u32 cnt = attr_count(size), bits = attr_bits(size);
    GLenum gt;
    GLboolean norm = ty == 1 || ty == 2;
    if (size == 0x30)
      gt = ty == 1 ? GL_INT_2_10_10_10_REV : GL_UNSIGNED_INT_2_10_10_10_REV;
    else if (size == 0x31)
      gt = GL_UNSIGNED_INT_10F_11F_11F_REV;
    else if (ty == 7)
      gt = bits == 32 ? GL_FLOAT : GL_HALF_FLOAT;
    else if (ty == 1 || ty == 3 || ty == 6)
      gt = bits == 32 ? GL_INT : bits == 16 ? GL_SHORT : GL_BYTE;
    else
      gt = bits == 32 ? GL_UNSIGNED_INT : bits == 16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE;
    GLint gcnt = (bgra && cnt == 4) ? GL_BGRA : (GLint)cnt;
    if (gcnt == GL_BGRA)
      norm = GL_TRUE;
    u32 div = r[M3D_SET_VERTEX_STREAM_INSTANCE_A(buf)] ? (va[3] ? va[3] : 1) : 0;
    u32 key[8] = { vbid, (u32)gcnt, gt, (u32)norm | ((ty == 3 || ty == 4) ? 2u : 0u), stride, off, div, cnt };
    if (!(va_en & (1u << i))) {
      glEnableVertexAttribArray(i);
      va_en |= 1u << i;
    }
    va_const[i] = 0;
    if (memcmp(va_key[i], key, sizeof key)) {
      memcpy(va_key[i], key, sizeof key);
      if (ty == 3 || ty == 4)
        glVertexAttribIPointer(i, cnt, gt, stride, (void*)(size_t)off);
      else
        glVertexAttribPointer(i, gcnt, gt, norm, stride, (void*)(size_t)off);
      glVertexAttribDivisor(i, div);
    }
  }
  g_tm[TM_BUF] += plat_ns() - tb0_;
  tb0_ = plat_ns();
  /* layered draw (3D LUTs, cube faces) without gl_Layer in the VS: one pass per layer and the VS drops the
     vertices of the other layers */
  int nlay = 1;
  if (g_draw_layered && !g_vs_layer_ext && vpl >= 0)
    for (int i = 0; i < g_nrt; i++)
      if (g_rt[i] && g_rt[i]->vol && (int)g_rt[i]->vol->d > nlay)
        nlay = (int)g_rt[i]->vol->d;
  for (int L_ = 0; L_ < nlay; L_++) {
    if (nlay > 1) {
      for (int i = 0; i < g_nrt; i++)
        if (g_rt[i] && g_rt[i]->vol && L_ < (int)g_rt[i]->vol->d)
          glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, g_rt[i]->vol->id, 0, L_);
      float vt[2];
      memcpy(vt, &r[M3D_SET_VIEWPORT_SCALE_X(0)], 8);
      float fl[4] = { (vt[1] < 0) != (origin_flip_h(r) != 0) ? -1.f : 1.f,
                      p_clip ? 0.f : (float)(r[M3D_SET_VIEWPORT_Z_CLIP] & 1), (float)L_, 0 };
      glProgramUniform4fv(vpp, vpl, 1, fl);
      vs->lu_ok = 0;
      g_fb_sig_ok = 0;
      if (atl >= 0) {
        float a4[4];
        memcpy(a4, g_last_at, 16);
        a4[3] = (float)L_;
        glProgramUniform4fv(atp, atl, 1, a4);
        fs->lu_ok = 0;
      }
    }
    GLenum mode = topo(topology);
    if (topology == 7 || topology == 8 || topology == 9) {
      mode = GL_TRIANGLE_FAN;
      if (topology == 7)
        mode = GL_TRIANGLES;
      if (topology == 8)
        mode = GL_TRIANGLE_STRIP;
    } /* quad strip = tri strip */
    if (indexed) {
      u32 fmt = r[M3D_SET_INDEX_BUFFER_E];
      u32 isz = fmt == 0 ? 1 : fmt == 1 ? 2 : 4;
      u64 ia = ((u64)r[M3D_SET_INDEX_BUFFER_A] << 32) | r[M3D_SET_INDEX_BUFFER_B];
      u64 ilen = ((u64)first + count) * isz;
      u8* src = NULL; /* 64-bit: first+count can wrap */
      if (topology == 7) {
        src = gmem_ptr(ia, ilen);
        if (!src) {
          if (g_stage_cap < ilen) {
            u8* nb = realloc(g_stage_buf, ilen);
            if (!nb)
              return;
            g_stage_buf = nb;
            g_stage_cap = ilen;
          }
          gmem_read(ia, g_stage_buf, ilen);
          src = g_stage_buf;
        }
      }
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibuf);
      GLenum it = isz == 1 ? GL_UNSIGNED_BYTE : isz == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
      if (topology == 7) { /* quads -> tris */
        u32 nq = count / 4;
        u32* idx = malloc((size_t)nq * 6 * 4);
        if (!idx)
          return;
        for (u32 k = 0; k < nq; k++) {
          u32 v[4];
          for (int j = 0; j < 4; j++) {
            u64 o = ((u64)first + (u64)k * 4 + j) * isz;
            v[j] = isz == 1 ? src[o] : isz == 2 ? *(u16*)(src + o) : *(u32*)(src + o);
          }
          u32 t6[6] = { v[0], v[1], v[2], v[0], v[2], v[3] };
          memcpy(idx + k * 6, t6, 24);
        }
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)nq * 24, idx, GL_STREAM_DRAW);
        free(idx);
        glDrawElementsInstancedBaseVertexBaseInstance(GL_TRIANGLES, nq * 6, GL_UNSIGNED_INT, 0, instances,
                                                      (GLint)base_vertex, base_instance);
      } else {
        buf_cached(GL_ELEMENT_ARRAY_BUFFER, ia + (u64)first * isz,
                   (u64)count * isz); /* just this draw's range */
        glDrawElementsInstancedBaseVertexBaseInstance(mode, count, it, (void*)0, instances,
                                                      (GLint)base_vertex, base_instance);
      }
    } else {
      if (topology == 7) {
        u32 nq = count / 4;
        u32* idx = malloc((size_t)nq * 24 + 4);
        for (u32 k = 0; k < nq; k++) {
          u32 b = first + k * 4;
          u32 t6[6] = { b, b + 1, b + 2, b, b + 2, b + 3 };
          memcpy(idx + k * 6, t6, 24);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibuf);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)nq * 24, idx, GL_STREAM_DRAW);
        free(idx);
        glDrawElementsInstancedBaseVertexBaseInstance(GL_TRIANGLES, nq * 6, GL_UNSIGNED_INT, 0, instances, 0,
                                                      base_instance);
      } else
        glDrawArraysInstancedBaseInstance(mode, first, count, instances, base_instance);
    }
    if (fs_imgs)
      glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                      GL_FRAMEBUFFER_BARRIER_BIT); /* later draws read what SUST wrote */
  }
  gbuf_writeback();
  if (nlay > 1) {
    static int said;
    if (!said) {
      said = 1;
      LOG("gpu: layered draw without VS layer support: drawn layer by layer (%d layers)\n", nlay);
    }
  }
  g_tm[TM_DRAW] += plat_ns() - tb0_;
  rt_hist_note(ch, vs, fs, code + r[M3D_SET_PIPELINE_PROGRAM(1)],
               (r[M3D_SET_PIPELINE_SHADER(5)] & 1) ? code + r[M3D_SET_PIPELINE_PROGRAM(5)] : 0, count);
  tr_draw(ch, vs, fs, code + r[M3D_SET_PIPELINE_PROGRAM(1)],
          (r[M3D_SET_PIPELINE_SHADER(5)] & 1) ? code + r[M3D_SET_PIPELINE_PROGRAM(5)] : 0, indexed, topology,
          count, instances);
}

void r3d_clear_gl(GpuChannel* ch, u32 v) {
  if (!swr_render_enabled(ch->r3d))
    return;
  state_dirty();
  g_tmap_gen++;
  if (g_cb_owner != (int)ch->id)
    cb_switch(ch);
  u32* r = ch->r3d;
  st_clears++;
  u32 rt = (v >> 6) & 15;
  g_clear_layer = (int)((v >> 10) & 0x7FF);
  bind_framebuffer(ch);
  g_clear_layer = -1;
  /* NVB197 SET_CLEAR_SURFACE_CONTROL: bit4 clear rect, bit8 scissor0, bit12 viewport clip0. each one is its
     own limit */
  u32 cxs = 0xFFFF0000u, cys = 0xFFFF0000u;
  int crect = 0;
  if (r[M3D_SET_CLEAR_SURFACE_CONTROL] & 0x10) {
    cxs = r[M3D_SET_CLEAR_RECT_HORIZONTAL];
    cys = r[M3D_SET_CLEAR_RECT_VERTICAL];
    crect = 1;
  }
  if ((r[M3D_SET_CLEAR_SURFACE_CONTROL] & 0x100) && (r[M3D_SET_SCISSOR_ENABLE(0)] & 1)) {
    u32 sx = r[M3D_SET_SCISSOR_HORIZONTAL(0)], sy = r[M3D_SET_SCISSOR_VERTICAL(0)];
    u32 x0 = sx & 0xffff, x1 = sx >> 16, y0 = sy & 0xffff, y1 = sy >> 16;
    if (x0 < (cxs & 0xffff))
      x0 = cxs & 0xffff;
    if (x1 > (cxs >> 16))
      x1 = cxs >> 16;
    if (y0 < (cys & 0xffff))
      y0 = cys & 0xffff;
    if (y1 > (cys >> 16))
      y1 = cys >> 16;
    if (x1 < x0)
      x1 = x0;
    if (y1 < y0)
      y1 = y0;
    cxs = x0 | (x1 << 16);
    cys = y0 | (y1 << 16);
    crect = 1;
  }
  if (r[M3D_SET_CLEAR_SURFACE_CONTROL] & 0x1000) {
    u32 vx = r[M3D_SET_VIEWPORT_CLIP_HORIZONTAL(0)], vy = r[M3D_SET_VIEWPORT_CLIP_VERTICAL(0)];
    u32 x0 = vx & 0xffff, x1 = x0 + (vx >> 16), y0 = vy & 0xffff, y1 = y0 + (vy >> 16);
    if (x0 < (cxs & 0xffff))
      x0 = cxs & 0xffff;
    if (x1 > (cxs >> 16))
      x1 = cxs >> 16;
    if (y0 < (cys & 0xffff))
      y0 = cys & 0xffff;
    if (y1 > (cys >> 16))
      y1 = cys >> 16;
    if (x1 < x0)
      x1 = x0;
    if (y1 < y0)
      y1 = y0;
    cxs = x0 | (x1 << 16);
    cys = y0 | (y1 << 16);
    crect = 1;
  }
  if (crect) {
    u32 xs = cxs, ys = origin_scissor_y(cys, origin_flip_h(r));
    glEnable(GL_SCISSOR_TEST);
    glScissorIndexed(0, (GLint)((xs & 0xFFFF) * g_draw_scale), (GLint)((ys & 0xFFFF) * g_draw_scale),
                     (GLsizei)(((xs >> 16) - (xs & 0xFFFF)) * g_draw_scale + 0.5f),
                     (GLsizei)(((ys >> 16) - (ys & 0xFFFF)) * g_draw_scale + 0.5f));
  } else
    glDisable(GL_SCISSOR_TEST);
  if (v & 0x3C) {
    Tex* t = rt < 8 ? g_rt[rt] : NULL;
    if (!t && rt < 8) { /* the clear targets an RT that isn't bound (kirby does this), so clear the texture
                           directly */
      u32* q = &r[M3D_SET_COLOR_TARGET_A(rt)];
      u64 a = ((u64)q[0] << 32) | q[1];
      if (a && q[2] && q[3] && q[4]) {
        Tex* ct = rt_texture(a, q[2], q[3], q[4], q[5], 0);
        static PFNGLCLEARTEXIMAGEPROC p_cti;
        if (!p_cti)
          p_cti = (PFNGLCLEARTEXIMAGEPROC)backend_gl_proc("glClearTexImage");
        if (ct && p_cti && !ct->f.depth) {
          float cc[4];
          memcpy(cc, &r[M3D_SET_COLOR_CLEAR_VALUE(0)], 16);
          if (ct->f.is_int) {
            GLuint ui[4] = { (GLuint)cc[0], (GLuint)cc[1], (GLuint)cc[2], (GLuint)cc[3] };
            p_cti(ct->id, 0, ct->f.fmt, GL_UNSIGNED_INT, ui);
          } else
            p_cti(ct->id, 0, GL_RGBA, GL_FLOAT, cc);
          ct->wgen++;
          static int said;
          if (!said) {
            said = 1;
            LOG("gpu: clear of a RT outside the active list: cleared directly\n");
          }
        }
      }
    }
    /* single float RT with color + depth (+stencil): one glClear so the driver can fast clear it all at once
     */
    if (t && rt == 0 && g_nrt == 1 && !t->f.is_int && (v & 0x3C) == 0x3C && (v & 1) && g_zt) {
      float cc[4], dz;
      memcpy(cc, &r[M3D_SET_COLOR_CLEAR_VALUE(0)], 16);
      memcpy(&dz, &r[M3D_SET_Z_CLEAR_VALUE], 4);
      glColorMaski(0, 1, 1, 1, 1);
      glClearColor(cc[0], cc[1], cc[2], cc[3]);
      glDepthMask(GL_TRUE);
      glClearDepth((double)dz);
      GLbitfield m = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT;
      if ((v & 2) && g_zt->f.fmt == GL_DEPTH_STENCIL) {
        glStencilMaskSeparate(GL_FRONT_AND_BACK, 0xFF);
        glClearStencil((GLint)r[M3D_SET_STENCIL_CLEAR_VALUE]);
        m |= GL_STENCIL_BUFFER_BIT;
      }
      glClear(m);
      v &= ~3u;
      t = NULL;
    }
    if (t) {
      glColorMaski(rt, (v >> 2) & 1, (v >> 3) & 1, (v >> 4) & 1, (v >> 5) & 1);
      float cc[4];
      memcpy(cc, &r[M3D_SET_COLOR_CLEAR_VALUE(0)], 16);
      if (t->f.is_int && ifmt_signed(t->f.ifmt)) {
        GLint si[4] = { (GLint)cc[0], (GLint)cc[1], (GLint)cc[2], (GLint)cc[3] };
        glClearBufferiv(GL_COLOR, rt, si);
      } else if (t->f.is_int) {
        GLuint ui[4] = { (GLuint)cc[0], (GLuint)cc[1], (GLuint)cc[2], (GLuint)cc[3] };
        glClearBufferuiv(GL_COLOR, rt, ui);
      } else
        glClearBufferfv(GL_COLOR, rt, cc);
    }
  }
  if (g_tr_on && g_tr_n < 6000) {
    g_tr_n++;
    float cc[4];
    memcpy(cc, &r[M3D_SET_COLOR_CLEAR_VALUE(0)], 16);
    char nm[40];
    Tex* t = rt < 8 ? g_rt[rt] : NULL;
    {
      float dz;
      memcpy(&dz, &r[M3D_SET_Z_CLEAR_VALUE], 4);
      trace_note("#%d CLEAR rt%u %llx mask=%x color=(%.2f,%.2f,%.2f,%.2f) depth=%.9g z=%llx ch=%u layer=%u "
                 "flags=%x rect=%s x=%x y=%x rtctl=%x\n",
                 g_tr_n, rt, (unsigned long long)(t ? t->gva : 0), v & 0x3F, cc[0], cc[1], cc[2], cc[3], dz,
                 (unsigned long long)(g_zt ? g_zt->gva : 0), (unsigned)ch->id, (unsigned)((v >> 10) & 0x7FF),
                 r[M3D_SET_CLEAR_SURFACE_CONTROL], crect ? "on" : "off", cxs, cys, r[M3D_SET_CT_SELECT]);
    }
    if (v & 0x3C) {
      tr_thumb(t, nm);
      trace_note("  result: %s\n", nm);
    }
  }
  if ((v & 3) && g_zt) {
    float dz;
    memcpy(&dz, &r[M3D_SET_Z_CLEAR_VALUE], 4);
    glDepthMask(GL_TRUE);
    glStencilMaskSeparate(GL_FRONT_AND_BACK, 0xFF);
    if ((v & 3) == 3 && g_zt->f.fmt == GL_DEPTH_STENCIL)
      glClearBufferfi(GL_DEPTH_STENCIL, 0, dz, (GLint)r[M3D_SET_STENCIL_CLEAR_VALUE]);
    else if (v & 1)
      glClearBufferfv(GL_DEPTH, 0, &dz);
    else {
      GLint s = (GLint)r[M3D_SET_STENCIL_CLEAR_VALUE];
      glClearBufferiv(GL_STENCIL, 0, &s);
    }
  }
}
