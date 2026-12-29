/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ startup screen
   SwitchRECOMP's logo and the copyright notice on black for a second, then it vanishes: it fades out while it
   grows a little. NOTICE.txt (AGPL section 7 terms) says copies and forks keep it */
#include "splash_img.h"
static void splash_play(double secs) {
  int ww = 0, wh = 0;
  backend_window_size(&ww, &wh);
  if (ww <= 0 || wh <= 0)
    return;
  u8* px = malloc(SPLASH_W * SPLASH_H);
  if (!px)
    return;
  splash_unpack(px);
  GLuint tex = 0;
  glGenTextures(1, &tex);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, SPLASH_W, SPLASH_H);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SPLASH_W, SPLASH_H, GL_RED, GL_UNSIGNED_BYTE, px);
  free(px);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  static const char* vs = "#version 430 core\nuniform float sc; out vec2 uv; void main(){ vec2 "
                          "p=vec2(float(gl_VertexID&1)*2.0-1.0,float(gl_VertexID>>1)*2.0-1.0);"
                          " uv=(vec2(p.x*0.5+0.5,0.5-p.y*0.5)-0.5)/sc+0.5; gl_Position=vec4(p,0.0,1.0); }";
  static const char* fs =
      "#version 430 core\nuniform float a; layout(binding=0) uniform sampler2D t; in vec2 uv; out vec4 o;"
      " void main(){ float v= any(lessThan(uv,vec2(0.0))) || any(greaterThan(uv,vec2(1.0)))? 0.0 : "
      "texture(t,uv).r; o=vec4(vec3(v*a),1.0); }";
  GLuint a = compile(GL_VERTEX_SHADER, vs, NULL, 0), b = compile(GL_FRAGMENT_SHADER, fs, NULL, 0),
         pr = a && b ? link2(a, b, 0) : 0;
  if (pr) {
    GLint la = glGetUniformLocation(pr, "a"), ls = glGetUniformLocation(pr, "sc");
    double fin = 0.12 * secs, vstart = 0.55 * secs;
    u64 t0 = plat_ns(), next = t0;
    for (;;) {
      double t = (double)(plat_ns() - t0) / 1e9;
      if (t >= secs)
        break;
      double al = 1.0, e = 0.0;
      if (t < fin)
        al = t / fin;
      else if (t > vstart) {
        e = (t - vstart) / (secs - vstart);
        e = e * e * (3.0 - 2.0 * e);
        al = 1.0 - e;
      }
      backend_window_size(&ww, &wh);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glDisable(GL_SCISSOR_TEST);
      glDisable(GL_BLEND);
      glDisable(GL_DEPTH_TEST);
      glDisable(GL_STENCIL_TEST);
      glDisable(GL_CULL_FACE);
      glDisable(GL_FRAMEBUFFER_SRGB);
      glColorMaski(0, 1, 1, 1, 1);
      glViewport(0, 0, ww, wh);
      glClearColor(0, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      int dw = ww, dh = ww * SPLASH_H / SPLASH_W;
      if (dh > wh) {
        dh = wh;
        dw = wh * SPLASH_W / SPLASH_H;
      }
      glViewport((ww - dw) / 2, (wh - dh) / 2, dw, dh);
      glUseProgram(pr);
      glUniform1f(la, (float)al);
      glUniform1f(ls, (float)(1.0 + 0.06 * e));
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, tex);
      glBindSampler(0, 0);
      glBindVertexArray(g_scratch_vao);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      screen_swap();
      next += 16666667ull;
      u64 now = plat_ns();
      if (next > now)
        plat_sleep_ns((i64)(next - now));
      else
        next = now;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, ww, wh);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    screen_swap();
  }
  if (a)
    glDeleteShader(a);
  if (b)
    glDeleteShader(b);
  if (pr)
    glDeleteProgram(pr);
  glDeleteTextures(1, &tex);
  glUseProgram(0);
  state_dirty();
  mb_reset();
}

static void gpu_thread(void* arg) {
  t_gpu_thread = 1;
  (void)arg;
  plat_thread_high_priority();
  {
    int qs =
        glq_start(); /* 1: GL lives on its own thread (context + fn pointers made there), 0: this thread */
    if (qs < 0 || (qs == 0 && (!backend_gl_create() || !swr_gl_load(backend_gl_proc)))) {
      WARN("No OpenGL 4.3: running without a graphics card\n");
      g_gl = 0;
      g_gl_ready = 1;
      return;
    }
  }
  {
    GLint mj = 4, mn = 3;
    glGetIntegerv(GL_MAJOR_VERSION, &mj);
    glGetIntegerv(GL_MINOR_VERSION, &mn);
    g_glsl_version = (mj > 4 || (mj == 4 && mn >= 4)) ? 440 : 430;
  }
  LOG("OpenGL: %s / %s / %s\n", (const char*)glGetString(GL_VENDOR), (const char*)glGetString(GL_RENDERER),
      (const char*)glGetString(GL_VERSION));
  { /* compile on the driver's threads so the game doesn't freeze */
    g_par = 0;
    int vl = 0;
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    typedef const GLubyte*(APIENTRY * GSI2)(GLenum, GLuint);
    GSI2 gsi = (GSI2)backend_gl_proc("glGetStringi");
    for (GLint k = 0; k < n && gsi; k++) {
      const char* e = (const char*)gsi(GL_EXTENSIONS, (GLuint)k);
      if (!e)
        continue;
      if (!strcmp(e, "GL_KHR_parallel_shader_compile") || !strcmp(e, "GL_ARB_parallel_shader_compile"))
        g_par = 1;
      if (!strcmp(e, "GL_KHR_texture_compression_astc_ldr"))
        g_has_astc = 1;
      if (!strcmp(e, "GL_ARB_shader_viewport_layer_array"))
        vl |= 1;
      if (!strcmp(e, "GL_AMD_vertex_shader_layer"))
        vl |= 2;
      if (!strcmp(e, "GL_NV_viewport_array2"))
        vl |= 4;
    }
    g_vs_layer_ext = (vl & 1) ? 1 : (vl & 2) ? 2 : (vl & 4) ? 3 : 0;
    if (getenv("SWR_NO_VS_LAYER"))
      g_vs_layer_ext = 0;
    LOG("gpu: render target layer from the vertex shader: %s\n",
        g_vs_layer_ext == 1   ? "ARB_shader_viewport_layer_array"
        : g_vs_layer_ext == 2 ? "AMD_vertex_shader_layer"
        : g_vs_layer_ext == 3 ? "NV_viewport_array2"
                              : "not available (drawn to layer 0)");
    LOG("ASTC textures: %s\n", g_has_astc && !getenv("SWR_ASTC_CPU")
                                   ? "decoded by the GPU (fast, with mipmaps)"
                                   : "decoded on the CPU");
    if (getenv("SWR_SYNC_SHADERS"))
      g_par = 0;
    if (g_par) {
      typedef void(APIENTRY * MSCT)(GLuint);
      MSCT f = (MSCT)backend_gl_proc("glMaxShaderCompilerThreadsKHR");
      if (!f)
        f = (MSCT)backend_gl_proc("glMaxShaderCompilerThreadsARB");
      if (f)
        f(0xFFFFFFFFu);
    }
    LOG("shaders: parallel compilation %s\n",
        g_par ? "enabled (no stutter: anything still compiling is drawn as soon as it is ready)"
              : "not available in this driver");
  }
  {
    GLint v[6] = { 0 };
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &v[0]);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &v[1]);
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &v[2]);
    glGetIntegerv(GL_MAX_VERTEX_UNIFORM_BLOCKS, &v[3]);
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_BLOCKS, &v[4]);
    glGetIntegerv(GL_MAX_UNIFORM_LOCATIONS, &v[5]);
    g_gl_ubo_blocks[ST_VS] = v[3];
    glGetIntegerv(GL_MAX_GEOMETRY_UNIFORM_BLOCKS, &g_gl_ubo_blocks[ST_GS]);
    g_gl_ubo_blocks[ST_FS] = v[4];
    glGetIntegerv(GL_MAX_TESS_CONTROL_UNIFORM_BLOCKS, &g_gl_ubo_blocks[ST_TCS]);
    glGetIntegerv(GL_MAX_TESS_EVALUATION_UNIFORM_BLOCKS, &g_gl_ubo_blocks[ST_TES]);
    glGetIntegerv(GL_MAX_COMPUTE_UNIFORM_BLOCKS, &g_gl_ubo_blocks[ST_CS]);
    LOG("OpenGL limits: textures %d (per stage %d), UBO %d (VS %d, FS %d), uniform locations %d\n", v[0],
        v[1], v[2], v[3], v[4], v[5]);
  }
  loop_hit_init();
  if (g_verbose >= 2) {
    typedef void(APIENTRY * DBGCB)(GLDEBUGPROC, const void*);
    DBGCB f = (DBGCB)backend_gl_proc("glDebugMessageCallback");
    if (f) {
      glEnable(GL_DEBUG_OUTPUT);
      f(gl_dbg, NULL);
    }
  }
  glGenFramebuffers(1, &g_fbo);
  glGenFramebuffers(1, &g_rfbo);
  glGenFramebuffers(1, &g_dfbo);
  glGenVertexArrays(1, &g_vao);
  glGenVertexArrays(1, &g_scratch_vao);
  glGenBuffers(32, g_vbuf);
  glGenBuffers(1, &g_ibuf);
  for (int s = 0; s < 5; s++)
    glGenBuffers(18, g_ubuf[s]);
  {
    GLuint a = compile(GL_VERTEX_SHADER, BLIT_VS, NULL, 0), b = compile(GL_FRAGMENT_SHADER, BLIT_FS, NULL, 0);
    g_blit_prog = link2(a, b, 0);
  }
  /* GL_PROGRAM_POINT_SIZE, gl_PointSize comes from the shader */
  glEnable(GL_FRAMEBUFFER_SRGB);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glEnable(GL_PROGRAM_POINT_SIZE);
  g_scale = g_opt_resf;
  g_draw_scale = g_scale;
  if (g_scale != 1.0f)
    LOG("internal resolution x%.2f\n", g_scale);
  rs_update();
  worker_start();
  sep_init();
  mb_init();
  ur_init();
  if (!getenv("SWR_NO_CLIPCONTROL"))
    p_clip = (PFNGLCLIPCONTROLPROC)backend_gl_proc("glClipControl");
  if (!getenv("SWR_NO_TEXVIEW"))
    p_tview = (PFNGLTEXTUREVIEWPROC)backend_gl_proc("glTextureView");
  lsfg_init();
  p_cis = (PFNGLCOPYIMAGESUBDATAPROC)backend_gl_proc("glCopyImageSubData");
  gl_selftest();
  state_dirty();
  mb_reset();
  LOG("gpu: native 0..1 depth %s, texture views %s\n", p_clip ? "yes" : "no", p_tview ? "yes" : "no");
  LOG("gpu: texture multi-bind %s, persistent constant ring %s\n", p_bt ? "yes" : "no",
      g_ur_ptr ? "yes" : "no");
  warm_load();
  g_gl = 1;
  g_gl_ready = 1;
  splash_play(1.0);
  for (;;) {
    warm_step();
    { /* loading screens etc: log how long the screen went without a new image */
      static u64 lp_t, lp_f;
      u64 tn = plat_ns();
      if (g_frame != lp_f) {
        if (lp_t && tn - lp_t > 1500000000ull && g_rf) {
          fprintf(g_rf, "   -> %.1f s without a new image (loading or waiting)\n", (double)(tn - lp_t) / 1e9);
          fflush(g_rf);
        }
        lp_f = g_frame;
        lp_t = tn;
      }
    }
    {
      static u64 next_st;
      u64 now = plat_ns();
      if (!next_st)
        next_st = now + 5000000000ull;
      if (now >= next_st) {
        static int nst;
        nst++;
        next_st = now + (nst < 24 ? 5000000000ull : 30000000000ull);
        LOG("gpu: frames=%d submits=%llu draws=%llu (drawn %llu, no shader %llu, failed shader %llu, no "
            "program %llu, no target %llu) clears=%llu shaders=%llu present: rt=%llu cpu=%llu | textures "
            "ok=%llu rt=%llu null=%llu type-mismatch=%llu, dma copies=%llu, compute=%llu, waiting for "
            "shader=%llu\n",
            g_frames, (unsigned long long)g_gpu_submits, (unsigned long long)g_draws,
            (unsigned long long)st_drawn, (unsigned long long)st_noshader, (unsigned long long)st_shfail,
            (unsigned long long)st_noprog, (unsigned long long)st_nort, (unsigned long long)st_clears,
            (unsigned long long)st_shaders, (unsigned long long)st_pres_rt, (unsigned long long)st_pres_cpu,
            (unsigned long long)st_tex_ok, (unsigned long long)st_tex_rt, (unsigned long long)st_tex_null,
            (unsigned long long)st_tex_mismatch, (unsigned long long)g_dma_copies,
            (unsigned long long)g_compute_launches, (unsigned long long)st_compiling);
        {
          u64 tn = 0, tb = 0, rn = 0, rb = 0;
          for (int k = 0; k < TEXH; k++)
            for (Tex* t = texh[k]; t; t = t->next) {
              u64 b = (u64)t->w * t->h * (t->d ? t->d : 1) * (t->f.bpp && !t->f.compressed ? t->f.bpp : 4);
              if (t->is_rt) {
                rn++;
                rb += b;
              } else {
                tn++;
                tb += b;
              }
            }
          LOG("gpu memory: buffer cache %llu buffers %llu MB, textures %llu (~%llu MB), render targets %llu "
              "(~%llu MB at x1)\n",
              (unsigned long long)g_vbc_n, (unsigned long long)(g_vbc_bytes >> 20), (unsigned long long)tn,
              (unsigned long long)(tb >> 20), (unsigned long long)rn, (unsigned long long)(rb >> 20));
        }
        static u64 last_frames_pf;
        {
          static u64 last_t, last_busy, last_frames;
          u64 dt = now - last_t;
          if (last_t && dt) {
            LOG("performance: %.1f FPS, GPU thread busy %d%% (near 100%% = the bottleneck is the graphics "
                "card; low = it is the CPU running the game)\n",
                (double)(g_frame - last_frames) * 1e9 / (double)dt,
                (int)((g_gpu_busy - last_busy) * 100 / dt));
          }
          last_t = now;
          last_busy = g_gpu_busy;
          last_frames = g_frame;
        }
        { /* performance.txt: short summary to figure out problems on someone else's pc */
          static u64 l_now, l_pcpu, l_gcpu, l_cn, l_cns, l_fr2, l_skip, l_dr2;
          FILE* rf = g_rf;
          u64 t_start = g_rf_t0;
          if (!rf) {
            rf = g_rf = fopen("performance.txt", "w");
            t_start = g_rf_t0 = now;
            if (rf) {
              fprintf(rf,
                      "SwitchRecomp - performance (each line = last few seconds). CPU: %d cores. GPU: %s\n",
                      plat_ncpu(), (const char*)glGetString(GL_RENDERER));
              if (g_code_tcc)
                fprintf(rf, "WARNING: the game code was compiled with TCC and runs several times slower "
                            "than with GCC. Recompile with GCC.\n");
              fprintf(rf, " sec |  FPS | process CPU | GPU thread (CPU) | draws/frame | shaders compiled "
                          "(avg ms, max) | draws waiting for shader\n");
            }
          }
          u64 pc = plat_process_cpu_ns(), gc = plat_thread_cpu_ns();
          u64 dtn = now - l_now;
          if (rf && l_now && dtn) {
            u64 cn = g_cmp_n - l_cn, cns = g_cmp_ns - l_cns;
            u64 frn = g_frame - l_fr2;
            fprintf(rf, "%4llu | %4.1f | %3d%% of %d cores | %3d%% | %6llu | %4llu (%5.1f, %5.1f) | %llu\n",
                    (unsigned long long)((now - t_start) / 1000000000ull), (double)frn * 1e9 / (double)dtn,
                    (int)((pc - l_pcpu) * 100 / dtn), plat_ncpu(), (int)((gc - l_gcpu) * 100 / dtn),
                    (unsigned long long)(frn ? (st_drawn - l_dr2) / frn : 0), (unsigned long long)cn,
                    cn ? (double)cns / cn / 1e6 : 0.0, (double)g_cmp_max / 1e6,
                    (unsigned long long)(st_compiling - l_skip));
            {
              double fr = frn ? (double)frn : 1.0;
              static u64 l_bn, l_bns, l_csw;
              fprintf(rf,
                      "      GPU thread breakdown (ms per frame): shaders %.1f + load %.1f | state %.1f | "
                      "textures %.1f | buffers %.1f (constants %.1f, storage %.1f, vertices %.1f, compute "
                      "waits %.1f) | driver draw %.1f | present/wait GPU %.1f | slowest frame %.0f ms | "
                      "cache binaries %llu (%.1f ms)\n",
                      g_tmp[TM_SH] / 1e6 / fr, g_tmp[TM_SHREADY] / 1e6 / fr, g_tmp[TM_STATE] / 1e6 / fr,
                      g_tmp[TM_TEX] / 1e6 / fr, (g_tmp[TM_BUF] + g_tmp[TM_CB] + g_tmp[TM_GB]) / 1e6 / fr,
                      g_tmp[TM_CB] / 1e6 / fr, g_tmp[TM_GB] / 1e6 / fr, g_tmp[TM_BUF] / 1e6 / fr,
                      (double)(st_cs_sync_ns - l_csw) / 1e6 / fr, g_tmp[TM_DRAW] / 1e6 / fr,
                      g_tmp[TM_SWAP] / 1e6 / fr, g_fr_max / 1e6, (unsigned long long)(g_bin_n - l_bn),
                      (g_bin_n - l_bn) ? (double)(g_bin_ns - l_bns) / (g_bin_n - l_bn) / 1e6 : 0.0);
              l_bn = g_bin_n;
              l_bns = g_bin_ns;
              l_csw = st_cs_sync_ns;
              memset(g_tmp, 0, sizeof g_tmp);
              g_fr_max = 0;
              gp_report(rf);
              {
                char sr[400];
                glq_sync_report(sr, sizeof sr, (u32)fr);
                if (sr[0])
                  fprintf(rf, "      GPU thread waiting on the GL thread: %s\n", sr);
              }
              {
                static u64 l_gl;
                u64 g = glq_thread_cpu_ns();
                if (g && l_gl && dtn)
                  fprintf(rf, "      GL thread (video driver) CPU: %d%% of a core\n",
                          (int)((g - l_gl) * 100 / dtn));
                l_gl = g;
              }
              {
                static u64 l_lg, l_lns;
                u64 ng = st_lsfg_gen - l_lg;
                if (ng) {
                  fprintf(rf,
                          "      frame generation (LSFG): +%llu frames -> %.1f FPS on screen, %.1f ms of GPU "
                          "thread per generated frame\n",
                          (unsigned long long)ng, (double)(frn + ng) * 1e9 / (double)dtn,
                          (double)(st_lsfg_ns - l_lns) / (double)ng / 1e6);
                }
                l_lg = st_lsfg_gen;
                l_lns = st_lsfg_ns;
              }
            }
            fflush(rf);
            g_cmp_max = 0;
          }
          l_now = now;
          l_pcpu = pc;
          l_gcpu = gc;
          l_cn = g_cmp_n;
          l_cns = g_cmp_ns;
          l_fr2 = g_frame;
          l_skip = st_compiling;
          l_dr2 = st_drawn;
        }
        {
          static u64 l_cbs, l_cbb, l_vbh, l_vbu, l_tex, l_dr;
          u64 fr = g_frame - last_frames_pf;
          if (!fr)
            fr = 1;
          static u64 l_shf, l_sh, l_fbs, l_tbs, l_urw, l_tck, l_ss, l_dm, l_csg, l_css, l_csn, l_th, l_tm;
          LOG("per-frame profile: %llu draws | constants: %.1f KB copied, %llu reused | vertices/indices: "
              "%.1f KB checked, %.1f KB uploaded | textures: %.1f KB checked, %.1f KB uploaded | shaders via "
              "fast cache %llu/%llu | same fbo %llu, same textures %llu, same state %llu, ring waits %llu, "
              "merged instances %llu | compute: %llu GPU copies, %llu waits (%.1f ms) | texture lookups "
              "reused %.0f%%\n",
              (unsigned long long)((st_drawn - l_dr) / fr), (double)(st_cb_bytes - l_cbb) / 1024.0 / fr,
              (unsigned long long)((st_cb_skip - l_cbs) / fr), (double)(st_vb_hashed - l_vbh) / 1024.0 / fr,
              (double)(st_vb_up - l_vbu) / 1024.0 / fr, (double)(st_tex_chk - l_tck) / 1024.0 / fr,
              (double)(st_tex_up - l_tex) / 1024.0 / fr, (unsigned long long)((st_sh_fast - l_shf) / fr),
              (unsigned long long)((st_shaders - l_sh) / fr), (unsigned long long)((st_fb_skip - l_fbs) / fr),
              (unsigned long long)((st_tb_skip - l_tbs) / fr),
              (unsigned long long)((st_state_skip - l_ss) / fr), (unsigned long long)(st_ur_wait - l_urw),
              (unsigned long long)((g_draws_merged - l_dm) / fr),
              (unsigned long long)((st_cs_gpucopy - l_csg) / fr),
              (unsigned long long)((st_cs_sync - l_css) / fr), (double)(st_cs_sync_ns - l_csn) / 1e6 / fr,
              (st_tdc_hit - l_th) + (st_tdc_miss - l_tm)
                  ? 100.0 * (st_tdc_hit - l_th) / (double)((st_tdc_hit - l_th) + (st_tdc_miss - l_tm))
                  : 0.0);
          l_th = st_tdc_hit;
          l_tm = st_tdc_miss;
          l_csg = st_cs_gpucopy;
          l_css = st_cs_sync;
          l_csn = st_cs_sync_ns;
          l_dm = g_draws_merged;
          l_shf = st_sh_fast;
          l_sh = st_shaders;
          l_fbs = st_fb_skip;
          l_tbs = st_tb_skip;
          l_urw = st_ur_wait;
          l_tck = st_tex_chk;
          l_ss = st_state_skip;
          l_cbs = st_cb_skip;
          l_cbb = st_cb_bytes;
          l_vbh = st_vb_hashed;
          l_vbu = st_vb_up;
          l_tex = st_tex_up;
          l_dr = st_drawn;
          last_frames_pf = g_frame;
        }
      }
    }
    lsfg_pump();
    i64 to_ = 100000000;
    if (g_lfn) {
      u64 nw = plat_ns();
      to_ = g_lfq[0].t > nw ? (i64)(g_lfq[0].t - nw) : 0;
      if (to_ < 200000)
        to_ = 200000;
    }
#ifdef _WIN32
    if (g_rec_on && rec_failed())
      rec_stop();
    if (g_rec_exit == 1) {
      rec_stop();
      g_rec_exit = 2;
    }
    if (g_rec_toggle && g_rec_on) {
      g_rec_toggle = 0;
      rec_stop();
    } /* let F7 stop even when nothing is being presented */
#endif
    if (cs_inflight()) {
      cs_complete(0);
      cs_stale_check();
      if (cs_inflight() && to_ > 1000000)
        to_ = 1000000;
    }
    g_gpu_phase = NULL;
    Work w;
    if (!q_pop(&w, to_)) {
      lsfg_pump();
      continue;
    }
    u64 t_busy0 = plat_ns();
    g_gpu_phase_t0 = t_busy0;
    g_gpu_phase = w.kind == WK_SUBMIT ? "running a submit" : "presenting";
    switch (w.kind) {
      case WK_SUBMIT:
        g_submit_epoch++;
        ww_poll();
        {
          static u32 fr = ~0u;
          if (fr != g_frame || !g_gpu_sub_ns) {
            fr = g_frame;
            g_gpu_sub_ns = w.sub_ns;
          }
        } /* stamp the whole frame with the time of its first submit */
        if (w.wait_id != ~0u) {
          gpu_gl_before_syncwait();
          if (!syncpt_wait(w.wait_id, w.wait_val, 2000000000)) {
            static int nl;
            if (nl < 6) {
              nl++;
              LOG("gpu: submit fence %u >= %u never came (2 s), running it anyway\n", w.wait_id, w.wait_val);
            }
          }
        }
        gpu_submit_now(w.ent, w.n, w.syncpt);
        cs_kick_async();
        free(w.ent);
        cs_submit_done(w.syncpt, w.incs);
        break;
      case WK_PRESENT_CPU:
        if (g_skip_frame) {
          free(w.px);
          g_frame++;
          g_skip_frame = g_frame % (frame_skip_count() + 1);
          break;
        }
        g_present_guest_ns = w.sub_ns;
        trace_note("PRESENT CPU image %dx%d\n", w.w, w.h);
        present_cpu(w.px, w.w, w.h);
        free(w.px);
        g_frame++;
        g_skip_frame = frame_skip_count() && g_frame % (frame_skip_count() + 1);
        gpu_evict_step();
        frame_stats();
        trace_frame();
        break;
      case WK_PRESENT_ADDR:
        if (g_skip_frame) {
          g_frame++;
          g_skip_frame = frame_skip_count() && g_frame % (frame_skip_count() + 1);
          break;
        }
        g_present_guest_ns = w.sub_ns;
        if (!present_addr(w.addr, w.w, w.h)) {
          u32* px = malloc((size_t)w.w * w.h * 4);
          convert_to_rgba8(w.addr, w.w, w.h, w.n, (w.fmt >> 8) & 15, (w.fmt >> 12) & 15, w.fmt & 0xFF, px);
          present_cpu(px, w.w, w.h);
          free(px);
        }
        g_frame++;
        g_skip_frame = frame_skip_count() && g_frame % (frame_skip_count() + 1);
        gpu_evict_step();
        frame_stats();
        trace_frame();
        break;
      case WK_DUMP:
        dump_rts();
        g_tr_arm = 1;
        break;
      case WK_SHOT:
        do_screenshot(w.path[0] ? w.path : NULL);
        __atomic_store_n(&g_shot_done, w.n, __ATOMIC_SEQ_CST);
        break;
    }
    g_gpu_busy += plat_ns() - t_busy0;
  }
}

void gpu_gl_start(void) {
  pm_init(&g_ql);
  pc_init(&g_qcv);
  pc_init(&g_qspace);
  if (plat_thread(gpu_thread, NULL, 64u << 20))
    fatal("could not create the GPU thread");
  while (!g_gl_ready)
    plat_sleep_ns(1000000);
}

/* requests from other threads */
int gpu_async_submit(u64* e, u32 n, u32 syncpt, u32 incs, u32 wait_id, u32 wait_val) {
  if (!g_gl)
    return 0;
  Work w;
  memset(&w, 0, sizeof w);
  w.kind = WK_SUBMIT;
  w.sub_ns = guest_ns();
  w.ent = malloc((size_t)n * 8 + 8);
  memcpy(w.ent, e, (size_t)n * 8);
  w.n = n;
  w.syncpt = syncpt;
  w.incs = incs;
  w.wait_id = wait_id;
  w.wait_val = wait_val;
  q_push(&w);
  return 1;
}

void gpu_gl_present_cpu(const u32* px, int w, int h, int stride) {
  if (!g_gl)
    return;
  Work k;
  memset(&k, 0, sizeof k);
  k.kind = WK_PRESENT_CPU;
  k.sub_ns = guest_ns();
  k.px = malloc((size_t)w * h * 4);
  for (int y = 0; y < h; y++)
    memcpy(k.px + (size_t)y * w, px + (size_t)y * stride, (size_t)w * 4);
  k.w = w;
  k.h = h;
  q_push(&k);
}

void gpu_gl_present_buffer(u64 cpu_addr, u32 w, u32 h, u32 pitch, u32 layout, u32 bhl, u32 fmt) {
  Work k;
  memset(&k, 0, sizeof k);
  k.kind = WK_PRESENT_ADDR;
  k.sub_ns = guest_ns();
  k.addr = cpu_addr;
  k.w = (int)w;
  k.h = (int)h;
  k.fmt = fmt | (layout << 8) | (bhl << 12);
  k.n = pitch;
  q_push(&k);
}

u64 gpu_gl_screenshot(const char* path) {
  /* renderer=vulkan_native */
  if (g_snxvk_on)
    return snxvk_screenshot(path);
  if (!g_gl)
    return 0;
  /* wait on a sequence number and not a flag on this stack, after a timeout the GPU thread would write into a
     stack frame that's gone */
  static u32 seq;
  u32 my = ++seq;
  Work k;
  memset(&k, 0, sizeof k);
  k.kind = WK_SHOT;
  k.n = my;
  if (path)
    strncpy(k.path, path, 255);
  q_push(&k);
  u64 t0 = plat_ns();
  while ((i32)(__atomic_load_n(&g_shot_done, __ATOMIC_SEQ_CST) - my) < 0 && plat_ns() - t0 < 30000000000ull)
    plat_sleep_ns(2000000);
  return g_last_shot_hash;
}

void gpu_gl_dump_rts(void) {
  if (!g_gl)
    return;
  Work k;
  memset(&k, 0, sizeof k);
  k.kind = WK_DUMP;
  q_push(&k);
}
