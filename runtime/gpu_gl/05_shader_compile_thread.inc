/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ shader compile thread
   second shared context that compiles + links, so the GPU thread never blocks on the driver compiler. draws
   whose program isn't ready yet get skipped for a few frames */
static int prog_cached(Sh* vs, Sh* fs) {
  pcache_init();
  if (g_pcache <= 0)
    return 0;
  char path[160];
  snprintf(path, sizeof path, "shader_cache/%s_%016llx.bin", g_pc_tag, (unsigned long long)prog_key(vs, fs));
  FILE* f = fopen(path, "rb");
  if (!f)
    return 0;
  fclose(f);
  return 1;
}

typedef struct WJob {
  const char* vs;
  const char* fs;
  char* own_vs;
  char* own_fs;
  u64 key;
  volatile int state;
  GLuint prog;
  int keep;
  int sep;
  GLenum stype;
  char log[1536];
  int try_bin;
  char bin_path[160];
  GLint loc[2];
} WJob;

/* uniform locations are looked up here on the compile thread's own context, on the GPU thread every
   glGetUniformLocation waited for the whole GL queue */
static void job_locs(WJob* j, GLuint p) {
  if (j->sep) {
    j->loc[0] = glGetUniformLocation(
        p, (j->stype == GL_VERTEX_SHADER || j->stype == GL_GEOMETRY_SHADER) ? "swr_vp" : "swr_at");
    j->loc[1] = -1;
  } else {
    j->loc[0] = glGetUniformLocation(p, "swr_vp");
    j->loc[1] = glGetUniformLocation(p, "swr_at");
  }
}

#define WQN 8192
typedef struct {
  WJob* volatile e[WQN];
  volatile u32 h, t;
} WRing;

static WRing wq_hi, wq_lo;
static volatile int g_worker;
static volatile u64 g_cmp_ns, g_cmp_n, g_cmp_max, g_bin_n,
    g_bin_ns; /* 0 not started, 1 running, -1 unavailable */
static int wr_push(WRing* r, WJob* j) {
  u32 t = __atomic_load_n(&r->t, __ATOMIC_RELAXED), h = __atomic_load_n(&r->h, __ATOMIC_ACQUIRE);
  if (t - h >= WQN)
    return 0;
  r->e[t % WQN] = j;
  __atomic_store_n(&r->t, t + 1, __ATOMIC_RELEASE);
  return 1;
}

static WJob* wr_pop(WRing* r) {
  u32 h = __atomic_load_n(&r->h, __ATOMIC_RELAXED), t = __atomic_load_n(&r->t, __ATOMIC_ACQUIRE);
  if (h == t)
    return NULL;
  WJob* j = r->e[h % WQN];
  __atomic_store_n(&r->h, h + 1, __ATOMIC_RELEASE);
  return j;
}

/* some drivers crash while compiling or linking one shader (intel on SMO's cutscenes). the program gets
   remembered and skipped next time, so that effect is missing instead of the game closing */
/* per compile thread, the crash handler on that thread reads it with plat_guard_get() */
typedef struct {
  plat_jmpbuf jb;
  u64 key;
  const char* vs;
  const char* fs;
  WJob* job;
} CmpGuard;
static u64 g_bad_keys[64];
static int g_nbad = -1;
static int g_excl; /* 1: driver exclusive mode (intel on windows) */
static volatile int g_shp_on; /* 1: shaders compile in the helper process (shader_proc.c) */
static const char* bad_prefix(void) {
  return g_shp_on ? "crashp_" : g_excl ? "crashx_" : "crash_";
}
static void bad_keys_load(void) {
  if (g_nbad >= 0)
    return;
  g_nbad = 0;
  PDir d;
  if (plat_dir_open(&d, "shader_cache"))
    return;
  /* in exclusive mode the old crash_ files don't count, those came from the compile threads racing each other
     and most of them are fine shaders. with the helper process only crashp_ counts: every version of it
     crashed there */
  const char* pre = bad_prefix();
  size_t pl = strlen(pre);
  while (plat_dir_next(&d))
    if (!strncmp(d.name, pre, pl) && g_nbad < 64) {
      unsigned long long k = 0;
      if (sscanf(d.name + pl, "%llx", &k) == 1 && k)
        g_bad_keys[g_nbad++] = k;
    }
  plat_dir_close(&d);
  if (g_nbad)
    LOG("shaders: %d shader(s) crashed the video driver before and will be skipped "
        "(shader_cache/crash_*.txt)\n",
        g_nbad);
}

static int bad_key(u64 k) {
  for (int i = 0; i < g_nbad; i++)
    if (g_bad_keys[i] == k)
      return 1;
  return 0;
}

static void crash_file(u64 k, const char* a, const char* b) {
  plat_mkdir("shader_cache");
  char p[200];
  snprintf(p, sizeof p, "shader_cache/%s%016llx.txt", bad_prefix(), (unsigned long long)k);
  FILE* f = fopen(p, "w");
  if (f) {
    fprintf(f, "// this program crashed the video driver. delete this file to try it again\n");
    if (a)
      fputs(a, f);
    if (b) {
      fputs("\n// ----\n", f);
      fputs(b, f);
    }
    fclose(f);
  }
}

void gpu_crash_note(void) {
  CmpGuard* g = (CmpGuard*)plat_guard_get();
  u64 k = g ? g->key : 0;
  if (!k)
    return;
  /* only the first crash of a run goes on the list. after it the driver is broken and anything crashes, those
     shaders are fine */
  static volatile int nsaved;
  if (__atomic_add_fetch(&nsaved, 1, __ATOMIC_RELAXED) > 1) {
    logf_(0, "  the video driver crashed again on %016llx (not saved, the driver was already broken)\n",
          (unsigned long long)k);
    return;
  }
  logf_(0,
        "  the video driver crashed while compiling/linking shader program %016llx; it will be skipped from "
        "now on\n",
        (unsigned long long)k);
  crash_file(k, g->vs, g->fs);
}

/* ---- the helper process (shader_proc.c) */
int shp_compile(int slot, int sep, unsigned stype, const char* vs, const char* fs, unsigned* fmt, void** bin,
                unsigned* len, char* log, int logn);
int shp_init(const char* id);
static volatile int g_shp_ok, g_shp_crash;
static u64 g_shp_saved[8];
static volatile int g_shp_nsaved; /* skip list entries from this run */

static char* str_repl(const char* src, const char* from, const char* to) {
  size_t fl = strlen(from), tl = strlen(to), n = 0;
  for (const char* q = src; (q = strstr(q, from)); q += fl)
    n++;
  char* o = malloc(strlen(src) + n * (tl > fl ? tl - fl : 0) + 1);
  char* w = o;
  for (const char* q = src;;) {
    const char* m = strstr(q, from);
    if (!m) {
      strcpy(w, q);
      break;
    }
    memcpy(w, q, m - q);
    w += m - q;
    memcpy(w, to, tl);
    w += tl;
    q = m + fl;
  }
  return o;
}

/* simpler versions for a driver that crashes on the real one. every shader intel crashed on was a vertex
   shader, and precise/invariant and the gl_PerVertex block are what only those have. 1: no precise/invariant,
   2: no block either */
static char* glsl_relax(const char* s, int lv) {
  char* a = str_repl(s, "invariant gl_Position;\n", "");
  char* b = str_repl(a, "invariant ", "");
  free(a);
  a = str_repl(b, "precise ", "");
  free(b);
  if (lv >= 2) {
    b = str_repl(a, "out gl_PerVertex { vec4 gl_Position; float gl_PointSize; float gl_ClipDistance[8]; };\n",
                 "out float gl_ClipDistance[8];\n");
    free(a);
    a = b;
  }
  return a;
}

/* compiles j in the helper: as it is, and the simpler versions if the driver crashes on it.
   1 ok (the binary is in bin), 2 failed or skipped (j->log says why), 0 no helper: compile it here */
static int shp_job(WJob* j, int slot, u32* fmt, void** bin, u32* len) {
  const char* a = j->vs;
  const char* b = j->sep ? NULL : j->fs;
  int r = -1, crashed = 0, broken = 0;
  for (int t = 0; t < 3 && r == -1; t++) {
    char* ra = t ? glsl_relax(a, t) : NULL;
    char* rb = t && b ? glsl_relax(b, t) : NULL;
    r = shp_compile(slot, j->sep, j->stype, ra ? ra : a, rb ? rb : b, fmt, bin, len, j->log, sizeof j->log);
    free(ra);
    free(rb);
    if (r == -1) {
      crashed = 1;
      int nc = __atomic_add_fetch(&g_shp_crash, 1, __ATOMIC_RELAXED);
      LOG("shaders: the video driver crashed on %016llx in the helper process (the game is fine)%s\n",
          (unsigned long long)j->key, t < 2 ? ", trying a simpler version of it" : "");
      if (nc >= 6 && !g_shp_ok) {
        g_shp_on = 0;
        broken = 1;
        LOG("shaders: the helper process crashes on every shader, compiling in the game instead\n");
        /* then those weren't the shaders' fault */
        for (int i = 0; i < g_shp_nsaved && i < 8; i++) {
          char p[200];
          snprintf(p, sizeof p, "shader_cache/crashp_%016llx.txt", (unsigned long long)g_shp_saved[i]);
          remove(p);
        }
        break;
      }
    } else if (r == 1 && t)
      LOG("shaders: %016llx compiled without %s, the driver only crashed on the full version\n",
          (unsigned long long)j->key,
          t == 1 ? "precise/invariant" : "precise/invariant and the gl_PerVertex block");
  }
  if (broken)
    return 0;
  if (r < 0 && crashed) {
    crash_file(j->key, j->vs, j->sep ? NULL : j->fs);
    {
      int i = __atomic_fetch_add(&g_shp_nsaved, 1, __ATOMIC_RELAXED);
      if (i < 8)
        g_shp_saved[i] = j->key;
    }
    snprintf(j->log, sizeof j->log,
             "skipped: the video driver crashes on every version of it (in the helper process, the game kept "
             "going)");
    return 2;
  }
  if (r < 0) {
    if (g_shp_on) {
      g_shp_on = 0;
      LOG("shaders: the helper process stopped working, compiling in the game instead\n");
    }
    return 0;
  }
  if (r == 0)
    return 2;
  __atomic_add_fetch(&g_shp_ok, 1, __ATOMIC_RELAXED);
  if (g_pcache > 0) {
    char path[160];
    snprintf(path, sizeof path, "shader_cache/%s_%s%016llx.bin", g_pc_tag, j->sep ? "s" : "",
             (unsigned long long)j->key);
    FILE* f = fopen(path, "wb");
    if (f) {
      u32 fm = *fmt, ln = *len;
      fwrite(&fm, 4, 1, f);
      fwrite(&ln, 4, 1, f);
      fwrite(*bin, 1, *len, f);
      fclose(f);
    }
  }
  return 1;
}

/* several compile threads pop from the same rings */
static volatile u32 g_wq_lk;
static WJob* wq_next(int* lo) {
  while (__atomic_exchange_n(&g_wq_lk, 1, __ATOMIC_ACQUIRE))
    plat_yield();
  WJob* j = wr_pop(&wq_hi);
  *lo = 0;
  if (!j) {
    j = wr_pop(&wq_lo);
    *lo = 1;
  }
  __atomic_store_n(&g_wq_lk, 0, __ATOMIC_RELEASE);
  return j;
}

static volatile int g_nworkers;
static const char* volatile g_wk_phase;
static volatile u64 g_wk_t0; /* first compile thread, for the stall report */
#define WK_PHASE(first, s)                                                                                   \
  do {                                                                                                       \
    if (first) {                                                                                             \
      g_wk_phase = (s);                                                                                      \
      g_wk_t0 = plat_ns();                                                                                   \
    }                                                                                                        \
  } while (0)

static void shader_worker(void* arg) {
  int first = arg == NULL, slot = (int)(size_t)arg;
  if (!backend_gl_worker_current()) {
    if (first)
      __atomic_store_n(&g_worker, -1, __ATOMIC_RELEASE);
    return;
  }
  __atomic_add_fetch(&g_nworkers, 1, __ATOMIC_ACQ_REL);
  if (first)
    __atomic_store_n(&g_worker, 1, __ATOMIC_RELEASE);
  /* only use the cpu the game isn't using */
  if (g_opt_cmp_low)
    plat_thread_low_priority();
  for (;;) {
    static __thread u32 idle;
    int lo = 0;
    WJob* j = wq_next(&lo);
    if (!j) {
      WK_PHASE(first, NULL);
      plat_sleep_ns(idle < 200 ? 1000000 : 8000000);
      if (idle < 200)
        idle++;
      continue;
    } /* idle for a while: poll less, the game can use that cpu */
    idle = 0;
    WK_PHASE(first, "waiting for the driver lock");
    /* intel's driver crashes inside glLinkProgram on some of SMO's shaders (null pointer in the driver). the
       crash comes back here, the shader gets marked failed and saved to the skip list and the game keeps
       going without that effect */
    static __thread CmpGuard cg;
    static __thread int lk;
    cg.job = j;
    cg.key = 0;
    cg.vs = NULL;
    cg.fs = NULL;
    if (plat_guard_set(cg.jb)) {
      WJob* cj = cg.job;
      plat_guard_enter(NULL);
      if (lk) {
        lk = 0;
        glq_drv_unlock();
      }
      snprintf(cj->log, sizeof cj->log, "the video driver crashed compiling it (recovered)");
      cj->prog = 0;
      __atomic_store_n(&cj->state, 2, __ATOMIC_RELEASE);
      {
        static volatile int nrec;
        if (__atomic_add_fetch(&nrec, 1, __ATOMIC_RELAXED) <= 8)
          LOG("shaders: the video driver crashed on program %016llx, skipped it and kept going\n",
              (unsigned long long)cj->key);
      }
      continue;
    }
    lk = glq_drv_lock();
    WK_PHASE(first, j->try_bin ? "loading a cached shader" : "in the driver");
    plat_guard_enter(&cg);
    u64 tc0 = plat_ns();
    if (j->try_bin) { /* disk binary, loaded here instead of on the GPU thread */
      FILE* f = fopen(j->bin_path, "rb");
      GLuint p = 0;
      GLint ok = 0;
      if (f) {
        u32 fmt = 0, len = 0;
        if (fread(&fmt, 4, 1, f) == 1 && fread(&len, 4, 1, f) == 1 && len && len < (64u << 20)) {
          void* b = malloc(len);
          if (fread(b, 1, len, f) == len) {
            p = glCreateProgram();
            p_glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
            p_glProgramBinary(p, fmt, b, (GLsizei)len);
            glGetProgramiv(p, GL_LINK_STATUS, &ok);
            if (!ok) {
              glDeleteProgram(p);
              p = 0;
            }
          }
          free(b);
        }
        fclose(f);
      }
      if (ok) {
        job_locs(j, p);
        glFinish();
        u64 dt = plat_ns() - tc0;
        __atomic_add_fetch(&g_bin_ns, dt, __ATOMIC_RELAXED);
        __atomic_add_fetch(&g_bin_n, 1, __ATOMIC_RELAXED);
        plat_guard_enter(NULL);
        if (lk) {
          lk = 0;
          glq_drv_unlock();
        }
        j->prog = p;
        __atomic_store_n(&j->state, 1, __ATOMIC_RELEASE);
        continue;
      }
      while (glGetError() != GL_NO_ERROR) {
      }
    }
    if (bad_key(j->key)) {
      plat_guard_enter(NULL);
      if (lk) {
        lk = 0;
        glq_drv_unlock();
      }
      snprintf(j->log, sizeof j->log, "skipped: it crashed the video driver in an earlier run");
      j->prog = 0;
      __atomic_store_n(&j->state, 2, __ATOMIC_RELEASE);
      continue;
    }
    if (g_shp_on) { /* compiled in the helper process, only its binary gets loaded here. the driver lock isn't
                       held while waiting */
      plat_guard_enter(NULL);
      if (lk) {
        lk = 0;
        glq_drv_unlock();
      }
      WK_PHASE(first, "waiting for the helper process");
      u32 fmt = 0, len = 0;
      void* bin = NULL;
      int r = shp_job(j, slot, &fmt, &bin, &len);
      if (r == 2 || (r == 1 && !j->keep)) {
        free(bin);
        j->prog = 0;
        __atomic_store_n(&j->state, r, __ATOMIC_RELEASE);
        if (lo)
          plat_sleep_ns(2000000);
        continue;
      }
      WK_PHASE(first, "waiting for the driver lock");
      lk = glq_drv_lock();
      WK_PHASE(first, "loading the helper's binary");
      plat_guard_enter(&cg);
      if (r == 1) {
        cg.key = j->key;
        GLuint p = glCreateProgram();
        if (j->sep)
          p_glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
        p_glProgramBinary(p, fmt, bin, (GLsizei)len);
        free(bin);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (ok) {
          job_locs(j, p);
          glFinish();
          u64 dt = plat_ns() - tc0;
          __atomic_add_fetch(&g_cmp_ns, dt, __ATOMIC_RELAXED);
          __atomic_add_fetch(&g_cmp_n, 1, __ATOMIC_RELAXED);
          if (dt > g_cmp_max)
            g_cmp_max = dt;
          cg.key = 0;
          plat_guard_enter(NULL);
          if (lk) {
            lk = 0;
            glq_drv_unlock();
          }
          j->prog = p;
          __atomic_store_n(&j->state, 1, __ATOMIC_RELEASE);
          if (lo)
            plat_sleep_ns(2000000);
          continue;
        }
        glDeleteProgram(p);
        while (glGetError() != GL_NO_ERROR) {
        }
        cg.key = 0;
        if (g_shp_on) {
          g_shp_on = 0;
          LOG("shaders: the driver doesn't load the helper's program binaries, compiling in the game "
              "instead\n");
        }
      }
      /* no helper: compiled below */ }
      cg.vs = j->vs;
      cg.fs = j->sep ? NULL : j->fs;
      cg.key = j->key;
      GLuint a = glCreateShader(j->sep ? j->stype : GL_VERTEX_SHADER),
             b = j->sep ? 0 : glCreateShader(GL_FRAGMENT_SHADER);
      const char* s1 = j->vs;
      const char* s2 = j->fs;
      glShaderSource(a, 1, &s1, NULL);
      glCompileShader(a);
      if (b) {
        glShaderSource(b, 1, &s2, NULL);
        glCompileShader(b);
      }
      GLuint p = glCreateProgram();
      glAttachShader(p, a);
      if (b)
        glAttachShader(p, b);
      if (j->sep)
        p_glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
      if (g_pcache > 0)
        p_glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
      glLinkProgram(p);
      GLint ok = 0;
      glGetProgramiv(p, GL_LINK_STATUS, &ok);
      if (!ok) {
        GLint c = 1;
        char e[1024];
        e[0] = 0;
        glGetShaderiv(a, GL_COMPILE_STATUS, &c);
        if (!c) {
          glGetShaderInfoLog(a, sizeof e, NULL, e);
          snprintf(j->log, sizeof j->log, "%s: %s",
                   j->sep ? (j->stype == GL_VERTEX_SHADER     ? "VS"
                             : j->stype == GL_GEOMETRY_SHADER ? "GS"
                                                              : "FS")
                          : "VS",
                   e);
        } else if (b && (glGetShaderiv(b, GL_COMPILE_STATUS, &c), !c)) {
          glGetShaderInfoLog(b, sizeof e, NULL, e);
          snprintf(j->log, sizeof j->log, "FS: %s", e);
        } else
          glGetProgramInfoLog(p, sizeof j->log, NULL, j->log);
        glDeleteProgram(p);
        p = 0;
      } else if (g_pcache > 0) {
        GLint len = 0;
        glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &len);
        if (len > 0) {
          void* bb = malloc(len);
          GLenum fmt = 0;
          GLsizei got = 0;
          p_glGetProgramBinary(p, len, &got, &fmt, bb);
          char path[160];
          snprintf(path, sizeof path, "shader_cache/%s_%s%016llx.bin", g_pc_tag, j->sep ? "s" : "",
                   (unsigned long long)j->key);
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
      glDeleteShader(a);
      if (b)
        glDeleteShader(b); /* flagged for deletion, freed together with the program */
      if (p)
        job_locs(j, p);
      if (p && !j->keep) {
        glDeleteProgram(p);
        p = 0;
      }
      glFinish();
      {
        u64 dt = plat_ns() - tc0;
        __atomic_add_fetch(&g_cmp_ns, dt, __ATOMIC_RELAXED);
        __atomic_add_fetch(&g_cmp_n, 1, __ATOMIC_RELAXED);
        if (dt > g_cmp_max)
          g_cmp_max = dt;
      }
      cg.key = 0;
      plat_guard_enter(NULL);
      if (lk) {
        lk = 0;
        glq_drv_unlock();
      }
      j->prog = p;
      __atomic_store_n(&j->state, ok ? 1 : 2, __ATOMIC_RELEASE);
      if (lo)
        plat_sleep_ns(2000000); /* background work yields to the game */
  }
}

static void worker_start(void) {
  {
    const char* e = getenv("SWR_DRV_EXCL");
    int want = e ? atoi(e) : g_opt_drv_excl >= 0 ? g_opt_drv_excl : 0;
#ifdef _WIN32
    if (!e && g_opt_drv_excl < 0) {
      const char* v = (const char*)glGetString(GL_VENDOR);
      if (v && strstr(v, "Intel"))
        want = 1;
    }
#endif
    if (want) {
      if (glq_active()) {
        glq_excl();
        g_excl = 1;
        LOG("shaders: driver exclusive mode (compiling and drawing take turns inside the driver, intel "
            "crashes otherwise)\n");
      } else {
        g_opt_shader_thread = 0;
      }
    }
  }
  /* intel on windows: the shaders compile in a helper process once the driver crashed on one in this game (a
     crash_ file in shader_cache), then only the helper goes. it isn't on from the start: tomodachi froze on
     intel HD a few seconds after its first compute with it on, and most games never crash the driver */
  {
    const char* e = getenv("SWR_SHADER_PROC");
    int crashed = 0;
    {
      PDir d;
      if (!plat_dir_open(&d, "shader_cache")) {
        while (plat_dir_next(&d))
          if (!strncmp(d.name, "crashx_", 7) || !strncmp(d.name, "crashp_", 7))
            crashed = 1;
        plat_dir_close(&d);
      }
    }
    int want = e ? atoi(e) : g_opt_shader_proc >= 0 ? g_opt_shader_proc : g_excl && crashed;
    pcache_init();
    if (want && g_pcache > 0 && g_opt_shader_thread && !getenv("SWR_SYNC_SHADERS")) {
      char id[512];
      const char* v = (const char*)glGetString(GL_VENDOR);
      const char* r = (const char*)glGetString(GL_RENDERER);
      const char* x = (const char*)glGetString(GL_VERSION);
      snprintf(id, sizeof id, "%s|%s|%s", v ? v : "", r ? r : "", x ? x : "");
      int st = shp_init(id);
      if (!st) {
        g_shp_on = 1;
        LOG("shaders: compiled in a helper process (if the video driver crashes on one, only the helper "
            "closes and the game keeps going)\n");
      } else
        LOG("shaders: the helper process %s, shaders compile in the game\n",
            st == -3 ? "got another GPU or no program binaries" : "did not start");
    } else if (g_excl && !e && g_opt_shader_proc < 0)
      LOG("shaders: compiled in the game (if the video driver ever crashes on one, the next run compiles "
          "them in a helper process)\n");
  }
  bad_keys_load();
  if (getenv("SWR_SYNC_SHADERS") || !g_opt_shader_thread) {
    g_worker = -1;
    LOG("shaders: compiler thread off (shader_thread=0): shaders compile on the GPU thread\n");
    return;
  }
  if (plat_thread(shader_worker, NULL, 8u << 20)) {
    g_worker = -1;
    return;
  }
  u64 t0 = plat_ns();
  while (!__atomic_load_n(&g_worker, __ATOMIC_ACQUIRE) && plat_ns() - t0 < 2000000000ull)
    plat_sleep_ns(1000000);
  if (g_worker != 1)
    g_worker = -1;
  /* AMD and intel compile one shader per thread and take 100-200 ms each on big ones, so a burst of new
     shaders kept draws waiting for seconds. more compile threads on cpus with the cores for it, each one gets
     its own shared context */
  if (g_worker == 1) {
    int nc = plat_ncpu(), extra = g_excl && !g_shp_on ? 0 : nc >= 12 ? 2 : nc >= 6 ? 1 : 0;
    const char* e = getenv("SWR_SHADER_THREADS");
    if (e) {
      extra = atoi(e) - 1;
      if (extra < 0)
        extra = 0;
      if (extra > 2)
        extra = 2;
    }
    for (int i = 0; i < extra; i++)
      plat_thread(shader_worker, (void*)(size_t)(i + 1), 8u << 20);
    u64 t1 = plat_ns();
    while (__atomic_load_n(&g_nworkers, __ATOMIC_ACQUIRE) < 1 + extra && plat_ns() - t1 < 500000000ull)
      plat_sleep_ns(1000000);
  }
  LOG("shaders: %d compiler thread(s) %s\n", g_worker == 1 ? g_nworkers : 0,
      g_worker == 1 ? "active (shaders compile in the background without freezing the game)"
                    : "not available (shaders compile on the GPU thread)");
}
