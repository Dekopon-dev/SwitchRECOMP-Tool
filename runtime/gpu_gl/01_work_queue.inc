/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ work queue */
enum {
  WK_SUBMIT,
  WK_PRESENT_CPU,
  WK_PRESENT_ADDR,
  WK_SHOT,
  WK_SYNC,
  WK_DUMP
};

typedef struct {
  int kind;
  u64* ent;
  u32 n, syncpt, incs, wait_id, wait_val;
  u32* px;
  int w, h;
  u64 addr;
  u32 fmt;
  PCond* done_cv;
  volatile int* done;
  char path[256];
  u64 result;
  u64 sub_ns;
} Work;

#define QN 1024
static Work q[QN];
static int qh, qt;
static PMutex g_ql;
static PCond g_qcv, g_qspace;

static void q_push(Work* w) {
  pm_lock(&g_ql);
  while (((qh + 1) % QN) == qt)
    pc_wait(&g_qspace, &g_ql, 1000000);
  q[qh] = *w;
  qh = (qh + 1) % QN;
  pc_signal(&g_qcv);
  pm_unlock(&g_ql);
}

static int q_pop(Work* w, i64 timeout) {
  pm_lock(&g_ql);
  if (qh == qt)
    pc_wait(&g_qcv, &g_ql, timeout);
  if (qh == qt) {
    pm_unlock(&g_ql);
    return 0;
  }
  *w = q[qt];
  qt = (qt + 1) % QN;
  pc_signal(&g_qspace);
  pm_unlock(&g_ql);
  return 1;
}

/* ============================================================ GL helpers */
static GLuint compile(GLenum type, const char* src, char* err, int errn) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, NULL);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    if (err)
      glGetShaderInfoLog(s, errn, NULL, err);
    glDeleteShader(s);
    return 0;
  }
  return s;
}

static GLuint link2(GLuint a, GLuint b, GLuint c3) {
  GLuint p = glCreateProgram();
  if (a)
    glAttachShader(p, a);
  if (b)
    glAttachShader(p, b);
  if (c3)
    glAttachShader(p, c3);
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(p, 2048, NULL, log);
    WARN("GL link: %s\n", log);
    return 0;
  }
  return p;
}
