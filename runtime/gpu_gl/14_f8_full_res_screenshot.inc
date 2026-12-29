/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ F8 full res screenshot (png)
   the gpu copies the frame into a PBO, it gets mapped a frame or two later and a worker thread writes the png
 */
volatile int g_shot8_req;
static GLuint g_s8_fbo, g_s8_tex, g_s8_pbo;
static GLsync g_s8_sync;
static int g_s8_w, g_s8_h, g_s8_tw, g_s8_th;
static PFNGLMAPBUFFERRANGEPROC p_s8map;
static PFNGLUNMAPBUFFERPROC p_s8unmap;
static PFNGLFENCESYNCPROC p_s8fs;
static PFNGLCLIENTWAITSYNCPROC p_s8cws;
static PFNGLDELETESYNCPROC p_s8ds;
typedef struct {
  u8* px;
  int w, h;
  char path[320];
} S8Job;

static u32 s8_crc_tab[256];

static u32 s8_crc(u32 c, const u8* d, size_t n) {
  if (!s8_crc_tab[1])
    for (u32 i = 0; i < 256; i++) {
      u32 k = i;
      for (int j = 0; j < 8; j++)
        k = (k & 1) ? 0xEDB88320u ^ (k >> 1) : k >> 1;
      s8_crc_tab[i] = k;
    }
  c = ~c;
  for (size_t i = 0; i < n; i++)
    c = s8_crc_tab[(c ^ d[i]) & 255] ^ (c >> 8);
  return ~c;
}

static void s8_be32(u8* p, u32 v) {
  p[0] = (u8)(v >> 24);
  p[1] = (u8)(v >> 16);
  p[2] = (u8)(v >> 8);
  p[3] = (u8)v;
}

static void s8_chunk(FILE* f, const char* t, const u8* d, u32 n) {
  u8 h[8];
  s8_be32(h, n);
  memcpy(h + 4, t, 4);
  fwrite(h, 1, 8, f);
  if (n)
    fwrite(d, 1, n, f);
  u32 c = s8_crc(0, (const u8*)t, 4);
  c = s8_crc(c, d, n);
  u8 cc[4];
  s8_be32(cc, c);
  fwrite(cc, 1, 4, f);
}

/* RGB png, Sub filter per row, stored (uncompressed) deflate. fast, ~3 bytes/px */
static void s8_thread(void* arg) {
  S8Job* j = (S8Job*)arg;
  int w = j->w, h = j->h;
  size_t row = (size_t)w * 3 + 1, raw = row * h;
  u8* r = malloc(raw);
  if (!r) {
    free(j->px);
    free(j);
    return;
  }
  for (int y = 0; y < h; y++) {
    const u8* s = j->px + (size_t)(h - 1 - y) * w * 4;
    u8* o = r + (size_t)y * row;
    o[0] = 1;
    u8 pr = 0, pg = 0, pb = 0;
    for (int x = 0; x < w; x++) {
      u8 R = s[x * 4], G = s[x * 4 + 1], B = s[x * 4 + 2];
      o[1 + x * 3] = (u8)(R - pr);
      o[2 + x * 3] = (u8)(G - pg);
      o[3 + x * 3] = (u8)(B - pb);
      pr = R;
      pg = G;
      pb = B;
    }
  }
  free(j->px);
  size_t nb = (raw + 65534) / 65535;
  size_t zn = 2 + raw + nb * 5 + 4;
  u8* z = malloc(zn);
  if (z) {
    size_t o = 0;
    z[o++] = 0x78;
    z[o++] = 0x01;
    u32 a = 1, b = 0;
    for (size_t i = 0; i < raw; i += 65535) {
      size_t n = raw - i;
      if (n > 65535)
        n = 65535;
      z[o++] = (i + n >= raw) ? 1 : 0;
      z[o++] = (u8)n;
      z[o++] = (u8)(n >> 8);
      z[o++] = (u8)~n;
      z[o++] = (u8)(~n >> 8);
      memcpy(z + o, r + i, n);
      o += n;
      for (size_t k = 0; k < n; k++) {
        a = (a + r[i + k]) % 65521u;
        b = (b + a) % 65521u;
      }
    }
    s8_be32(z + o, (b << 16) | a);
    o += 4;
    FILE* f = fopen(j->path, "wb");
    if (f) {
      static const u8 sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
      fwrite(sig, 1, 8, f);
      u8 ih[13];
      s8_be32(ih, (u32)w);
      s8_be32(ih + 4, (u32)h);
      ih[8] = 8;
      ih[9] = 2;
      ih[10] = 0;
      ih[11] = 0;
      ih[12] = 0;
      s8_chunk(f, "IHDR", ih, 13);
      s8_chunk(f, "IDAT", z, (u32)o);
      s8_chunk(f, "IEND", NULL, 0);
      fclose(f);
      LOG("F8 screenshot: %s (%dx%d)\n", j->path, w, h);
    } else
      WARN("F8 screenshot: could not write %s\n", j->path);
    free(z);
  }
  free(r);
  free(j);
}

static void shot8_poll(void) {
  if (!g_s8_sync)
    return;
  GLenum st = p_s8cws(g_s8_sync, 0, 0);
  if (st != GL_ALREADY_SIGNALED && st != GL_CONDITION_SATISFIED)
    return;
  p_s8ds(g_s8_sync);
  g_s8_sync = 0;
  size_t n = (size_t)g_s8_w * g_s8_h * 4;
  glBindBuffer(GL_PIXEL_PACK_BUFFER, g_s8_pbo);
  const u8* p = (const u8*)p_s8map(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)n, GL_MAP_READ_BIT);
  S8Job* j = calloc(1, sizeof *j);
  if (p && j && (j->px = malloc(n))) {
    memcpy(j->px, p, n);
    j->w = g_s8_w;
    j->h = g_s8_h;
    time_t tt = time(NULL);
    struct tm* tm = localtime(&tt);
    static int seq;
    plat_mkdir("captures");
    snprintf(j->path, sizeof j->path, "captures/F8_%04d%02d%02d_%02d%02d%02d_%d.png", tm->tm_year + 1900,
             tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec, ++seq);
    if (plat_thread(s8_thread, j, 4u << 20)) {
      s8_thread(j);
    }
    j = NULL;
  }
  if (j) {
    free(j->px);
    free(j);
  }
  if (p)
    p_s8unmap(GL_PIXEL_PACK_BUFFER);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

static void shot8_capture(GLuint tex, const float* xf, int tw, int th) {
  shot8_poll();
  {
    static int tf;
    if (!tf) {
      tf = getenv("SWR_SHOT8_TEST") ? 1 : -1;
    }
    if (tf > 0 && ++tf == 40)
      g_shot8_req = 1;
  } /* automated test hook */
  if (!g_shot8_req || g_s8_sync)
    return;
  g_shot8_req = 0;
  if (!p_s8map) {
    p_s8map = (PFNGLMAPBUFFERRANGEPROC)backend_gl_proc("glMapBufferRange");
    p_s8unmap = (PFNGLUNMAPBUFFERPROC)backend_gl_proc("glUnmapBuffer");
    p_s8fs = (PFNGLFENCESYNCPROC)backend_gl_proc("glFenceSync");
    p_s8cws = (PFNGLCLIENTWAITSYNCPROC)backend_gl_proc("glClientWaitSync");
    p_s8ds = (PFNGLDELETESYNCPROC)backend_gl_proc("glDeleteSync");
  }
  if (!p_s8map || !p_s8unmap || !p_s8fs || !p_s8cws || !p_s8ds) {
    WARN("F8 screenshot: the video driver lacks the required features\n");
    return;
  }
  /* actual size of the shown content (visible part of the texture) */
  int w = (int)(tw * fabsf(xf[2]) + 0.5f), h = (int)(th * fabsf(xf[3]) + 0.5f);
  if (w < 16 || h < 16 || w > 8192 || h > 8192)
    return;
  if (w != g_s8_w || h != g_s8_h) {
    if (g_s8_tex) {
      glDeleteTextures(1, &g_s8_tex);
      glDeleteFramebuffers(1, &g_s8_fbo);
      glDeleteBuffers(1, &g_s8_pbo);
    }
    glGenTextures(1, &g_s8_tex);
    glBindTexture(GL_TEXTURE_2D, g_s8_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glGenFramebuffers(1, &g_s8_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_s8_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_s8_tex, 0);
    glGenBuffers(1, &g_s8_pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g_s8_pbo);
    glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)w * h * 4, NULL, GL_STREAM_READ);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    g_s8_w = w;
    g_s8_h = h;
  }
  (void)g_s8_tw;
  (void)g_s8_th;
  glBindFramebuffer(GL_FRAMEBUFFER, g_s8_fbo);
  {
    GLenum b = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &b);
  }
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glColorMaski(0, 1, 1, 1, 1);
  glViewport(0, 0, w, h);
  glUseProgram(g_blit_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glBindSampler(0, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  {
    static GLint xl = -2;
    static GLuint xp;
    if (xl == -2 || xp != g_blit_prog) {
      xl = glGetUniformLocation(g_blit_prog, "xf");
      xp = g_blit_prog;
    }
    glUniform4fv(xl, 1, xf);
  }
  glBindVertexArray(g_scratch_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, g_s8_pbo);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_s8_fbo);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, (void*)0);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  g_s8_sync = p_s8fs(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  glFlush();
}

/* blit a texture to the window, 16:9 letterboxed. xf = uv transform (crop/flip) */
static void screen_quad(GLuint tex, const float* xf, int tw, int th) {
  int ww, wh;
  backend_window_size(&ww, &wh);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, GL_SKIP_DECODE_EXT);
  glColorMaski(0, 1, 1, 1, 1);
  glViewport(0, 0, ww, wh);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  int dw = ww, dh = ww * th / (tw ? tw : 1);
  if (dh > wh) {
    dh = wh;
    dw = wh * tw / (th ? th : 1);
  }
  glViewport((ww - dw) / 2, (wh - dh) / 2, dw, dh);
  glUseProgram(g_blit_prog);
  g_pipe_on = 0;
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glBindSampler(0, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  {
    static const GLint idm[4] = { GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA };
    glTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_RGBA, idm);
  }
  {
    static GLint xl = -2;
    static GLuint xp;
    if (xl == -2 || xp != g_blit_prog) {
      xl = glGetUniformLocation(g_blit_prog, "xf");
      xp = g_blit_prog;
    }
    glUniform4fv(xl, 1, xf);
  }
  glBindVertexArray(g_scratch_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  rec_capture(tex, xf, tw, th);
  shot8_capture(tex, xf, tw, th);
  glUseProgram(g_blit_prog);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, GL_DECODE_EXT);
} /* restore DECODE for when the game samples it */

static void screen_swap(void) {
  TM(TM_SWAP, backend_gl_swap());
  state_dirty();
  g_pipe_on = 0;
  mb_reset();
}
