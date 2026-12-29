/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ shaders and programs */
struct WJob;
typedef struct Sh {
  u64 hash;
  u32 key2;
  int stage;
  GLuint gl;
  ShaderInfo si;
  struct Sh* next;
  int failed;
  char* src;
  GLuint sp;
  GLint uloc;
  int sps;
  struct WJob* sj;
  u32 clen;
  u64 qh;
  float lu[4];
  int lu_ok;
  u64 skey;
} Sh; /* sp: this shader's own separable program */

static Sh* shh[1024];
/* per address cache. shader_hash walks the whole program (~50us per stage per draw on big shaders), inside
   one submit a quick hash of the same range is enough */
typedef struct {
  u64 gva, cpu;
  u32 key2, epoch, chk;
  int stage;
  Sh* s;
} ShA;
static int g_ww;
static int ww_dirty(u64 ga, u64 len, u32 since);

static ShA sha[4096];
static u64 st_sh_fast;
static int g_sh_bind;
static u32* g_last_r3d;
static u32 g_gs_input_vertices;
static int sh_cb_read(u32 idx, u32 off, u32* out);
static void sh_dump_cbs(u64 h);
static u32 g_fs_rtk, g_fs_rtm, g_fs_rts; /* FS integer output key */
static void aw_write(const char* path, const void* d, size_t n, int append);
static GLenum shader_gl_type(int stage) {
  return stage == ST_VS    ? GL_VERTEX_SHADER
         : stage == ST_GS  ? GL_GEOMETRY_SHADER
         : stage == ST_CS  ? GL_COMPUTE_SHADER
         : stage == ST_TCS ? GL_TESS_CONTROL_SHADER
         : stage == ST_TES ? GL_TESS_EVALUATION_SHADER
                           : GL_FRAGMENT_SHADER;
}

/* common end stuff: alpha test for the FS, Y flip for the VS */
static char* sh_post(char* src, int stage) {
  /* alpha test: discard before every return */
  if (stage == ST_FS && src && strstr(src, "swr_at.w") && !strstr(src, "out vec4 frag_color0")) {
    char* p = strstr(src, "void main(){");
    if (p) {
      size_t pre = p - src;
      char* ns = malloc(strlen(src) + 64);
      memcpy(ns, src, pre);
      ns[pre] = 0;
      strcat(ns, "uniform vec4 swr_at;\n");
      strcat(ns, p);
      free(src);
      src = ns;
    }
  }
  if (stage == ST_FS && src && strstr(src, "out vec4 frag_color0")) {
    char* p = strstr(src, "void main(){");
    if (p) {
      size_t pre = p - src;
      const char* fn =
          "uniform vec4 swr_at;\nbool swr_atest(float a){ int f=int(swr_at.y); float r=swr_at.z;\n"
          "  if(f==0) return false; if(f==1) return a<r; if(f==2) return a==r; if(f==3) return a<=r; "
          "if(f==4) return a>r; if(f==5) return a!=r; if(f==6) return a>=r; return true; }\n";
      char* out = malloc(strlen(src) * 2 + strlen(fn) + 64);
      memcpy(out, src, pre);
      out[pre] = 0;
      strcat(out, fn);
      char* o = out + strlen(out);
      const char* q2 = p;
      while (*q2) {
        if (!strncmp(q2, "return;", 7)) {
          o += sprintf(o, "{ if(swr_at.x!=0.0 && !swr_atest(frag_color0.w)) discard; return; }");
          q2 += 7;
        } else
          *o++ = *q2++;
      }
      *o = 0;
      free(src);
      src = out;
    }
  }
  /* geometry shaders: the viewport flip and depth range go on every emitted vertex, the VS one is skipped
   * then */
  if (stage == ST_GS && src) {
    char* p = strstr(src, "void main(){");
    if (p) {
      size_t pre = p - src;
      char* ns = malloc(strlen(src) + 512);
      memcpy(ns, src, pre);
      ns[pre] = 0;
      strcat(ns, "uniform vec4 swr_vp;\n");
      strcat(ns, p);
      free(src);
      src = ns;
      const char* fx = "{ gl_Position.y *= swr_vp.x; if(swr_vp.y!=0.0) gl_Position.z = gl_Position.z*2.0 - "
                       "gl_Position.w; EmitVertex(); }";
      char* out = malloc(strlen(src) * 3 + 64);
      char* o = out;
      const char* q2 = src;
      while (*q2) {
        if (!strncmp(q2, "EmitVertex();", 13)) {
          o += sprintf(o, "%s", fx);
          q2 += 13;
        } else
          *o++ = *q2++;
      }
      *o = 0;
      free(src);
      src = out;
    }
  }
  /* Y flip */
  if (stage == ST_VS && src && !(g_last_r3d && (g_last_r3d[M3D_SET_PIPELINE_SHADER(4)] & 1))) {
    char* p = strstr(src, "void main(){");
    if (p) {
      size_t pre = p - src;
      char* ns = malloc(strlen(src) + 512);
      memcpy(ns, src, pre);
      ns[pre] = 0;
      strcat(ns, "uniform vec4 swr_vp;\n");
      strcat(ns, p);
      free(src);
      src = ns;
      /* patch every return */
      char* out = malloc(strlen(src) * 3 + 64);
      char* o = out;
      const char* q2 = src;
      int lk = strstr(src, "bool swr_lk") != NULL;
      while (*q2) {
        if (!strncmp(q2, "return;", 7)) {
          o += sprintf(o,
                       "{ gl_Position.y *= swr_vp.x; if(swr_vp.y!=0.0) gl_Position.z = gl_Position.z*2.0 - "
                       "gl_Position.w;%s return; }",
                       lk ? " if(swr_lk) gl_Position=vec4(2.0,2.0,2.0,1.0);" : "");
          q2 += 7;
        } else
          *o++ = *q2++;
      }
      *o = 0;
      free(src);
      src = out;
    }
  }
  return src;
}

static Sh* shader_get(u64 gva_code, int stage, u32 attr_int, u32 attr_sint) {
  st_shaders++;
  g_sh_bind = stage == ST_VS ? 0 : stage == ST_GS ? 3 : 4;
  g_shader_cb_read = sh_cb_read; /* BRX table is only used to mark targets, length doesn't change */
  u32 key2 = stage == ST_VS
                 ? (attr_int ^ (attr_sint * 31) ^
                    ((g_last_r3d && (g_last_r3d[M3D_SET_PIPELINE_SHADER(4)] & 1)) ? 0xA341316Cu : 0))
             : stage == ST_GS ? (g_gs_input_vertices * 0x85EBCA6Bu)
                              : (attr_int * 0x9E3779B1u ^ attr_sint * 0x85EBCA6Bu ^ g_fs_rtk);
  ShA* ca =
      &sha[(u32)((gva_code >> 6) ^ (gva_code >> 18) ^ ((u64)key2 * 0x9E3779B1u) ^ ((u32)stage << 11)) & 4095];
  if (ca->s && ca->gva == gva_code && ca->stage == stage && ca->key2 == key2) {
    if (ca->epoch == g_submit_epoch) {
      st_sh_fast++;
      return ca->s;
    }
    Sh* s = ca->s;
    /* write tracking says nothing touched the code since the last check, so no need to hash it again (hashing
       every shader of every submit cost ~2 ms a frame on a slow cpu) */
    if (g_ww > 0 && ca->cpu && g_submit_epoch - ca->chk < 240 && gmmu_translate(gva_code) == ca->cpu &&
        !ww_dirty(ca->cpu, s->clen, ca->chk)) {
      ca->epoch = g_submit_epoch;
      st_sh_fast++;
      return s;
    }
    u8* p = gmem_ptr(gva_code, s->clen);
    u64 q;
    if (p)
      q = fast_hash(p, s->clen, 0);
    else {
      u8* t2 = malloc(s->clen ? s->clen : 1);
      gmem_read(gva_code, t2, s->clen);
      q = fast_hash(t2, s->clen, 0);
      free(t2);
    }
    if (q == s->qh) {
      ca->epoch = g_submit_epoch;
      ca->chk = g_submit_epoch;
      ca->cpu = gmmu_translate(gva_code);
      st_sh_fast++;
      return s;
    }
  }
  u8* code = gmem_ptr(gva_code, 0x10000);
  u8* tmp = NULL;
  if (!code) {
    tmp = malloc(0x10000);
    gmem_read(gva_code, tmp, 0x10000);
    code = tmp;
  }
  u32 len;
  u64 h = shader_hash(code, 0x10000, &len);
  for (Sh* s = shh[h & 1023]; s; s = s->next)
    if (s->hash == h && s->stage == stage && s->key2 == key2) {
      ca->gva = gva_code;
      ca->key2 = key2;
      ca->stage = stage;
      ca->epoch = g_submit_epoch;
      ca->chk = g_submit_epoch;
      ca->cpu = gmmu_translate(gva_code);
      ca->s = s;
      free(tmp);
      return s;
    }
  Sh* s = calloc(1, sizeof *s);
  s->hash = h;
  s->stage = stage;
  s->key2 = key2;
  st_sh_new++;
  s->clen = len;
  s->qh = fast_hash(code, len, 0);
  ca->gva = gva_code;
  ca->key2 = key2;
  ca->stage = stage;
  ca->epoch = g_submit_epoch;
  ca->chk = g_submit_epoch;
  ca->cpu = gmmu_translate(gva_code);
  ca->s = s;
  if (stage == ST_FS) {
    s->si.tex_int_mask = attr_int;
    s->si.tex_sint_mask = attr_sint;
    s->si.rt_int_mask = g_fs_rtm;
    s->si.rt_sint_mask = g_fs_rts;
  } else {
    s->si.attr_int_mask = attr_int;
    s->si.attr_sint_mask = attr_sint;
  }
  if (stage == ST_GS)
    s->si.gs_input_vertices = g_gs_input_vertices;
  char* src = shader_to_glsl(code, 0x10000, stage, &s->si);
  /* dump shaders with indirect branches (code + cbufs) for offline analysis */
  if (g_opt_diag && src && strstr(src, "uint t_ = uint(")) {
    static int nb;
    if (nb < 24) {
      nb++;
      plat_mkdir("captures");
      plat_mkdir("captures/failed");
      char fp[200];
      snprintf(fp, sizeof fp, "captures/failed/%016llx_%s.bin", (unsigned long long)h,
               stage == ST_VS ? "vs" : "fs");
      FILE* f = fopen(fp, "wb");
      if (f) {
        fwrite(code, 1, 0x10000, f);
        fclose(f);
      }
      sh_dump_cbs(h);
      u32* rr = g_last_r3d;
      if (rr) {
        snprintf(fp, sizeof fp, "captures/failed/%016llx_stages.txt", (unsigned long long)h);
        f = fopen(fp, "w");
        if (f) {
          for (int k = 0; k < 6; k++)
            fprintf(f, "slot %d: cfg=%08x offset=%08x\n", k, rr[M3D_SET_PIPELINE_SHADER(k)],
                    rr[M3D_SET_PIPELINE_PROGRAM(k)]);
          fclose(f);
        }
      }
    }
  }
  if (stage != ST_FS)
    s->si.attr_sint_mask = attr_sint;
  if (s->si.unsupported)
    WARN("shader %016llx: %d untranslated instructions (first: %s)\n", (unsigned long long)h,
         s->si.unsupported, s->si.first_unsupported);
  if (s->si.unsupported && strstr(s->si.first_unsupported, "untracked")) {
    static int nd;
    if (nd < 8) {
      nd++;
      char fp[200];
      plat_mkdir("captures");
      plat_mkdir("captures/failed");
      snprintf(fp, sizeof fp, "captures/failed/%016llx_%s.bin", (unsigned long long)h,
               stage == ST_VS ? "vs" : "fs");
      aw_write(fp, code, 0x10000, 0);
      LOG("shader %016llx saved to %s (send it so the missing texture can be analyzed)\n",
          (unsigned long long)h, fp);
    }
  }
  src = sh_post(src, stage);
  if (!src)
    s->failed = 1;
  s->src = src;
  src = NULL; /* only compiled if it isn't in the disk cache */
  {
    static int dump = -1;
    if (dump < 0) {
      dump = getenv("SWR_DUMP_SHADERS") != NULL;
    }
    if (dump && s->src) {
      char pth[256];
      snprintf(pth, sizeof pth, "shader_%016llx_%d.glsl", (unsigned long long)h, stage);
      FILE* f = fopen(pth, "w");
      if (f) {
        fputs(s->src, f);
        fclose(f);
      }
    }
  }
  free(src);
  free(tmp);
  s->next = shh[h & 1023];
  shh[h & 1023] = s;
  return s;
}

/* deferred compile + on-disk program binaries */
static int sh_ensure(Sh* s) {
  if (s->gl)
    return 1;
  if (s->failed || !s->src)
    return 0;
  GLenum ty = shader_gl_type(s->stage);
  char err[4096];
  err[0] = 0;
  s->gl = compile(ty, s->src, err, sizeof err);
  if (!s->gl) {
    s->failed = 1;
    WARN("shader %016llx (stage %d) failed to compile:\n%s\n", (unsigned long long)s->hash, s->stage, err);
    if (g_verbose >= 2)
      WARN("---- GLSL ----\n%s\n", s->src);
    return 0;
  }
  return 1;
}

static int g_pcache = -1;
static char g_pc_tag[64];

/* the binary cache key is the GLSL text, so a new exe that writes the same source reuses the old binaries */
static u64 src_key(Sh* s) {
  if (!s->skey) {
    u64 h = s->src ? fast_hash((const u8*)s->src, strlen(s->src), 0) : s->hash;
    s->skey = (h ^ ((u64)(s->stage + 1) << 58)) | 1;
  }
  return s->skey;
}

static u64 prog_key(Sh* vs, Sh* fs) {
  return src_key(vs) * 0x9E3779B97F4A7C15ull ^ src_key(fs) * 0xC2B2AE3D27D4EB4Full ^ 0x5E9A0001ull;
}

static u64 sh_key(Sh* s) {
  return src_key(s) * 0x9E3779B97F4A7C15ull ^ 0x5E9A0000ull;
}

static int g_par = -1;

static void pcache_init(void) {
  if (g_pcache < 0) {
    g_pcache = p_glProgramBinary && p_glGetProgramBinary && p_glProgramParameteri;
    if (g_pcache) {
      plat_mkdir("shader_cache");
      const char* rn = (const char*)glGetString(GL_RENDERER);
      const char* vv = (const char*)glGetString(GL_VERSION);
      u64 h = 1469598103934665603ull;
      for (const char* q = rn; q && *q; q++) {
        h ^= (u8)*q;
        h *= 1099511628211ull;
      }
      for (const char* q = vv; q && *q; q++) {
        h ^= (u8)*q;
        h *= 1099511628211ull;
      }
      snprintf(g_pc_tag, sizeof g_pc_tag, "%08x", (u32)(h ^ (h >> 32)));
    }
  }
}

static void pack_add(u64 key, Sh* vs, Sh* fs);
static void pack_add_sh(u64 key, Sh* s);

static int sh_start(Sh* s) {
  if (s->gl)
    return 1;
  if (s->failed || !s->src)
    return 0;
  s->gl = glCreateShader(shader_gl_type(s->stage));
  const char* src = s->src;
  glShaderSource(s->gl, 1, &src, NULL);
  glCompileShader(s->gl);
  return 1;
}

static GLuint prog_finish(Sh* vs, Sh* fs, GLuint p);
static u64 prog_key(Sh* vs, Sh* fs);
static int prog_cached(Sh* vs, Sh* fs);

static GLuint prog_build(Sh* vs, Sh* fs, int* pending) {
  if (!vs || !fs || vs->failed || fs->failed)
    return 0;
  pcache_init();
  char path[160];
  u64 key = prog_key(vs, fs);
  if (g_pcache) {
    snprintf(path, sizeof path, "shader_cache/%s_%016llx.bin", g_pc_tag, (unsigned long long)key);
    FILE* f = fopen(path, "rb");
    if (f) {
      u32 fmt = 0, len = 0;
      if (fread(&fmt, 4, 1, f) == 1 && fread(&len, 4, 1, f) == 1 && len && len < (64u << 20)) {
        void* b = malloc(len);
        if (fread(b, 1, len, f) == len) {
          GLuint p = glCreateProgram();
          p_glProgramBinary(p, fmt, b, (GLsizei)len);
          GLint ok = 0;
          glGetProgramiv(p, GL_LINK_STATUS, &ok);
          if (ok) {
            free(b);
            fclose(f);
            pack_add(key, vs, fs);
            return p;
          }
          glDeleteProgram(p);
        }
        free(b);
      }
      fclose(f);
    }
  }
  if (g_par > 0 && pending) { /* parallel compile: kick it off, poll on later draws */
    if (!sh_start(vs) || !sh_start(fs))
      return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs->gl);
    glAttachShader(p, fs->gl);
    if (g_pcache)
      p_glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    glLinkProgram(p);
    *pending = 1;
    return p;
  }
  if (!sh_ensure(vs) || !sh_ensure(fs))
    return 0;
  GLuint p = glCreateProgram();
  glAttachShader(p, vs->gl);
  glAttachShader(p, fs->gl);
  if (g_pcache)
    p_glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
  glLinkProgram(p);
  return prog_finish(vs, fs, p);
}

static GLuint prog_finish(Sh* vs, Sh* fs, GLuint p) {
  char path[160];
  u64 key = prog_key(vs, fs);
  if (g_pcache)
    snprintf(path, sizeof path, "shader_cache/%s_%016llx.bin", g_pc_tag, (unsigned long long)key);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    Sh* ss[2] = { vs, fs };
    for (int k = 0; k < 2; k++) {
      GLint cok = 1;
      glGetShaderiv(ss[k]->gl, GL_COMPILE_STATUS, &cok);
      if (!cok) {
        char e[4096];
        glGetShaderInfoLog(ss[k]->gl, sizeof e, NULL, e);
        WARN("shader %016llx (stage %d) failed to compile:\n%s\n", (unsigned long long)ss[k]->hash,
             ss[k]->stage, e);
        ss[k]->failed = 1;
      }
    }
  }
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(p, 2048, NULL, log);
    WARN("GL link: %s\n", log);
    glDeleteProgram(p);
    static int nd;
    if (nd < 12 && vs->src && fs->src) {
      nd++;
      plat_mkdir("captures");
      plat_mkdir("captures/failed");
      char fp[200];
      snprintf(fp, sizeof fp, "captures/failed/%016llx_vs.glsl", (unsigned long long)vs->hash);
      FILE* f = fopen(fp, "w");
      if (f) {
        fputs(vs->src, f);
        fclose(f);
      }
      snprintf(fp, sizeof fp, "captures/failed/%016llx_fs.glsl", (unsigned long long)fs->hash);
      f = fopen(fp, "w");
      if (f) {
        fputs(fs->src, f);
        fclose(f);
      }
    }
    return 0;
  }
  pack_add(key, vs, fs);
  if (g_pcache) {
    GLint len = 0;
    glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &len);
    if (len > 0) {
      void* b = malloc(len);
      GLenum fmt = 0;
      GLsizei got = 0;
      p_glGetProgramBinary(p, len, &got, &fmt, b);
      if (got > 0) {
        FILE* f = fopen(path, "wb");
        if (f) {
          u32 fm = fmt, ln = (u32)got;
          fwrite(&fm, 4, 1, f);
          fwrite(&ln, 4, 1, f);
          fwrite(b, 1, got, f);
          fclose(f);
        }
      }
      free(b);
    }
  }
  return p;
}
