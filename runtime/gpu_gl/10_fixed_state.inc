/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of gpu_gl.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ fixed state */
static GLenum blend_factor(u32 v) {
  if (v & 0x4000)
    return v & ~0x4000u;
  switch (v) {
    case 1:
      return GL_ZERO;
    case 2:
      return GL_ONE;
    case 3:
      return GL_SRC_COLOR;
    case 4:
      return GL_ONE_MINUS_SRC_COLOR;
    case 5:
      return GL_SRC_ALPHA;
    case 6:
      return GL_ONE_MINUS_SRC_ALPHA;
    case 7:
      return GL_DST_ALPHA;
    case 8:
      return GL_ONE_MINUS_DST_ALPHA;
    case 9:
      return GL_DST_COLOR;
    case 10:
      return GL_ONE_MINUS_DST_COLOR;
    case 11:
      return GL_SRC_ALPHA_SATURATE;
    case 14:
      return GL_CONSTANT_COLOR;
    case 15:
      return GL_ONE_MINUS_CONSTANT_COLOR;
    case 16:
      return GL_SRC1_COLOR;
    case 17:
      return GL_ONE_MINUS_SRC1_COLOR;
    case 18:
      return GL_SRC1_ALPHA;
    case 19:
      return GL_ONE_MINUS_SRC1_ALPHA;
  }
  return GL_ONE;
}

static GLenum blend_eq(u32 v) {
  if (v >= 0x8000)
    return v;
  switch (v) {
    case 1:
      return GL_FUNC_ADD;
    case 2:
      return GL_FUNC_SUBTRACT;
    case 3:
      return GL_FUNC_REVERSE_SUBTRACT;
    case 4:
      return GL_MIN;
    case 5:
      return GL_MAX;
  }
  return GL_FUNC_ADD;
}

static GLenum cmp_func(u32 v) {
  if (v >= 0x200 && v <= 0x207)
    return v;
  if (v >= 1 && v <= 8)
    return GL_NEVER + (v - 1);
  return GL_ALWAYS;
}

static GLenum stencil_op(u32 v) {
  switch (v) {
    case 1:
      return GL_KEEP;
    case 2:
      return GL_ZERO;
    case 3:
      return GL_REPLACE;
    case 4:
      return GL_INCR;
    case 5:
      return GL_DECR;
    case 6:
      return GL_INVERT;
    case 7:
      return GL_INCR_WRAP;
    case 8:
      return GL_DECR_WRAP;
    case 0:
      return GL_ZERO;
  }
  return v;
}

/* fixed state signature: if no reg changed since the last draw ~70 GL calls get skipped (every call costs on
   intel's driver and a frame has ~1000 draws) */
static int g_state_ok;
static u32 g_state_sig[256];
static u64 st_state_skip;
/* native 0..1 depth (GL 4.5 clip control), remapping z*2-w in the shader loses precision far away */
static PFNGLCLIPCONTROLPROC p_clip;
static int g_clip_mode = -1;
static int g_gs_ok;

static void state_dirty(void) {
  g_state_ok = 0;
  g_gs_ok = 0;
}

/* WINDOW_ORIGIN (0x4EB) bit 0: window Y counts from the bottom of the target. almost every game uses the top,
   but games on the switch's OpenGL driver (deltarune, dead cells) draw their final pass with the bottom one.
   returns the target height when the flip applies, 0 if not */
static u32 origin_flip_h(const u32* r) {
  if (!(r[M3D_SET_WINDOW_ORIGIN] & 1))
    return 0;
  if (g_nrt && g_rt[0])
    return g_rt[0]->h;
  return g_zt ? g_zt->h : 0;
}

/* scissor Y range (min | max<<16) mirrored for a bottom-origin window */
static u32 origin_scissor_y(u32 ys, u32 oh) {
  if (!oh)
    return ys;
  u32 y0 = ys & 0xFFFF, y1 = ys >> 16;
  if (y1 > oh)
    y1 = oh;
  if (y0 > y1)
    y0 = y1;
  return (oh - y1) | ((oh - y0) << 16);
}

static void apply_state(GpuChannel* ch) {
  u32* r = ch->r3d;
  {
    u32 sig[256];
    int n = 0;
#define SR(a, b)                                                                                             \
  for (u32 q_ = (a); q_ <= (b); q_++)                                                                        \
    sig[n++] = r[q_];
    SR(0x280, 0x285)
    SR(0x300, 0x303)
    SR(0x35F, 0x35F)
    SR(0x36B, 0x36B)
    SR(0x372, 0x372)
    SR(0x380, 0x382)
    SR(0x3D5, 0x3D7)
    SR(0x3E4, 0x3E4)
    SR(0x4B3, 0x4B3)
    SR(0x4B8, 0x4BA)
    SR(0x4C3, 0x4C3)
    SR(0x4C7, 0x4CA) SR(0x4D0, 0x4DF) SR(0x4E0, 0x4E7) SR(0x4ED, 0x4ED) SR(0x546, 0x546) SR(0x55B, 0x55B)
        SR(0x565, 0x569) SR(0x56F, 0x56F) SR(0x591, 0x592) SR(0x646, 0x648) SR(0x680, 0x687) SR(0x780, 0x7BF)
            SR(0x4EB, 0x4EB)
#undef SR
                sig[n++] = g_zt ? 1u : 0u;
    sig[n++] = origin_flip_h(r);
    memcpy(&sig[n++], &g_draw_scale, 4);
    if (g_state_ok && !memcmp(sig, g_state_sig, (size_t)n * 4)) {
      st_state_skip++;
      return;
    }
    memcpy(g_state_sig, sig, (size_t)n * 4);
    g_state_ok = 1;
  }
  if (p_clip) {
    int m = r[M3D_SET_VIEWPORT_Z_CLIP] & 1;
    if (m != g_clip_mode) {
      p_clip(GL_LOWER_LEFT, m ? GL_ZERO_TO_ONE : GL_NEGATIVE_ONE_TO_ONE);
      g_clip_mode = m;
    }
  }
  /* grouped so only what changed hits GL */
  static u32 gs[16][20];
  int ok = g_gs_ok;
  g_gs_ok = 1;
#define GRP(id_, ...)                                                                                        \
  u32 k_##id_[] = { __VA_ARGS__ };                                                                           \
  if (!ok || memcmp(gs[id_], k_##id_, sizeof k_##id_))                                                       \
    if (memcpy(gs[id_], k_##id_, sizeof k_##id_))
  u32 gsc;
  memcpy(&gsc, &g_draw_scale, 4);
  float vt[6];
  memcpy(vt, &r[M3D_SET_VIEWPORT_SCALE_X(0)], 24);
  float sx = vt[0], sy = vt[1], tx = vt[3], ty = vt[4];
  u32 oh = origin_flip_h(r);
  GRP(0, r[M3D_SET_VIEWPORT_SCALE_X(0)], r[M3D_SET_VIEWPORT_SCALE_Y(0)], r[M3D_SET_VIEWPORT_SCALE_Z(0)],
      r[M3D_SET_VIEWPORT_OFFSET_X(0)], r[M3D_SET_VIEWPORT_OFFSET_Y(0)], r[M3D_SET_VIEWPORT_OFFSET_Z(0)],
      r[M3D_SET_VIEWPORT_Z_CLIP], r[M3D_SET_VIEWPORT_CLIP_HORIZONTAL(0)],
      r[M3D_SET_VIEWPORT_CLIP_VERTICAL(0)], r[M3D_SET_VIEWPORT_CLIP_MIN_Z(0)],
      r[M3D_SET_VIEWPORT_CLIP_MAX_Z(0)], r[M3D_SET_SCISSOR_ENABLE(0)], r[M3D_SET_SCISSOR_HORIZONTAL(0)],
      r[M3D_SET_SCISSOR_VERTICAL(0)], gsc, oh) {
    float x0 = tx - fabsf_(sx), y0 = ty - fabsf_(sy), w = 2 * fabsf_(sx), h = 2 * fabsf_(sy);
    if (w < 1 || h < 1) {
      u32 vx = r[M3D_SET_VIEWPORT_CLIP_HORIZONTAL(0)], vy = r[M3D_SET_VIEWPORT_CLIP_VERTICAL(0)];
      x0 = (float)(vx & 0xFFFF);
      w = (float)(vx >> 16);
      y0 = (float)(vy & 0xFFFF);
      h = (float)(vy >> 16);
    }
    if (oh)
      y0 = (float)oh - (y0 + h);
    glViewportIndexedf(0, x0 * g_draw_scale, y0 * g_draw_scale, w * g_draw_scale, h * g_draw_scale);
    float n, f;
    memcpy(&n, &r[M3D_SET_VIEWPORT_CLIP_MIN_Z(0)], 4);
    memcpy(&f, &r[M3D_SET_VIEWPORT_CLIP_MAX_Z(0)], 4);
    /* depth goes through the viewport transform (z*scale_z+translate_z) like on hw / yuzu's vk backend.
     SMO's fog pass draws at z=1 with NOTEQUAL to skip the sky, so this has to be exact */
    if (vt[2] != 0.0f || vt[5] != 0.0f) {
      float red = (r[M3D_SET_VIEWPORT_Z_CLIP] & 1) ? 0.0f : 1.0f;
      n = vt[5] - vt[2] * red;
      f = vt[5] + vt[2];
      if (fabsf_(n) < 1e-6f)
        n = 0.0f;
      if (fabsf_(n - 1.0f) < 1e-6f)
        n = 1.0f;
      if (fabsf_(f) < 1e-6f)
        f = 0.0f;
      if (fabsf_(f - 1.0f) < 1e-6f)
        f = 1.0f;
    }
    glDepthRangeIndexed(0, n, f);
    if (r[M3D_SET_SCISSOR_ENABLE(0)] & 1) {
      u32 xs = r[M3D_SET_SCISSOR_HORIZONTAL(0)], ys = origin_scissor_y(r[M3D_SET_SCISSOR_VERTICAL(0)], oh);
      glEnable(GL_SCISSOR_TEST);
      glScissorIndexed(0, (GLint)((xs & 0xFFFF) * g_draw_scale), (GLint)((ys & 0xFFFF) * g_draw_scale),
                       (GLsizei)(((xs >> 16) - (xs & 0xFFFF)) * g_draw_scale + 0.5f),
                       (GLsizei)(((ys >> 16) - (ys & 0xFFFF)) * g_draw_scale + 0.5f));
    } else
      glDisable(GL_SCISSOR_TEST);
  }
  /* raster state (winding flips with the Y flip) */
  {
    float w = 2 * fabsf_(sx), h = 2 * fabsf_(sy);
    int yflip = ((w < 1 || h < 1) ? 0 : (sy < 0)) ^ (oh ? 1 : 0);
    GRP(1, r[M3D_OGL_SET_CULL], r[M3D_OGL_SET_FRONT_FACE], r[M3D_OGL_SET_CULL_FACE],
        r[M3D_SET_FRONT_POLYGON_MODE], r[M3D_SET_POLY_OFFSET_FILL], r[M3D_SET_SLOPE_SCALE_DEPTH_BIAS],
        r[M3D_SET_DEPTH_BIAS], (u32)yflip) {
      if (r[M3D_OGL_SET_CULL]) {
        glEnable(GL_CULL_FACE);
        glCullFace(r[M3D_OGL_SET_CULL_FACE] == M3D_OGL_SET_CULL_FACE_V_FRONT            ? GL_FRONT
                   : r[M3D_OGL_SET_CULL_FACE] == M3D_OGL_SET_CULL_FACE_V_FRONT_AND_BACK ? GL_FRONT_AND_BACK
                                                                                        : GL_BACK);
      } else
        glDisable(GL_CULL_FACE);
      {
        GLenum ff = r[M3D_OGL_SET_FRONT_FACE] == 0x900 ? GL_CW : GL_CCW;
        if (yflip)
          ff = ff == GL_CW ? GL_CCW : GL_CW;
        glFrontFace(ff);
      }
      glPolygonMode(GL_FRONT_AND_BACK,
                    r[M3D_SET_FRONT_POLYGON_MODE] == M3D_SET_FRONT_POLYGON_MODE_V_LINE    ? GL_LINE
                    : r[M3D_SET_FRONT_POLYGON_MODE] == M3D_SET_FRONT_POLYGON_MODE_V_POINT ? GL_POINT
                                                                                          : GL_FILL);
      if (r[M3D_SET_POLY_OFFSET_FILL]) {
        float fac, un;
        memcpy(&fac, &r[M3D_SET_SLOPE_SCALE_DEPTH_BIAS], 4);
        memcpy(&un, &r[M3D_SET_DEPTH_BIAS], 4);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(fac, un);
      } else
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
  }
  /* depth / stencil */
  {
    u32 z = g_zt ? 1u : 0u;
    GRP(2, z, r[M3D_SET_DEPTH_TEST], r[M3D_SET_DEPTH_FUNC], r[M3D_SET_DEPTH_WRITE], r[M3D_SET_STENCIL_TEST],
        r[M3D_SET_STENCIL_OP_FAIL], r[M3D_SET_STENCIL_OP_ZFAIL], r[M3D_SET_STENCIL_OP_ZPASS],
        r[M3D_SET_STENCIL_FUNC], r[M3D_SET_STENCIL_FUNC_REF], r[M3D_SET_STENCIL_FUNC_MASK],
        r[M3D_SET_STENCIL_MASK], r[M3D_SET_TWO_SIDED_STENCIL_TEST], r[M3D_SET_BACK_STENCIL_OP_FAIL],
        r[M3D_SET_BACK_STENCIL_OP_ZFAIL], r[M3D_SET_BACK_STENCIL_OP_ZPASS], r[M3D_SET_BACK_STENCIL_FUNC],
        r[M3D_SET_BACK_STENCIL_FUNC_REF], r[M3D_SET_BACK_STENCIL_MASK], r[M3D_SET_BACK_STENCIL_FUNC_MASK]) {
      if (r[M3D_SET_DEPTH_TEST] && g_zt) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(cmp_func(r[M3D_SET_DEPTH_FUNC]));
      } else
        glDisable(GL_DEPTH_TEST);
      glDepthMask(r[M3D_SET_DEPTH_WRITE] && g_zt ? GL_TRUE : GL_FALSE);
      if (r[M3D_SET_STENCIL_TEST] && g_zt) {
        glEnable(GL_STENCIL_TEST);
        glStencilFuncSeparate(GL_FRONT, cmp_func(r[M3D_SET_STENCIL_FUNC]), r[M3D_SET_STENCIL_FUNC_REF],
                              r[M3D_SET_STENCIL_FUNC_MASK]);
        glStencilOpSeparate(GL_FRONT, stencil_op(r[M3D_SET_STENCIL_OP_FAIL]),
                            stencil_op(r[M3D_SET_STENCIL_OP_ZFAIL]), stencil_op(r[M3D_SET_STENCIL_OP_ZPASS]));
        glStencilMaskSeparate(GL_FRONT, r[M3D_SET_STENCIL_MASK]);
        if (r[M3D_SET_TWO_SIDED_STENCIL_TEST]) {
          glStencilFuncSeparate(GL_BACK, cmp_func(r[M3D_SET_BACK_STENCIL_FUNC]),
                                r[M3D_SET_BACK_STENCIL_FUNC_REF], r[M3D_SET_BACK_STENCIL_FUNC_MASK]);
          glStencilOpSeparate(GL_BACK, stencil_op(r[M3D_SET_BACK_STENCIL_OP_FAIL]),
                              stencil_op(r[M3D_SET_BACK_STENCIL_OP_ZFAIL]),
                              stencil_op(r[M3D_SET_BACK_STENCIL_OP_ZPASS]));
          glStencilMaskSeparate(GL_BACK, r[M3D_SET_BACK_STENCIL_MASK]);
        } else {
          glStencilFuncSeparate(GL_BACK, cmp_func(r[M3D_SET_STENCIL_FUNC]), r[M3D_SET_STENCIL_FUNC_REF],
                                r[M3D_SET_STENCIL_FUNC_MASK]);
          glStencilOpSeparate(GL_BACK, stencil_op(r[M3D_SET_STENCIL_OP_FAIL]),
                              stencil_op(r[M3D_SET_STENCIL_OP_ZFAIL]),
                              stencil_op(r[M3D_SET_STENCIL_OP_ZPASS]));
          glStencilMaskSeparate(GL_BACK, r[M3D_SET_STENCIL_MASK]);
        }
      } else
        glDisable(GL_STENCIL_TEST);
    }
  }
  /* blend + color masks */
  GRP(3, r[M3D_SET_ALPHA_TO_COVERAGE_DITHER_CONTROL] & 1, r[M3D_SET_BLEND_CONST_RED],
      r[M3D_SET_BLEND_CONST_GREEN], r[M3D_SET_BLEND_CONST_BLUE], r[M3D_SET_BLEND_CONST_ALPHA]) {
    if (r[M3D_SET_ALPHA_TO_COVERAGE_DITHER_CONTROL] & 1)
      glEnable(GL_FRAMEBUFFER_SRGB);
    else
      glDisable(GL_FRAMEBUFFER_SRGB); /* framebuffer_srgb */
    float bc[4];
    memcpy(bc, &r[M3D_SET_BLEND_CONST_RED], 16);
    glBlendColor(bc[0], bc[1], bc[2], bc[3]);
  }
  for (int i = 0; i < 8; i++) {
    u32 cm = r[M3D_SET_SINGLE_CT_WRITE_CONTROL] ? r[M3D_SET_CT_WRITE(0)] : r[M3D_SET_CT_WRITE(i)];
    int en = r[M3D_SET_BLEND(i)];
    u32* b = &r[M3D_SET_BLEND_PER_TARGET_SEPARATE_FOR_ALPHA(i)];
    u32 k[12] = { cm & 0xFFFF, (u32)en, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    if (en) {
      k[2] = r[M3D_SET_BLEND_STATE_PER_TARGET];
      if (r[M3D_SET_BLEND_STATE_PER_TARGET]) {
        k[3] = b[1];
        k[4] = b[2];
        k[5] = b[3];
        k[6] = b[4];
        k[7] = b[5];
        k[8] = b[6];
      } else {
        k[3] = r[M3D_SET_BLEND_COLOR_OP];
        k[4] = r[M3D_SET_BLEND_COLOR_SOURCE_COEFF];
        k[5] = r[M3D_SET_BLEND_COLOR_DEST_COEFF];
        k[6] = r[M3D_SET_BLEND_ALPHA_OP];
        k[7] = r[M3D_SET_BLEND_ALPHA_SOURCE_COEFF];
        k[8] = r[M3D_SET_BLEND_ALPHA_DEST_COEFF];
      }
    }
    if (ok && !memcmp(gs[4 + i], k, sizeof k))
      continue;
    memcpy(gs[4 + i], k, sizeof k);
    glColorMaski(i, (cm & 0xF) != 0, (cm & 0xF0) != 0, (cm & 0xF00) != 0, (cm & 0xF000) != 0);
    if (en) {
      glEnablei(GL_BLEND, i);
      /* hw always uses the alpha fields, separate_alpha doesn't turn them off (yuzu does the same). menu
         alpha masks need this */
      if (r[M3D_SET_BLEND_STATE_PER_TARGET]) {
        glBlendEquationSeparatei(i, blend_eq(b[1]), blend_eq(b[4] ? b[4] : b[1]));
        glBlendFuncSeparatei(i, blend_factor(b[2]), blend_factor(b[3]), blend_factor(b[5] ? b[5] : b[2]),
                             blend_factor(b[6] ? b[6] : b[3]));
      } else {
        glBlendEquationSeparatei(
            i, blend_eq(r[M3D_SET_BLEND_COLOR_OP]),
            blend_eq(r[M3D_SET_BLEND_ALPHA_OP] ? r[M3D_SET_BLEND_ALPHA_OP] : r[M3D_SET_BLEND_COLOR_OP]));
        glBlendFuncSeparatei(
            i, blend_factor(r[M3D_SET_BLEND_COLOR_SOURCE_COEFF]),
            blend_factor(r[M3D_SET_BLEND_COLOR_DEST_COEFF]),
            blend_factor(r[M3D_SET_BLEND_ALPHA_SOURCE_COEFF] ? r[M3D_SET_BLEND_ALPHA_SOURCE_COEFF]
                                                             : r[M3D_SET_BLEND_COLOR_SOURCE_COEFF]),
            blend_factor(r[M3D_SET_BLEND_ALPHA_DEST_COEFF] ? r[M3D_SET_BLEND_ALPHA_DEST_COEFF]
                                                           : r[M3D_SET_BLEND_COLOR_DEST_COEFF]));
      }
    } else
      glDisablei(GL_BLEND, i);
  }
  GRP(12, r[M3D_SET_DA_PRIMITIVE_RESTART], r[M3D_SET_DA_PRIMITIVE_RESTART_INDEX],
      r[M3D_SET_ALIASED_LINE_WIDTH_FLOAT], r[M3D_SET_POINT_SIZE]) {
    if (r[M3D_SET_DA_PRIMITIVE_RESTART]) {
      glEnable(GL_PRIMITIVE_RESTART);
      glPrimitiveRestartIndex(r[M3D_SET_DA_PRIMITIVE_RESTART_INDEX]);
    } else
      glDisable(GL_PRIMITIVE_RESTART);
    {
      float lw;
      memcpy(&lw, &r[M3D_SET_ALIASED_LINE_WIDTH_FLOAT], 4);
      if (lw > 0 && lw < 64)
        glLineWidth(lw);
    }
    {
      float ps;
      memcpy(&ps, &r[M3D_SET_POINT_SIZE], 4);
      if (ps > 0 && ps < 256)
        glPointSize(ps);
    }
  }
#undef GRP
}
