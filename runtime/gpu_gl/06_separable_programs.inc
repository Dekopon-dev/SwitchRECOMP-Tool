/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ separable programs
   one program per shader stage, compiled once. draws just bind the stages instead of linking every vs+fs
   combination */
static int g_sep = -1;
static GLuint g_pipe;
static int g_pipe_on;
static GLuint g_pipe_vs, g_pipe_gs, g_pipe_fs;
typedef void(APIENTRY* PFN_UPS_)(GLuint, GLbitfield, GLuint);
typedef void(APIENTRY* PFN_BPP_)(GLuint);
typedef void(APIENTRY* PFN_GPP_)(GLsizei, GLuint*);
static PFN_UPS_ p_ups;
static PFN_BPP_ p_bpp;

static void sh_uloc(Sh* s) {
  s->uloc = s->sp
                ? glGetUniformLocation(s->sp, (s->stage == ST_VS || s->stage == ST_GS) ? "swr_vp" : "swr_at")
                : -1;
}

static int sh_sep_ready(Sh* s) {
  if (s->sps >= 2)
    return 1;
  if (s->sps == 1) {
    int st = __atomic_load_n(&s->sj->state, __ATOMIC_ACQUIRE);
    if (!st)
      return 0;
    struct WJob* j = s->sj;
    s->sj = NULL;
    if (st == 1) {
      s->sp = j->prog;
      s->sps = 2;
      pack_add_sh(j->key, s);
      s->uloc = j->loc[0];
      free(j);
      return 1;
    } else {
      s->sp = 0;
      s->sps = 3;
      WARN("shader %016llx (stage %d) failed to compile: %s\n", (unsigned long long)s->hash, s->stage,
           j->log);
      static int nd;
      if (nd < 16 && s->src) {
        nd++;
        plat_mkdir("captures");
        plat_mkdir("captures/failed");
        char fp[200];
        snprintf(fp, sizeof fp, "captures/failed/%016llx_%s.glsl", (unsigned long long)s->hash,
                 s->stage == ST_VS   ? "vs"
                 : s->stage == ST_GS ? "gs"
                                     : "fs");
        FILE* f = fopen(fp, "w");
        if (f) {
          fputs(s->src, f);
          fclose(f);
        }
      }
    }
    free(j);
    sh_uloc(s);
    return 1;
  }
  s->sps = 3;
  if (s->failed || !s->src)
    return 1;
  u64 key = sh_key(s);
  pcache_init();
  if (g_worker == 1) { /* disk binary or compile, both on the compile thread */
    struct WJob* j = calloc(1, sizeof *j);
    j->vs = s->src;
    j->key = key;
    j->keep = 1;
    j->sep = 1;
    j->stype = shader_gl_type(s->stage);
    if (g_pcache > 0) {
      j->try_bin = 1;
      snprintf(j->bin_path, sizeof j->bin_path, "shader_cache/%s_s%016llx.bin", g_pc_tag,
               (unsigned long long)key);
    }
    if (wr_push(&wq_hi, j)) {
      s->sj = j;
      s->sps = 1;
      return 0;
    }
    free(j);
  }
  if (g_pcache > 0) {
    char path[160];
    snprintf(path, sizeof path, "shader_cache/%s_s%016llx.bin", g_pc_tag, (unsigned long long)key);
    FILE* f = fopen(path, "rb");
    if (f) {
      u32 fmt = 0, len = 0;
      if (fread(&fmt, 4, 1, f) == 1 && fread(&len, 4, 1, f) == 1 && len && len < (64u << 20)) {
        void* b = malloc(len);
        if (fread(b, 1, len, f) == len) {
          GLuint p = glCreateProgram();
          p_glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
          p_glProgramBinary(p, fmt, b, (GLsizei)len);
          GLint ok = 0;
          glGetProgramiv(p, GL_LINK_STATUS, &ok);
          if (ok) {
            free(b);
            fclose(f);
            s->sp = p;
            s->sps = 2;
            sh_uloc(s);
            pack_add_sh(key, s);
            return 1;
          }
          glDeleteProgram(p);
        }
        free(b);
      }
      fclose(f);
    }
  }
  struct WJob* j = calloc(1, sizeof *j);
  j->vs = s->src;
  j->key = key;
  j->keep = 1;
  j->sep = 1;
  j->stype = shader_gl_type(s->stage);
  if (g_worker == 1 && wr_push(&wq_hi, j)) {
    s->sj = j;
    s->sps = 1;
    return 0;
  }
  /* no compile thread, do it inline */
  GLuint a = glCreateShader(j->stype);
  const char* s1 = s->src;
  glShaderSource(a, 1, &s1, NULL);
  glCompileShader(a);
  GLuint p = glCreateProgram();
  glAttachShader(p, a);
  p_glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
  if (g_pcache > 0)
    p_glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
  glLinkProgram(p);
  glDeleteShader(a);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    glGetProgramInfoLog(p, sizeof j->log, NULL, j->log);
    WARN("shader %016llx failed to compile: %s\n", (unsigned long long)s->hash, j->log);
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
      snprintf(path, sizeof path, "shader_cache/%s_s%016llx.bin", g_pc_tag, (unsigned long long)key);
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
  free(j);
  s->sp = p;
  s->sps = p ? 2 : 3;
  sh_uloc(s);
  if (p)
    pack_add_sh(key, s);
  return 1;
}

static void sep_init(void) {
  g_sep = 0;
  if (getenv("SWR_NO_SEP") || !p_glProgramParameteri)
    goto out;
  p_ups = (PFN_UPS_)backend_gl_proc("glUseProgramStages");
  p_bpp = (PFN_BPP_)backend_gl_proc("glBindProgramPipeline");
  PFN_GPP_ gpp = (PFN_GPP_)backend_gl_proc("glGenProgramPipelines");
  if (!p_ups || !p_bpp || !gpp)
    goto out;
  gpp(1, &g_pipe);
  if (g_pipe)
    g_sep = 1;
out:
  LOG("shaders: %s\n",
      g_sep ? "one program per shader (each shader is compiled only once)" : "one program per combination");
}

typedef struct Prog {
  Sh* vs;
  Sh* fs;
  GLuint p;
  GLint vp_loc, at_loc;
  int pending;
  WJob* job;
  struct Prog* next;
} Prog;

static Prog* progs[512];

static Prog* program_get(Sh* vs, Sh* fs) {
  u32 k = (u32)((((size_t)vs) >> 4) ^ (((size_t)fs) >> 6)) & 511;
  for (Prog* p = progs[k]; p; p = p->next)
    if (p->vs == vs && p->fs == fs)
      return p;
  Prog* p = calloc(1, sizeof *p);
  p->vs = vs;
  p->fs = fs;
  if (g_worker == 1 && vs && fs && !vs->failed && !fs->failed && vs->src && fs->src && !prog_cached(vs, fs)) {
    WJob* j = calloc(1, sizeof *j);
    j->vs = vs->src;
    j->fs = fs->src;
    j->key = prog_key(vs, fs);
    j->keep = 1;
    if (wr_push(&wq_hi, j)) {
      p->job = j;
      p->next = progs[k];
      progs[k] = p;
      return p;
    }
    free(j);
  }
  p->p = prog_build(vs, fs, &p->pending);
  if (!p->pending) {
    p->vp_loc = p->p ? glGetUniformLocation(p->p, "swr_vp") : -1;
    p->at_loc = p->p ? glGetUniformLocation(p->p, "swr_at") : -1;
  }
  p->next = progs[k];
  progs[k] = p;
  return p;
}

/* 1 = ready, 0 = driver still compiling (skip the draw) */
static int program_ready(Prog* p) {
  if (p->job) {
    int s = __atomic_load_n(&p->job->state, __ATOMIC_ACQUIRE);
    if (!s)
      return 0;
    WJob* j = p->job;
    p->job = NULL;
    if (s == 1) {
      p->p = j->prog;
      pack_add(j->key, p->vs, p->fs);
      p->vp_loc = j->loc[0];
      p->at_loc = j->loc[1];
    } else {
      p->p = 0;
      WARN("GL link (thread): %s\n", j->log);
      static int nd;
      if (nd < 12) {
        nd++;
        plat_mkdir("captures");
        plat_mkdir("captures/failed");
        char fp[200];
        snprintf(fp, sizeof fp, "captures/failed/%016llx_vs.glsl", (unsigned long long)p->vs->hash);
        FILE* f = fopen(fp, "w");
        if (f) {
          fputs(p->vs->src, f);
          fclose(f);
        }
        snprintf(fp, sizeof fp, "captures/failed/%016llx_fs.glsl", (unsigned long long)p->fs->hash);
        f = fopen(fp, "w");
        if (f) {
          fputs(p->fs->src, f);
          fclose(f);
        }
      }
    }
    free(j);
    return 1;
  }
  if (!p->pending)
    return 1;
  GLint done = 0;
  glGetProgramiv(p->p, GL_COMPLETION_STATUS_KHR, &done);
  if (!done)
    return 0;
  p->pending = 0;
  p->p = prog_finish(p->vs, p->fs, p->p);
  p->vp_loc = p->p ? glGetUniformLocation(p->p, "swr_vp") : -1;
  p->at_loc = p->p ? glGetUniformLocation(p->p, "swr_at") : -1;
  return 1;
}
