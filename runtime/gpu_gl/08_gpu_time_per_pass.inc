/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ gpu time per pass
   every 5 s one frame gets a GL_TIME_ELAPSED query per render target change, read back at the next print, and
   the passes that cost the most go in performance.txt. copies and compute in between count for the pass after
   them */
typedef void(APIENTRY* PFN_GQ_)(GLsizei, GLuint*);
typedef void(APIENTRY* PFN_BQ_)(GLenum, GLuint);
typedef void(APIENTRY* PFN_EQ_)(GLenum);
typedef void(APIENTRY* PFN_QR_)(GLuint, GLenum, GLuint64*);
static PFN_GQ_ p_genq;
static PFN_BQ_ p_begq;
static PFN_EQ_ p_endq;
static PFN_QR_ p_qres;
#define GP_N 256
static GLuint g_gp_q[GP_N];
static struct {
  u64 gva;
  u32 w, h, fmt, draws;
  u64 cs;
  u32 grid, mb;
} g_gp_p[GP_N]; /* cs: a compute dispatch (its key) */
static int g_gp_n, g_gp_state; /* 0 idle, 1 armed, 2 timing this frame, 3 waiting for the print, -1 off */
static u64 g_gp_d0;

static void gp_pass(Tex* t) {
  if (g_gp_state != 2)
    return;
  if (g_gp_n) {
    p_endq(GL_TIME_ELAPSED);
    g_gp_p[g_gp_n - 1].draws = (u32)(st_drawn - g_gp_d0);
  }
  if (g_gp_n >= GP_N) {
    g_gp_state = 3;
    return;
  }
  g_gp_p[g_gp_n].gva = t ? t->gva : 0;
  g_gp_p[g_gp_n].w = t ? t->w : 0;
  g_gp_p[g_gp_n].h = t ? t->h : 0;
  g_gp_p[g_gp_n].fmt = t ? t->fkey : 0;
  g_gp_p[g_gp_n].cs = 0;
  g_gp_d0 = st_drawn;
  p_begq(GL_TIME_ELAPSED, g_gp_q[g_gp_n]);
  g_gp_n++;
}

/* a compute dispatch gets its own entry, then the pass it interrupted goes on (tomodachi's 3D map: a compute
   took seconds and it showed up as a 256x256 pass with 2 draws) */
static struct {
  int on;
  u64 gva;
  u32 w, h, fmt;
} g_gp_cs;
static void gp_compute_begin(u64 key, u32 grid, u32 mb) {
  g_gp_cs.on = 0;
  if (g_gp_state != 2 || g_gp_n >= GP_N - 1)
    return;
  g_gp_cs.gva = 0;
  g_gp_cs.w = g_gp_cs.h = g_gp_cs.fmt = 0;
  if (g_gp_n) {
    g_gp_cs.gva = g_gp_p[g_gp_n - 1].gva;
    g_gp_cs.w = g_gp_p[g_gp_n - 1].w;
    g_gp_cs.h = g_gp_p[g_gp_n - 1].h;
    g_gp_cs.fmt = g_gp_p[g_gp_n - 1].fmt;
  }
  gp_pass(NULL);
  if (g_gp_state != 2)
    return;
  g_gp_p[g_gp_n - 1].cs = key;
  g_gp_p[g_gp_n - 1].grid = grid;
  g_gp_p[g_gp_n - 1].mb = mb;
  g_gp_cs.on = 1;
}
/* after the dispatch and its result copies */
static void gp_compute_end(void) {
  if (!g_gp_cs.on)
    return;
  g_gp_cs.on = 0;
  gp_pass(NULL);
  if (g_gp_state != 2)
    return;
  g_gp_p[g_gp_n - 1].gva = g_gp_cs.gva;
  g_gp_p[g_gp_n - 1].w = g_gp_cs.w;
  g_gp_p[g_gp_n - 1].h = g_gp_cs.h;
  g_gp_p[g_gp_n - 1].fmt = g_gp_cs.fmt;
}

/* present: the armed frame starts here, the timed one ends here */
static void gp_frame_end(void) {
  if (g_gp_state == 2) {
    if (g_gp_n) {
      p_endq(GL_TIME_ELAPSED);
      g_gp_p[g_gp_n - 1].draws = (u32)(st_drawn - g_gp_d0);
    }
    g_gp_state = 3;
  } else if (g_gp_state == 1) {
    g_gp_state = 2;
    g_gp_n = 0;
    Tex* t = NULL;
    for (int i = 0; i < g_nrt && !t; i++)
      t = g_rt[i];
    gp_pass(t ? t : g_zt);
  }
}

static void gp_report(FILE* rf) {
  if (g_gp_state == 0 || g_gp_state == 3) {
    /* only once the GPU is done with that frame: GL_QUERY_RESULT waits for it, and with a GPU stuck for
       seconds the GPU thread sat in that wait instead of reporting */
    if (g_gp_state == 3 && g_gp_n) {
      GLuint64 av = 0;
      p_qres(g_gp_q[g_gp_n - 1], GL_QUERY_RESULT_AVAILABLE, &av);
      if (!av)
        return;
    }
    if (g_gp_state == 3 && rf && g_gp_n) {
      struct {
        u64 gva;
        u32 w, h, fmt, draws, n;
        u64 ns;
        u64 cs;
        u32 grid, mb;
      } a[GP_N];
      int na = 0;
      u64 tot = 0;
      for (int i = 0; i < g_gp_n; i++) {
        GLuint64 ns = 0;
        p_qres(g_gp_q[i], GL_QUERY_RESULT, &ns);
        tot += ns;
        int k = 0;
        for (; k < na; k++)
          if (a[k].cs == g_gp_p[i].cs &&
              (g_gp_p[i].cs || (a[k].gva == g_gp_p[i].gva && a[k].w == g_gp_p[i].w && a[k].h == g_gp_p[i].h &&
                                a[k].fmt == g_gp_p[i].fmt)))
            break;
        if (k == na) {
          a[na].gva = g_gp_p[i].gva;
          a[na].w = g_gp_p[i].w;
          a[na].h = g_gp_p[i].h;
          a[na].fmt = g_gp_p[i].fmt;
          a[na].cs = g_gp_p[i].cs;
          a[na].draws = 0;
          a[na].n = 0;
          a[na].ns = 0;
          a[na].grid = 0;
          a[na].mb = 0;
          na++;
        }
        a[k].ns += ns;
        a[k].draws += g_gp_p[i].draws;
        a[k].n++;
        if (g_gp_p[i].grid > a[k].grid)
          a[k].grid = g_gp_p[i].grid;
        if (g_gp_p[i].mb > a[k].mb)
          a[k].mb = g_gp_p[i].mb;
      }
      fprintf(rf, "      GPU time of one frame: %.1f ms in %d passes. most expensive:", tot / 1e6, g_gp_n);
      for (int j = 0; j < 8 && j < na; j++) {
        int b = j;
        for (int k = j + 1; k < na; k++)
          if (a[k].ns > a[b].ns)
            b = k;
        if (b != j) {
          __typeof__(a[0]) x = a[j];
          a[j] = a[b];
          a[b] = x;
        }
        if (a[j].cs)
          fprintf(rf, " | compute %016llx x%u (%u groups, %u MB of buffers): %.1f ms",
                  (unsigned long long)a[j].cs, a[j].n, a[j].grid, a[j].mb, a[j].ns / 1e6);
        else if (!a[j].gva)
          fprintf(rf, " | no render target (copies, present): %.1f ms", a[j].ns / 1e6);
        else
          fprintf(rf, " | rt %llx %ux%u f%x: %.1f ms, %u draws", (unsigned long long)a[j].gva, a[j].w, a[j].h,
                  a[j].fmt & 0xFFFF, a[j].ns / 1e6, a[j].draws);
      }
      fprintf(rf, "\n");
    }
    if (!p_genq) {
      p_genq = (PFN_GQ_)backend_gl_proc("glGenQueries");
      p_begq = (PFN_BQ_)backend_gl_proc("glBeginQuery");
      p_endq = (PFN_EQ_)backend_gl_proc("glEndQuery");
      p_qres = (PFN_QR_)backend_gl_proc("glGetQueryObjectui64v");
      if (!p_genq || !p_begq || !p_endq || !p_qres || getenv("SWR_NO_GPU_PROF")) {
        g_gp_state = -1;
        return;
      }
      p_genq(GP_N, g_gp_q);
    }
    g_gp_state = 1;
  }
}

static GLuint g_fb_sig[10];
static int g_fb_lay[8];
static int g_fb_sig_ok;
static u64 st_fb_skip;
static int g_clear_layer = -1;

static void bind_framebuffer(GpuChannel* ch) {
  u32* r = ch->r3d;
  u32 ctl = r[M3D_SET_CT_SELECT];
  u32 count = ctl & 15;
  if (count > 8)
    count = 8;
  int n = 0;
  g_nrt = 0;
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  GLuint sig[10];
  int lay[8];
  int anylay = 0;
  for (u32 i = 0; i < 8; i++) {
    Tex* t = NULL;
    lay[i] = -2;
    if (i < count) {
      u32 idx = (ctl >> (4 + i * 3)) & 7;
      u32* rt = &r[M3D_SET_COLOR_TARGET_A(idx)];
      u64 a = ((u64)rt[0] << 32) | rt[1];
      {
        static int dbg = -1;
        if (dbg < 0)
          dbg = getenv("SWR_RTDBG") != 0;
        if (dbg)
          LOG("rtdbg %d: %llx %ux%u fmt=%x tile=%x arr=%x stride=%x base=%x\n", i, (unsigned long long)a,
              rt[2], rt[3], rt[4], rt[5], rt[6], rt[7], rt[8]);
      }
      if (a && rt[4] && rt[2] && rt[3])
        t = rt_texture(a, rt[2], rt[3], rt[4], rt[5], 0);
      u32 dep = rt[6] & 0xFFFF;
      int is3d = (rt[5] >> 16) & 1;
      if (t && !t->f.depth && dep > 1 && dep <= 2048) {
        Tex* v = rt_vol(t, dep, is3d);
        if (v) {
          v->wgen++;
          v->last_used = g_frame;
          if (g_clear_layer >= 0)
            lay[i] = (int)(rt[8] & 0xFFFF) + g_clear_layer;
          else
            lay[i] = g_draw_layered ? -1 : (int)(rt[8] & 0xFFFF);
          if (lay[i] >= (int)dep)
            lay[i] = (int)dep - 1;
          if (lay[i] == -1)
            anylay = 1;
          g_rt[i] = t;
          sig[i] = v->id;
          n = i + 1;
          t->gpu_written = 1;
          t->wgen++;
          continue;
        }
      }
    }
    g_rt[i] = t;
    sig[i] = t ? t->id : 0;
    if (t) {
      n = i + 1;
      t->gpu_written = 1;
      t->wgen++;
    }
  }
  g_nrt = n;
  g_zt = NULL;
  if (r[M3D_SET_ZT_SELECT]) {
    u64 za = ((u64)r[M3D_SET_ZT_A] << 32) | r[M3D_SET_ZT_B];
    u32 zw = r[M3D_SET_ZT_SIZE_A], zh = r[M3D_SET_ZT_SIZE_B];
    if (za && zw && zh)
      g_zt = rt_texture(za, zw, zh, r[M3D_SET_ZT_FORMAT], r[M3D_SET_ZT_BLOCK_SIZE], 1);
  }
  if (anylay && g_zt) {
    g_zt = NULL;
    static int said;
    if (!said) {
      said = 1;
      LOG("gpu: layered draw with depth: drawn without depth\n");
    }
  }
  if (g_zt)
    g_zt->wgen++;
  {
    Tex* target = NULL;
    for (int i = 0; i < g_nrt && !target; i++)
      target = g_rt[i];
    if (!target)
      target = g_zt;
    float ds = target ? TS(target) : g_scale;
    if (ds != g_draw_scale) {
      g_draw_scale = ds;
      rs_update();
    }
  }
  GLenum att = g_zt ? (g_zt->f.fmt == GL_DEPTH_STENCIL ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT)
                    : GL_DEPTH_STENCIL_ATTACHMENT;
  sig[8] = g_zt ? g_zt->id : 0;
  sig[9] = att;
  if (g_fb_sig_ok && !memcmp(sig, g_fb_sig, sizeof sig) && !memcmp(lay, g_fb_lay, sizeof lay)) {
    st_fb_skip++;
    return;
  }
  g_tmap_gen++;
  GLenum bufs[8];
  for (u32 i = 0; i < 8; i++) {
    if (!g_fb_sig_ok || g_fb_sig[i] != sig[i] || g_fb_lay[i] != lay[i]) {
      if (lay[i] == -2)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, sig[i], 0);
      else if (lay[i] == -1)
        glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, sig[i], 0);
      else
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, sig[i], 0, lay[i]);
    }
    bufs[i] = sig[i] ? GL_COLOR_ATTACHMENT0 + i : GL_NONE;
  }
  memcpy(g_fb_lay, lay, sizeof lay);
  {
    static int dbg = -1;
    if (dbg < 0)
      dbg = getenv("SWR_RTDBG") != 0;
    if (dbg) {
      GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
      LOG("rtdbg fbo %x lay %d %d layered=%d err=%x\n", st, lay[0], lay[1], g_draw_layered, glGetError());
    }
  }
  glDrawBuffers(8, bufs);
  if (!g_fb_sig_ok || g_fb_sig[8] != sig[8] || g_fb_sig[9] != sig[9]) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, att, GL_TEXTURE_2D, sig[8], 0);
  }
  memcpy(g_fb_sig, sig, sizeof sig);
  g_fb_sig_ok = 1;
  {
    Tex* t = NULL;
    for (int i = 0; i < g_nrt && !t; i++)
      t = g_rt[i];
    if (!t)
      t = g_zt;
    wd_pass(t, 0);
    if (g_gp_state == 2)
      gp_pass(t);
  }
}
