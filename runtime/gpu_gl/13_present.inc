/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ present */
static GLuint g_blit_prog, g_cpu_tex;
static int g_cpu_w, g_cpu_h;
static GLuint g_last_present_tex;
static int g_last_flip, g_last_w, g_last_h;
static int g_last_is_rt;
static u64 g_present_guest_ns; /* when the game presented it, before the GPU queue delay */
static const char* BLIT_VS = "#version 430 core\nout vec2 uv; uniform vec4 xf; void main(){ vec2 "
                             "p=vec2((gl_VertexID&1)*2.0-1.0,(gl_VertexID>>1)*2.0-1.0); "
                             "uv=(p*0.5+0.5)*xf.zw+xf.xy; gl_Position=vec4(p,0.0,1.0); }";
static const char* BLIT_FS = "#version 430 core\nin vec2 uv; out vec4 o; layout(binding=0) uniform sampler2D "
                             "t; void main(){ o=vec4(texture(t,uv).rgb,1.0); }";
volatile i32 g_vi_crop[4];
volatile u32 g_vi_transform; /* crop/transform from QueueBuffer */
#ifdef _WIN32
/* ============================================================ F7 recorder
   every presented frame gets converted to NV12 (BT.709) on the gpu at window size, same letterboxing as on
   screen. it's read back through a PBO two frames later so the GPU thread never waits, windows does the H.264
   encode on its own thread */
#define REC_N 3
static u64 g_rec_n, g_rec_vt0, g_rec_lastts;
static int g_rec_on, g_rec_w, g_rec_h;
static u64 g_rec_t0, g_rec_last;
static u32 g_rec_k;
static u64 g_rec_out, g_rec_base;
static int g_rec_have;
static GLuint g_rec_fbo[2], g_rec_tex[2], g_rec_prog[2], g_rec_pbo[REC_N];
static GLsync g_rec_sync[REC_N];
static u64 g_rec_ts[REC_N];
static GLint g_rec_xf[2];
static PFNGLMAPBUFFERRANGEPROC p_rmap;
static PFNGLUNMAPBUFFERPROC p_runmap;
static PFNGLFENCESYNCPROC p_rfs;
static PFNGLCLIENTWAITSYNCPROC p_rcws;
static PFNGLDELETESYNCPROC p_rds;
static const char* REC_VS = "#version 430 core\nout vec2 uv; uniform vec4 xf; void main(){ vec2 "
                            "p=vec2((gl_VertexID&1)*2.0-1.0,(gl_VertexID>>1)*2.0-1.0); vec2 q=p*0.5+0.5; "
                            "q.y=1.0-q.y; uv=q*xf.zw+xf.xy; gl_Position=vec4(p,0.0,1.0); }";
static const char* REC_FS_Y = "#version 430 core\nin vec2 uv; out vec4 o; layout(binding=0) uniform "
                              "sampler2D t; void main(){ vec3 c=clamp(texture(t,uv).rgb,0.0,1.0); "
                              "o=vec4(16.0/255.0+dot(c,vec3(0.2126,0.7152,0.0722))*(219.0/255.0)); }";
static const char* REC_FS_UV = "#version 430 core\nin vec2 uv; out vec4 o; layout(binding=0) uniform "
                               "sampler2D t; void main(){ vec3 c=clamp(texture(t,uv).rgb,0.0,1.0);\n"
                               " o=vec4(128.0/255.0+dot(c,vec3(-0.1146,-0.3854,0.5))*(224.0/255.0), "
                               "128.0/255.0+dot(c,vec3(0.5,-0.4542,-0.0458))*(224.0/255.0), 0.0, 0.0); }";

static void rec_gl_free(void) {
  for (int i = 0; i < REC_N; i++) {
    if (g_rec_sync[i]) {
      p_rds(g_rec_sync[i]);
      g_rec_sync[i] = 0;
    }
  }
  glDeleteBuffers(REC_N, g_rec_pbo);
  glDeleteFramebuffers(2, g_rec_fbo);
  glDeleteTextures(2, g_rec_tex);
  memset(g_rec_pbo, 0, sizeof g_rec_pbo);
  memset(g_rec_fbo, 0, sizeof g_rec_fbo);
  memset(g_rec_tex, 0, sizeof g_rec_tex);
}

static void rec_start(void) {
  if (!p_rmap) {
    p_rmap = (PFNGLMAPBUFFERRANGEPROC)backend_gl_proc("glMapBufferRange");
    p_runmap = (PFNGLUNMAPBUFFERPROC)backend_gl_proc("glUnmapBuffer");
    p_rfs = (PFNGLFENCESYNCPROC)backend_gl_proc("glFenceSync");
    p_rcws = (PFNGLCLIENTWAITSYNCPROC)backend_gl_proc("glClientWaitSync");
    p_rds = (PFNGLDELETESYNCPROC)backend_gl_proc("glDeleteSync");
  }
  if (!p_rmap || !p_runmap || !p_rfs || !p_rcws || !p_rds) {
    WARN("recorder: the video driver lacks the required features\n");
    return;
  }
  if (!g_rec_prog[0]) {
    GLuint v = compile(GL_VERTEX_SHADER, REC_VS, NULL, 0);
    g_rec_prog[0] = link2(v, compile(GL_FRAGMENT_SHADER, REC_FS_Y, NULL, 0), 0);
    g_rec_prog[1] =
        link2(compile(GL_VERTEX_SHADER, REC_VS, NULL, 0), compile(GL_FRAGMENT_SHADER, REC_FS_UV, NULL, 0), 0);
    for (int k = 0; k < 2; k++)
      g_rec_xf[k] = g_rec_prog[k] ? glGetUniformLocation(g_rec_prog[k], "xf") : -1;
  }
  int ww, wh;
  backend_window_size(&ww, &wh);
  g_rec_w = ww & ~3;
  g_rec_h = wh & ~3;
  if (g_rec_w < 64 || g_rec_h < 64 || !g_rec_prog[0] || !g_rec_prog[1])
    return;
  wchar_t dir[MAX_PATH], path[MAX_PATH];
  GetModuleFileNameW(NULL, dir, MAX_PATH);
  wchar_t* sl = wcsrchr(dir, L'\\');
  wchar_t name[128] = L"game";
  if (sl) {
    wcsncpy(name, sl + 1, 127);
    name[127] = 0;
    wchar_t* dot = wcsrchr(name, L'.');
    if (dot)
      *dot = 0;
    sl[1] = 0;
  } else
    dir[0] = 0;
  wcscat(dir, L"recordings");
  CreateDirectoryW(dir, NULL);
  SYSTEMTIME st;
  GetLocalTime(&st);
  _snwprintf(path, MAX_PATH, L"%ls\\%ls_%04d-%02d-%02d_%02d-%02d-%02d.mp4", dir, name, st.wYear, st.wMonth,
             st.wDay, st.wHour, st.wMinute, st.wSecond);
  if (!rec_open(path, g_rec_w, g_rec_h, g_opt_rec_fps))
    return;
  glGenTextures(2, g_rec_tex);
  glGenFramebuffers(2, g_rec_fbo);
  for (int i = 0; i < 2; i++) {
    glBindTexture(GL_TEXTURE_2D, g_rec_tex[i]);
    glTexStorage2D(GL_TEXTURE_2D, 1, i ? GL_RG8 : GL_R8, i ? g_rec_w / 2 : g_rec_w,
                   i ? g_rec_h / 2 : g_rec_h);
    glBindFramebuffer(GL_FRAMEBUFFER, g_rec_fbo[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_rec_tex[i], 0);
  }
  glGenBuffers(REC_N, g_rec_pbo);
  for (int i = 0; i < REC_N; i++) {
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g_rec_pbo[i]);
    glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)g_rec_w * g_rec_h * 3 / 2, NULL, GL_STREAM_READ);
    g_rec_sync[i] = 0;
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  g_rec_t0 = plat_ns();
  g_rec_last = 0;
  g_rec_k = 0;
  g_rec_on = 1;
  g_rec_n = 0;
  g_rec_out = 0;
  g_rec_base = 0;
  g_rec_have = 0;
  backend_rec_state(1);
  g_recording = 1;
  slow_clock_set(1);
  g_rec_vt0 = guest_ns();
  rec_audio_start(g_rec_vt0);
  g_rec_lastts = 0;
  if (g_slow_clock)
    LOG("recorder: smooth mode (the game runs in slow motion if the PC can't keep up; the video comes out "
        "at a steady %d FPS)\n",
        g_opt_rec_fps);
}

/* PBO from REC_N-1 frames ago: hand it over if it's ready, if not skip it (never wait) */
static void rec_drain(int all) {
  for (u32 n = 0; n < REC_N; n++) {
    u32 i = (g_rec_k + n) % REC_N;
    if (!g_rec_sync[i])
      continue;
    u64 wait_start = plat_ns();
    GLenum r;
    do {
      r = p_rcws(g_rec_sync[i], 0, all ? 100000000ull : 0);
    } while (all && r == GL_TIMEOUT_EXPIRED && plat_ns() - wait_start < 30000000000ull);
    if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED) {
      if (all || r != GL_TIMEOUT_EXPIRED)
        WARN("recorder: GPU readback did not complete (%x); frame retained for retry\n", r);
      return;
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g_rec_pbo[i]);
    size_t n12 = (size_t)g_rec_w * g_rec_h * 3 / 2;
    const u8* p = (const u8*)p_rmap(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)n12, GL_MAP_READ_BIT);
    if (p) { /* constant fps output: output frame k sits at k/fps. every captured frame covers its guest time
              up to the next one, so it gets repeated or dropped. weird clock jumps are clamped */
      u64 per = 1000000000ull / (u64)(g_opt_rec_fps > 0 ? g_opt_rec_fps : 60);
      u64 ts = g_rec_ts[i];
      /* audio and video both start at the recorder's guest clock start */
      u64 rel = ts > g_rec_base ? ts - g_rec_base : 0;
      u64 want = rel / per + 1; /* output frames that should exist up to this one */
      /* keep the gaps so audio and video stay on the same timeline */ /* jump of more than 0.5s: put out one
                                                                          frame */
      if (!g_rec_have)
        want = want > g_rec_out ? want : g_rec_out + 1;
      u64 fps = (u64)(g_opt_rec_fps > 0 ? g_opt_rec_fps : 60);
      while (g_rec_out < want) {
        rec_frame(p, (i64)(g_rec_out * 10000000ull / fps),
                  (i64)((g_rec_out + 1) * 10000000ull / fps - g_rec_out * 10000000ull / fps));
        g_rec_out++;
      }
      g_rec_have = 1;
      p_runmap(GL_PIXEL_PACK_BUFFER);
      p_rds(g_rec_sync[i]);
      g_rec_sync[i] = 0;
    } else {
      WARN("recorder: readback mapping failed; frame retained for retry\n");
      glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
      return;
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  }
}

static void rec_stop(void) {
  if (!g_rec_on)
    return;
  rec_drain(1);
  rec_close();
  rec_gl_free();
  g_rec_on = 0;
  backend_rec_state(0);
  slow_clock_set(0);
  g_recording = 0;
}

volatile int g_rec_exit; /* at exit: 1 = finalize, 2 = done */
void gpu_gl_rec_finish(void) {
  if (!g_rec_on)
    return;
  g_rec_exit = 1;
  u64 t0 = plat_ns();
  while (g_rec_exit != 2 && plat_ns() - t0 < 30000000000ull)
    plat_sleep_ns(10000000);
}

static void rec_capture(GLuint tex, const float* xf, int tw, int th) {
  if (g_rec_on && rec_failed()) {
    rec_stop();
    return;
  }
  if (g_rec_toggle) {
    g_rec_toggle = 0;
    if (g_rec_on)
      rec_stop();
    else
      rec_start();
  }
  if (!g_rec_on)
    return;
  /* a frame queued before F7 was pressed belongs to the old timeline */
  if (g_present_guest_ns && g_present_guest_ns < g_rec_vt0)
    return;
  u64 now = plat_ns();
  if (!g_slow_clock && g_rec_last && now - g_rec_last < 15500000ull)
    return; /* max 60/s (smooth mode: every real frame) */
  g_rec_last = now;
  rec_drain(0);
  u32 i = g_rec_k % REC_N;
  if (g_rec_sync[i]) {
    if (!g_slow_clock)
      return;
    rec_drain(1);
    if (g_rec_sync[i])
      return;
  } /* never write over a readback that's still pending */
  int dw = g_rec_w, dh = g_rec_w * th / (tw ? tw : 1);
  if (dh > g_rec_h) {
    dh = g_rec_h;
    dw = g_rec_h * tw / (th ? th : 1);
  }
  dw &= ~1;
  dh &= ~1;
  int ox = ((g_rec_w - dw) / 2) & ~1, oy = ((g_rec_h - dh) / 2) & ~1;
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glBindSampler(0, 0);
  for (int k = 0; k < 2; k++) {
    int sx = k ? 2 : 1;
    glBindFramebuffer(GL_FRAMEBUFFER, g_rec_fbo[k]);
    {
      GLenum b = GL_COLOR_ATTACHMENT0;
      glDrawBuffers(1, &b);
    }
    glViewport(0, 0, g_rec_w / sx, g_rec_h / sx);
    if (k)
      glClearColor(128.0f / 255, 128.0f / 255, 0, 0);
    else
      glClearColor(16.0f / 255, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(ox / sx, oy / sx, dw / sx, dh / sx);
    glUseProgram(g_rec_prog[k]);
    glUniform4fv(g_rec_xf[k], 1, xf);
    glBindVertexArray(g_scratch_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, g_rec_pbo[i]);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rec_fbo[0]);
  glReadPixels(0, 0, g_rec_w, g_rec_h, GL_RED, GL_UNSIGNED_BYTE, (void*)0);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rec_fbo[1]);
  glReadPixels(0, 0, g_rec_w / 2, g_rec_h / 2, GL_RG, GL_UNSIGNED_BYTE,
               (void*)(size_t)((size_t)g_rec_w * g_rec_h));
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  g_rec_sync[i] = p_rfs(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  {
    u64 source = g_present_guest_ns ? g_present_guest_ns : guest_ns();
    u64 ts = source > g_rec_vt0 ? source - g_rec_vt0 : 0;
    if (g_rec_n && ts < g_rec_lastts)
      ts = g_rec_lastts;
    g_rec_lastts = ts;
    g_rec_ts[i] = ts;
  }
  g_rec_n++;
  g_rec_k++;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glUseProgram(g_blit_prog);
}
#else
static void rec_capture(GLuint tex, const float* xf, int tw, int th) {
  (void)tex;
  (void)xf;
  (void)tw;
  (void)th;
}

void gpu_gl_rec_finish(void) {
}
#endif
