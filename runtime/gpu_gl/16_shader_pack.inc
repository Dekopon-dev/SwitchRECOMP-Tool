/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ shader pack
   the GLSL of every new program (doesn't depend on the driver) gets added to shader_cache/shader_pack.bin. at
   startup whatever isn't in the binary cache yet gets compiled in the background, the pack can be copied to
   another pc */
#define PACK_PATH "shader_cache/shader_pack_v3.bin" /* versioned with the translator */
static u64* pk_keys;
static u32 pk_n, pk_cap;

static int pk_has(u64 k) {
  if (!pk_cap)
    return 0;
  u32 i = (u32)(k ^ (k >> 29)) & (pk_cap - 1);
  while (pk_keys[i]) {
    if (pk_keys[i] == k)
      return 1;
    i = (i + 1) & (pk_cap - 1);
  }
  return 0;
}

static void pk_put(u64 k) {
  if (!k)
    k = 1;
  if (pk_n * 2 >= pk_cap) {
    u32 oc = pk_cap;
    u64* ok = pk_keys;
    pk_cap = oc ? oc * 2 : 4096;
    pk_keys = calloc(pk_cap, 8);
    pk_n = 0;
    for (u32 i = 0; i < oc; i++)
      if (ok[i])
        pk_put(ok[i]);
    free(ok);
  }
  u32 i = (u32)(k ^ (k >> 29)) & (pk_cap - 1);
  while (pk_keys[i]) {
    if (pk_keys[i] == k)
      return;
    i = (i + 1) & (pk_cap - 1);
  }
  pk_keys[i] = k;
  pk_n++;
}

/* disk writes happen on a background thread, with an antivirus scanning an fopen on windows can take tens of
 * ms */
typedef struct AwJob {
  struct AwJob* next;
  char path[200];
  u8* data;
  size_t n;
  int append;
} AwJob;

static AwJob* volatile g_aw_head;
static AwJob* g_aw_tail;
static PMutex g_aw_m;
static volatile int g_aw_on;

static void aw_thread(void* arg) {
  (void)arg;
  plat_thread_low_priority();
  for (;;) {
    pm_lock(&g_aw_m);
    AwJob* j = g_aw_head;
    if (j) {
      g_aw_head = j->next;
      if (!g_aw_head)
        g_aw_tail = NULL;
    }
    pm_unlock(&g_aw_m);
    if (!j) {
      plat_sleep_ns(20000000);
      continue;
    }
    FILE* f = fopen(j->path, j->append ? "ab" : "wb");
    if (f) {
      fwrite(j->data, 1, j->n, f);
      fclose(f);
    }
    free(j->data);
    free(j);
  }
}

static void aw_write(const char* path, const void* d, size_t n, int append) {
  if (!g_aw_on) {
    pm_init(&g_aw_m);
    g_aw_on = plat_thread(aw_thread, NULL, 256 * 1024) ? -1 : 1;
  }
  if (g_aw_on < 0) {
    FILE* f = fopen(path, append ? "ab" : "wb");
    if (f) {
      fwrite(d, 1, n, f);
      fclose(f);
    }
    return;
  }
  AwJob* j = calloc(1, sizeof *j);
  snprintf(j->path, sizeof j->path, "%s", path);
  j->data = malloc(n ? n : 1);
  memcpy(j->data, d, n);
  j->n = n;
  j->append = append;
  pm_lock(&g_aw_m);
  if (g_aw_tail)
    g_aw_tail->next = j;
  else
    g_aw_head = j;
  g_aw_tail = j;
  pm_unlock(&g_aw_m);
}

static void pack_add(u64 key, Sh* vs, Sh* fs) {
  if (!vs->src || !fs->src || pk_has(key))
    return;
  pk_put(key);
  u32 a = (u32)strlen(vs->src), b = (u32)strlen(fs->src), mg = 0x4B435053;
  size_t n = 4 + 8 + 4 + a + 4 + b;
  u8 *d = malloc(n), *q = d;
  memcpy(q, &mg, 4);
  q += 4;
  memcpy(q, &key, 8);
  q += 8;
  memcpy(q, &a, 4);
  q += 4;
  memcpy(q, vs->src, a);
  q += a;
  memcpy(q, &b, 4);
  q += 4;
  memcpy(q, fs->src, b);
  aw_write(PACK_PATH, d, n, 1);
  free(d);
}

static void pack_add_sh(u64 key, Sh* s) {
  if (!s->src || pk_has(key))
    return;
  pk_put(key);
  u32 a = (u32)strlen(s->src), mg = 0x33504853, st = (u32)s->stage;
  u8* d = malloc(20 + a);
  {
    u8* q = d;
    memcpy(q, &mg, 4);
    q += 4;
    memcpy(q, &key, 8);
    q += 8;
    memcpy(q, &st, 4);
    q += 4;
    memcpy(q, &a, 4);
    q += 4;
    memcpy(q, s->src, a);
  }
  aw_write(PACK_PATH, d, 20 + a, 1);
  free(d);
}

typedef struct {
  u64 key;
  char* vs;
  char* fs;
  int sep;
  u32 stage;
} PackEnt;

static PackEnt* wq;
static u32 wq_n, wq_i, wq_done;
typedef struct {
  GLuint p, a, b;
  u64 key;
} WarmJob;

static WarmJob wj[6];
static int wj_n;

static void warm_load(void) {
  pcache_init();
  FILE* f = fopen(PACK_PATH, "rb");
  if (!f)
    return;
  u32 cap = 0;
  for (;;) {
    u32 mg, a, b;
    u64 key;
    if (fread(&mg, 4, 1, f) != 1 || (mg != 0x4B435053 && mg != 0x33504853) || fread(&key, 8, 1, f) != 1)
      break;
    if (mg == 0x33504853) {
      u32 st = 0;
      if (fread(&st, 4, 1, f) != 1 || fread(&a, 4, 1, f) != 1 || a > (8u << 20))
        break;
      char* src = malloc(a + 1);
      if (fread(src, 1, a, f) != a) {
        free(src);
        break;
      }
      src[a] = 0;
      if (pk_has(key) || g_worker != 1) {
        free(src);
        continue;
      }
      pk_put(key);
      char path[160];
      snprintf(path, sizeof path, "shader_cache/%s_s%016llx.bin", g_pc_tag, (unsigned long long)key);
      FILE* t = g_pcache ? fopen(path, "rb") : NULL;
      if (t) {
        fclose(t);
        free(src);
        continue;
      }
      if (wq_n >= cap) {
        cap = cap ? cap * 2 : 256;
        wq = realloc(wq, cap * sizeof *wq);
      }
      wq[wq_n].key = key;
      wq[wq_n].vs = src;
      wq[wq_n].fs = NULL;
      wq[wq_n].sep = 1;
      wq[wq_n].stage = st;
      wq_n++;
      continue;
    }
    if (fread(&a, 4, 1, f) != 1 || a > (8u << 20))
      break;
    char* vs = malloc(a + 1);
    if (fread(vs, 1, a, f) != a) {
      free(vs);
      break;
    }
    vs[a] = 0;
    if (fread(&b, 4, 1, f) != 1 || b > (8u << 20)) {
      free(vs);
      break;
    }
    char* fs = malloc(b + 1);
    if (fread(fs, 1, b, f) != b) {
      free(vs);
      free(fs);
      break;
    }
    fs[b] = 0;
    if (pk_has(key)) {
      free(vs);
      free(fs);
      continue;
    }
    pk_put(key);
    char path[160];
    snprintf(path, sizeof path, "shader_cache/%s_%016llx.bin", g_pc_tag, (unsigned long long)key);
    FILE* t = g_pcache ? fopen(path, "rb") : NULL;
    if (t) {
      fclose(t);
      free(vs);
      free(fs);
      continue;
    } /* already have a binary for this PC */
    if (wq_n >= cap) {
      cap = cap ? cap * 2 : 256;
      wq = realloc(wq, cap * sizeof *wq);
    }
    wq[wq_n].key = key;
    wq[wq_n].vs = vs;
    wq[wq_n].fs = fs;
    wq[wq_n].sep = 0;
    wq[wq_n].stage = 0;
    wq_n++;
  }
  fclose(f);
  if (wq_n)
    LOG("shaders: %u from the pack are precompiled in the background during play\n", wq_n);
}

static WJob* wlo[16];
static int wlo_n;

static void warm_step(void) {
  if (g_worker == 1) { /* compile thread available: give it a few low priority jobs at a time */
    for (int j = 0; j < wlo_n;) {
      if (__atomic_load_n(&wlo[j]->state, __ATOMIC_ACQUIRE)) {
        free(wlo[j]->own_vs);
        free(wlo[j]->own_fs);
        free(wlo[j]);
        wlo[j] = wlo[--wlo_n];
        wq_done++;
        if (wq_done == wq_n)
          LOG("shaders: precompiled pack (%u programs)\n", wq_n);
      } else
        j++;
    }
    while (wlo_n < 8 && wq_i < wq_n) {
      PackEnt* e = &wq[wq_i];
      WJob* j = calloc(1, sizeof *j);
      j->own_vs = e->vs;
      j->own_fs = e->fs;
      j->vs = e->vs;
      j->fs = e->fs;
      j->key = e->key;
      j->keep = 0;
      j->sep = e->sep;
      j->stype = e->stage == ST_VS ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER;
      if (!wr_push(&wq_lo, j)) {
        free(j);
        break;
      }
      e->vs = e->fs = NULL;
      wq_i++;
      wlo[wlo_n++] = j;
    }
    return;
  }
  if (g_par <= 0 || !g_pcache)
    return;
  for (int j = 0; j < wj_n;) {
    GLint done = 0;
    glGetProgramiv(wj[j].p, GL_COMPLETION_STATUS_KHR, &done);
    if (!done) {
      j++;
      continue;
    }
    GLint ok = 0;
    glGetProgramiv(wj[j].p, GL_LINK_STATUS, &ok);
    if (ok) {
      GLint len = 0;
      glGetProgramiv(wj[j].p, GL_PROGRAM_BINARY_LENGTH, &len);
      if (len > 0) {
        void* bb = malloc(len);
        GLenum fmt = 0;
        GLsizei got = 0;
        p_glGetProgramBinary(wj[j].p, len, &got, &fmt, bb);
        char path[160];
        snprintf(path, sizeof path, "shader_cache/%s_%016llx.bin", g_pc_tag, (unsigned long long)wj[j].key);
        if (got > 0) {
          FILE* f = fopen(path, "wb");
          if (f) {
            u32 fm = fmt, ln = (u32)got;
            fwrite(&fm, 4, 1, f);
            fwrite(&ln, 4, 1, f);
            fwrite(bb, 1, got, f);
            fclose(f);
          }
        }
        free(bb);
      }
    }
    glDeleteProgram(wj[j].p);
    glDeleteShader(wj[j].a);
    glDeleteShader(wj[j].b);
    wj[j] = wj[--wj_n];
    wq_done++;
    if (wq_done == wq_n)
      LOG("shaders: precompiled pack (%u programs)\n", wq_n);
  }
  while (wj_n < 4 && wq_i < wq_n) {
    PackEnt* e = &wq[wq_i++];
    if (e->sep) {
      free(e->vs);
      e->vs = NULL;
      wq_done++;
      continue;
    }
    WarmJob* j = &wj[wj_n++];
    j->key = e->key;
    j->a = glCreateShader(GL_VERTEX_SHADER);
    const char* s1 = e->vs;
    glShaderSource(j->a, 1, &s1, NULL);
    glCompileShader(j->a);
    j->b = glCreateShader(GL_FRAGMENT_SHADER);
    const char* s2 = e->fs;
    glShaderSource(j->b, 1, &s2, NULL);
    glCompileShader(j->b);
    j->p = glCreateProgram();
    glAttachShader(j->p, j->a);
    glAttachShader(j->p, j->b);
    p_glProgramParameteri(j->p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    glLinkProgram(j->p);
    free(e->vs);
    free(e->fs);
    e->vs = e->fs = NULL;
  }
}

static FILE* g_rf;
static u64 g_rf_t0;
static u64 g_fr_t0, g_fr_max;
static int g_fr_slow;
static u64 g_fr_shnew;
/* ---- dynamic res: move every RT to the new scale with a GPU copy */
/* UBO with 1/scale for gl_FragCoord math (shaders do uv = pos * 1/native size) */
static GLuint g_rs_ubo;

static void rs_update(void) {
  if (!g_rs_ubo) {
    GLint mx = 84;
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &mx);
    if (mx < 2)
      return;
    g_rs_binding = mx - 1;
    glGenBuffers(1, &g_rs_ubo);
    glBindBuffer(GL_UNIFORM_BUFFER, g_rs_ubo);
    glBufferData(GL_UNIFORM_BUFFER, 16, NULL, GL_DYNAMIC_DRAW);
  }
  float v[4] = { 1.0f / g_draw_scale, 1.0f / g_draw_scale, g_draw_scale, 0 };
  glBindBuffer(GL_UNIFORM_BUFFER, g_rs_ubo);
  glBufferSubData(GL_UNIFORM_BUFFER, 0, 16, v);
  glBindBufferBase(GL_UNIFORM_BUFFER, (GLuint)g_rs_binding, g_rs_ubo);
}

static void rt_rescale(float ns) {
  float old = g_scale;
  if (ns == old)
    return;
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glColorMaski(0, 1, 1, 1, 1);
  glDepthMask(GL_TRUE);
  glStencilMaskSeparate(GL_FRONT_AND_BACK, 0xFF);
  int n = 0;
  /* parked aliases (gva ~0, alias set) come back through rt_texture without a size check, so resize them too
   */
  for (int k = 0; k < TEXH; k++)
    for (Tex* t = texh[k]; t; t = t->next) {
      if (!t->is_rt || (t->gva == ~0ull && !t->alias))
        continue;
      if (swr_rt_scale(t->w, t->h, old) == 1.0f && swr_rt_scale(t->w, t->h, ns) == 1.0f)
        continue;
      u32 ow = (u32)(t->w * old + 0.5f), oh = (u32)(t->h * old + 0.5f), nw = (u32)(t->w * ns + 0.5f),
          nh = (u32)(t->h * ns + 0.5f);
      if (!ow)
        ow = 1;
      if (!oh)
        oh = 1;
      if (!nw)
        nw = 1;
      if (!nh)
        nh = 1;
      GLuint nt = 0;
      glGenTextures(1, &nt);
      glBindTexture(GL_TEXTURE_2D, nt);
      glTexStorage2D(GL_TEXTURE_2D, 1, t->f.ifmt, nw, nh);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      int ds = t->f.depth && t->f.fmt == GL_DEPTH_STENCIL;
      GLenum att =
          t->f.depth ? (ds ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT) : GL_COLOR_ATTACHMENT0;
      GLbitfield mask =
          t->f.depth ? (GL_DEPTH_BUFFER_BIT | (ds ? GL_STENCIL_BUFFER_BIT : 0)) : GL_COLOR_BUFFER_BIT;
      GLenum none = GL_NONE, c0 = GL_COLOR_ATTACHMENT0;
      glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
      glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
      glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
      glFramebufferTexture2D(GL_READ_FRAMEBUFFER, att, GL_TEXTURE_2D, t->id, 0);
      glReadBuffer(t->f.depth ? GL_NONE : GL_COLOR_ATTACHMENT0);
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_dfbo);
      glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
      glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
      glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, att, GL_TEXTURE_2D, nt, 0);
      glDrawBuffers(1, t->f.depth ? &none : &c0);
      glBlitFramebuffer(0, 0, (GLint)ow, (GLint)oh, 0, 0, (GLint)nw, (GLint)nh, mask,
                        (t->f.depth || t->f.is_int) ? GL_NEAREST : GL_LINEAR);
      glFramebufferTexture2D(GL_READ_FRAMEBUFFER, att, GL_TEXTURE_2D, 0, 0);
      glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, att, GL_TEXTURE_2D, 0, 0);
      if (g_last_present_tex == t->id)
        g_last_present_tex = nt;
      glDeleteTextures(1, &t->id);
      t->id = nt;
      t->scale = ns;
      t->wgen++;
      if (t->zc) {
        glDeleteTextures(1, &t->zc);
        t->zc = 0;
        t->zc_ok = 0;
      }
      if (t->crop) {
        glDeleteTextures(1, &t->crop->id);
        if (t->crop->view)
          glDeleteTextures(1, &t->crop->view);
        free(t->crop);
        t->crop = NULL;
      }
      /* built cubemaps/arrays/mip chains have scaled storage too, rebuild them at the new size */
      if (t->lay) {
        glDeleteTextures(1, &t->lay->id);
        if (t->lay->view)
          glDeleteTextures(1, &t->lay->view);
        free(t->lay->seen);
        free(t->lay);
        t->lay = NULL;
      }
      if (t->view) {
        glDeleteTextures(1, &t->view);
        t->view = 0;
      }
      n++;
    }
  {
    GLenum c0 = GL_COLOR_ATTACHMENT0;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rfbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_dfbo);
    glDrawBuffers(1, &c0);
  }
  while (glGetError() != GL_NO_ERROR) {
  }
  g_scale = ns;
  g_draw_scale = ns;
  rs_update();
  g_fb_sig_ok = 0;
  g_tmap_gen++;
  mb_reset();
  state_dirty();
  glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  LOG("gpu: internal resolution %.0f%% -> %.0f%% (%d render targets)\n", old * 100, ns * 100, n);
  if (g_rf) {
    fprintf(g_rf, "   internal resolution %.0f%% -> %.0f%%\n", old * 100, ns * 100);
    fflush(g_rf);
  }
}

static u64 rd_t0, rd_f0, rd_busy0, rd_cpu0, rd_swap;
static int rd_hold, rd_up;
static u64 rd_lastdown;

static void res_dyn_step(void) {
  if (!g_opt_resdyn || !p_cis)
    return;
  u64 now = plat_ns();
  if (!rd_t0) {
    rd_t0 = now;
    rd_f0 = g_frame;
    rd_busy0 = g_gpu_busy;
    rd_cpu0 = plat_thread_cpu_ns();
    rd_swap = 0;
    return;
  }
  u64 dt = now - rd_t0;
  if (dt < 1000000000ull)
    return;
  double fps = (double)(g_frame - rd_f0) * 1e9 / dt, swapw = (double)rd_swap / dt,
         busy = (double)(g_gpu_busy - rd_busy0) / dt;
  u64 c = plat_thread_cpu_ns();
  double cpu = (double)(c - rd_cpu0) / dt;
  rd_t0 = now;
  rd_f0 = g_frame;
  rd_busy0 = g_gpu_busy;
  rd_cpu0 = c;
  rd_swap = 0;
  {
    static int tst = -1;
    if (tst < 0)
      tst = getenv("SWR_RES_TEST") != NULL;
    if (tst) {
      rt_rescale(g_scale > 0.95f ? 0.7f : 1.0f);
      return;
    }
  } /* test: flip the scale back and forth */
  { /* compiling shaders / loading: those hitches aren't gpu load, don't drop res */
    static u64 last_new;
    u32 pend = __atomic_load_n(&wq_hi.t, __ATOMIC_RELAXED) - __atomic_load_n(&wq_hi.h, __ATOMIC_RELAXED);
    if (pend > 0 || st_sh_new != last_new) {
      last_new = st_sh_new;
      rd_hold = 2;
      return;
    }
  }
  if (rd_hold > 0) {
    rd_hold--;
    return;
  }
  float mx = g_opt_resf, mn = g_opt_resmin;
  if (mn > mx)
    mn = mx;
  /* gpu bound if the GPU thread spends its time in swap, or busy without using cpu */
  int gpu_bound = swapw > 0.20 || (busy > 0.90 && cpu < 0.55 * busy);
  int headroom = swapw < 0.04 && busy < 0.65;
  if (fps < 28.5 && gpu_bound && g_scale > mn + 0.01f) {
    float ns = g_scale - 0.1f;
    if (ns < mn)
      ns = mn;
    rt_rescale(ns);
    rd_hold = 2;
    rd_up = 0;
    rd_lastdown = now;
  } else if (headroom && g_scale < mx - 0.01f && now - rd_lastdown > 20000000000ull) {
    if (++rd_up >= 4) {
      float ns = g_scale + 0.1f;
      if (ns > mx)
        ns = mx;
      rt_rescale(ns);
      rd_hold = 3;
      rd_up = 0;
    }
  } else
    rd_up = 0;
}

/* end of frame: was it slow, and where did the time go */
/* ---- runaway-loop bound reporting (see shader.c)
   Shaders bump an atomic counter when they hit the bound. the counters get read back every
   LOOP_HIT_CHECK_FRAMES frames (one small synchronous read) and every new hit is logged with the shader's
   hash and stage. */
#define LOOP_HIT_CHECK_FRAMES 300
static GLuint g_loop_hit_buf;
static void loop_hit_init(void) {
  static const GLenum q[6] = { GL_MAX_VERTEX_ATOMIC_COUNTERS,          GL_MAX_TESS_CONTROL_ATOMIC_COUNTERS,
                               GL_MAX_TESS_EVALUATION_ATOMIC_COUNTERS, GL_MAX_GEOMETRY_ATOMIC_COUNTERS,
                               GL_MAX_FRAGMENT_ATOMIC_COUNTERS,        GL_MAX_COMPUTE_ATOMIC_COUNTERS };
  int any = 0;
  for (int st = 0; st < 6; st++) {
    GLint n = 0;
    glGetIntegerv(q[st], &n);
    g_loop_hit_ok[st] = n > 0;
    any |= n > 0;
  }
  GLint bytes = 0;
  glGetIntegerv(GL_MAX_ATOMIC_COUNTER_BUFFER_SIZE, &bytes);
  glGetError();
  u32 slots = bytes > 0 ? (u32)bytes / 4 : 0;
  if (slots > SWR_LOOP_HIT_MAX_SLOTS)
    slots = SWR_LOOP_HIT_MAX_SLOTS;
  if (!any || !slots) {
    LOG("shaders: no atomic counters in this driver, runaway-loop hits can't be reported\n");
    return;
  }
  static u32 zero[SWR_LOOP_HIT_MAX_SLOTS];
  glGenBuffers(1, &g_loop_hit_buf);
  glBindBuffer(GL_ATOMIC_COUNTER_BUFFER, g_loop_hit_buf);
  glBufferData(GL_ATOMIC_COUNTER_BUFFER, slots * 4, zero, GL_DYNAMIC_COPY);
  glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, SWR_LOOP_HIT_BINDING, g_loop_hit_buf);
  if (glGetError() != GL_NO_ERROR) {
    LOG("shaders: atomic counter buffer refused, runaway-loop hits can't be reported\n");
    return;
  }
  g_loop_hit_slots = slots;
}

static void loop_hit_check(void) {
  if (!g_loop_hit_buf || g_frame % LOOP_HIT_CHECK_FRAMES)
    return;
  static const char* sn[6] = { "vertex", "tess control", "tess eval", "geometry", "fragment", "compute" };
  u32 hits[SWR_LOOP_HIT_MAX_SLOTS];
  static u32 seen[SWR_LOOP_HIT_MAX_SLOTS];
  glBindBuffer(GL_ATOMIC_COUNTER_BUFFER, g_loop_hit_buf);
  glGetBufferSubData(GL_ATOMIC_COUNTER_BUFFER, 0, g_loop_hit_slots * 4, hits);
  for (u32 i = 0; i < g_loop_hit_slots; i++)
    if (hits[i] != seen[i]) {
      LOG("shaders: ERROR %u invocation(s) of %s shader %016llx hit the runaway-loop bound (%u steps) and "
          "returned "
          "unfinished: a translation bug or bad input. Dump it with the shader dump debug option\n",
          hits[i] - seen[i], sn[g_loop_hit_stage[i] % 6], (unsigned long long)g_loop_hit_hash[i],
          g_loop_limit);
      seen[i] = hits[i];
    }
}

static void frame_stats(void) {
  loop_hit_check();
  gp_frame_end();
  wd_pass(NULL, 0);
  u64 now = plat_ns();
  if (!g_fr_t0) {
    g_fr_t0 = now;
    memset(g_tm, 0, sizeof g_tm);
    g_fr_shnew = st_sh_new;
    return;
  }
  u64 dt = now - g_fr_t0;
  g_fr_t0 = now;
  if (dt > g_fr_max)
    g_fr_max = dt;
  if (dt > 120000000ull && g_rf && g_fr_slow < 300) {
    g_fr_slow++;
    u32 pend = __atomic_load_n(&wq_hi.t, __ATOMIC_RELAXED) - __atomic_load_n(&wq_hi.h, __ATOMIC_RELAXED);
    fprintf(g_rf,
            "   slow frame %.0f ms (GPU thread: shaders %.0f+%.0f, state %.0f, textures %.0f, buffers %.0f, "
            "driver %.0f, present %.0f ms) new shaders %llu, queued %u\n",
            dt / 1e6, g_tm[TM_SH] / 1e6, g_tm[TM_SHREADY] / 1e6, g_tm[TM_STATE] / 1e6, g_tm[TM_TEX] / 1e6,
            (g_tm[TM_BUF] + g_tm[TM_CB] + g_tm[TM_GB]) / 1e6, g_tm[TM_DRAW] / 1e6, g_tm[TM_SWAP] / 1e6,
            (unsigned long long)(st_sh_new - g_fr_shnew), pend);
  }
  rd_swap += g_tm[TM_SWAP];
  for (int k = 0; k < TM_N; k++) {
    g_tmp[k] += g_tm[k];
    g_tm[k] = 0;
  }
  g_fr_shnew = st_sh_new;
  { /* resolution edited in the ini while running: apply now */
    if (!g_opt_resdyn && p_cis && (g_scale > g_opt_resf + 0.01f || g_scale < g_opt_resf - 0.01f))
      rt_rescale(g_opt_resf);
  }
  res_dyn_step();
}
