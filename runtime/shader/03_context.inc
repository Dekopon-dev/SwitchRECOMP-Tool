/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of shader.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ context */
typedef struct {
  const u64* w;
  u32 nwords;
  ShaderInfo* si;
  int stage;
  Sb out;
  Sb decl;
  u8 used_reg[256];
  u8 used_pred[8];
  int uses_cc;
  u8 in_used[32], out_used[32];
  int uses_local, uses_shared, uses_img_raw;
  u8 leader[65536 / 8];
  int max_idx;
  int has_flow;
  int indent;
  u8 gtag[256]; /* reg -> global buffer it holds the base of (index+1) */
  u8 tgt[65536 / 8]; /* branch targets (BRA/SSY/PBK/PCNT and BRX table) */
  u32* pop_tgt; /* static stack resolution: target of each SYNC/BRK/CONT (0 = unreachable) */
  int stk_static; /* 1 if SSY/PBK/PCNT got resolved statically (no stack arrays emitted) */
  int uses_stk[3]; /* which dynamic stacks are used: 0 ssy 1 pbk 2 pcnt */
  u8 wtag[256]; /* 1: reg = IPA(position.w), 2: reg = RCP of that (same block only) */
  int tag_r, tag_v; /* label set by the current instruction */
  int nest; /* structured mode: inside an if, so don't label anything (it doesn't dominate the
                          rest) */
} Ctx;

#define IDX_OK(i) ((i) >= 11 && ((i) - 10) % 4 != 0)

/* RZ (255) reads as 0. vector operands that start at RZ (STG.128 RZ) go past it, those are 0 too and not r256
 */
static char* R(Ctx* c, u32 r) {
  if (r >= 255)
    return "0u";
  c->used_reg[r] = 1;
  return T("r%u", r);
}

static char* RF(Ctx* c, u32 r) {
  if (r == 255)
    return "0.0";
  c->used_reg[r] = 1;
  return T("uintBitsToFloat(r%u)", r);
}

static char* P(Ctx* c, u32 p) {
  if (p == 7)
    return "true";
  c->used_pred[p] = 1;
  return T("p%u", p);
}

static char* PN(Ctx* c, u32 p, int neg) {
  char* s = P(c, p);
  if (neg)
    return T("(!%s)", s);
  return s;
}

static char* CB(Ctx* c, u32 idx, u32 off) {
  c->si->cbuf_mask |= 1u << idx;
  if (idx < 18 && off + 16 > c->si->cbuf_max[idx])
    c->si->cbuf_max[idx] = (off | 15) + 1;
  return T("floatBitsToUint(cb%u.d[%u].%c)", idx, off >> 4, "xyzw"[(off >> 2) & 3]);
}

static char* CBF(Ctx* c, u32 idx, u32 off) {
  c->si->cbuf_mask |= 1u << idx;
  if (idx < 18 && off + 16 > c->si->cbuf_max[idx])
    c->si->cbuf_max[idx] = (off | 15) + 1;
  return T("cb%u.d[%u].%c", idx, off >> 4, "xyzw"[(off >> 2) & 3]);
}

static void emitl(Ctx* c, const char* f, ...) {
  char tmp[4096];
  va_list ap;
  va_start(ap, f);
  vsnprintf(tmp, sizeof tmp, f, ap);
  va_end(ap);
  for (int i = 0; i < c->indent; i++)
    sb_put(&c->out, "  ");
  sb_put(&c->out, tmp);
  sb_put(&c->out, "\n");
}

static void setr(Ctx* c, u32 r, const char* e) {
  if (r >= 255)
    return; /* RZ (and vector parts past it): discard */
  c->used_reg[r] = 1;
  emitl(c, "r%u = %s;", r, e);
}

static void setrf(Ctx* c, u32 r, const char* e) {
  setr(c, r, T("floatBitsToUint(%s)", e));
}

static void setp(Ctx* c, u32 p, const char* e) {
  if (p == 7)
    return;
  c->used_pred[p] = 1;
  emitl(c, "p%u = %s;", p, e);
}

static const char* bop(u32 op, const char* a, const char* b);

/* write the predicate pair for FSETP/ISETP/PSETP/CSETP, skip the temp if only one gets used */
static void setp2(Ctx* c, u32 pa, u32 pb, u32 bo, const char* t, const char* pc) {
  if (pa != 7 && pb != 7) {
    emitl(c, "{ bool t_ = %s;", t);
    c->indent++;
    setp(c, pa, bop(bo, "t_", pc));
    setp(c, pb, bop(bo, "(!t_)", pc));
    c->indent--;
    emitl(c, "}");
  } else if (pa != 7)
    setp(c, pa, bop(bo, t, pc));
  else if (pb != 7)
    setp(c, pb, bop(bo, T("(!%s)", t), pc));
}

/* operand B per encoding */
static u32 cb_idx(u64 w) {
  return B(w, 34, 5);
}

static u32 cb_off(u64 w) {
  return B(w, 20, 14) * 4;
}

/* is c0[0x110+16k] an NVN ssbo address? returns k+1 or 0 */
static u8 gbuf_tag_off(Ctx* c, u32 off);
static u8 gbuf_tag(Ctx* c, u64 w) {
  if (cb_idx(w) != 0)
    return 0;
  return gbuf_tag_off(c, cb_off(w));
}
static u8 gbuf_tag_off(Ctx* c, u32 off) {
  /* NVN keeps the {address,size} storage buffer descriptors anywhere in c0[0x110..0x610] (same range yuzu
     uses). totk's fragment shaders read theirs at 0x510..0x550 and with a smaller limit those loads gave 0
     and the lighting went dark. SWR_GBUF_RANGE_HI (tests): deko3d homebrew keeps the fragment ones at 0x730
   */
  static u32 hi_env = 0;
  if (!hi_env) {
    const char* e = getenv("SWR_GBUF_RANGE_HI");
    hi_env = e ? (u32)strtoul(e, NULL, 0) : 0x610;
  }
  u32 lo = 0x110, hi = hi_env;
  if (off < lo || off >= hi || (off & 15))
    return 0;
  ShaderInfo* si = c->si;
  for (int i = 0; i < si->ngbuf; i++)
    if (si->gbuf_cbuf_off[i] == off)
      return (u8)(i + 1);
  if (si->ngbuf >= (c->stage == ST_CS ? 16 : 8))
    return 0;
  si->gbuf_cbuf_off[si->ngbuf++] = off;
  return (u8)si->ngbuf;
}

static char* imm20f(u64 w) {
  u32 v = (B(w, 20, 19) << 12) | (B(w, 56, 1) << 31);
  return T("uintBitsToFloat(0x%Xu)", v);
}

static u32 imm20i_v(u64 w) {
  u32 v = B(w, 20, 19);
  if (B(w, 56, 1))
    v |= 0xFFF80000u;
  return v;
}

static char* imm20i(u64 w) {
  return T("0x%Xu", imm20i_v(w));
}

static char* imm32(u64 w) {
  return T("0x%Xu", B(w, 20, 32));
}

static char* imm32f(u64 w) {
  return T("uintBitsToFloat(0x%Xu)", B(w, 20, 32));
}

/* kind: 0 reg(20) 1 cbuf 2 imm20 3 imm32 4 reg39 */
static char* opB(Ctx* c, u64 w, int kind) {
  switch (kind) {
    case 0:
      return R(c, B(w, 20, 8));
    case 1:
      return CB(c, cb_idx(w), cb_off(w));
    case 2:
      return imm20i(w);
    case 3:
      return imm32(w);
    default:
      return R(c, B(w, 39, 8));
  }
}

static char* opBf(Ctx* c, u64 w, int kind) {
  switch (kind) {
    case 0:
      return RF(c, B(w, 20, 8));
    case 1:
      return CBF(c, cb_idx(w), cb_off(w));
    case 2:
      return imm20f(w);
    case 3:
      return imm32f(w);
    default:
      return RF(c, B(w, 39, 8));
  }
}

static char* fneg_abs(const char* e, int neg, int abs) {
  const char* x = e;
  if (abs)
    x = T("abs(%s)", x);
  if (neg)
    x = T("(-%s)", x);
  return (char*)x;
}

static char* fsat(const char* e, int sat) {
  return sat ? T("clamp(%s,0.0,1.0)", e) : (char*)e;
}

static const char* fcmp_expr(u32 op, const char* a, const char* b) {
  switch (op) {
    case 0:
      return "false";
    case 1:
      return T("(%s < %s)", a, b);
    case 2:
      return T("(%s == %s)", a, b);
    case 3:
      return T("(%s <= %s)", a, b);
    case 4:
      return T("(%s > %s)", a, b);
    case 5:
      return T("(%s != %s && !isnan(%s) && !isnan(%s))", a, b, a, b);
    case 6:
      return T("(%s >= %s)", a, b);
    case 7:
      return T("(!isnan(%s) && !isnan(%s))", a, b);
    case 8:
      return T("(isnan(%s) || isnan(%s))", a, b);
    case 9:
      return T("(%s < %s || isnan(%s) || isnan(%s))", a, b, a, b);
    case 10:
      return T("(%s == %s || isnan(%s) || isnan(%s))", a, b, a, b);
    case 11:
      return T("(%s <= %s || isnan(%s) || isnan(%s))", a, b, a, b);
    case 12:
      return T("(%s > %s || isnan(%s) || isnan(%s))", a, b, a, b);
    case 13:
      return T("(%s != %s)", a, b);
    case 14:
      return T("(%s >= %s || isnan(%s) || isnan(%s))", a, b, a, b);
    default:
      return "true";
  }
}

static const char* icmp_expr(u32 op, const char* a, const char* b, int sgn) {
  const char* A = sgn ? T("int(%s)", a) : a;
  const char* Bb = sgn ? T("int(%s)", b) : b;
  switch (op) {
    case 0:
      return "false";
    case 1:
      return T("(%s < %s)", A, Bb);
    case 2:
      return T("(%s == %s)", A, Bb);
    case 3:
      return T("(%s <= %s)", A, Bb);
    case 4:
      return T("(%s > %s)", A, Bb);
    case 5:
      return T("(%s != %s)", A, Bb);
    case 6:
      return T("(%s >= %s)", A, Bb);
    default:
      return "true";
  }
}

static const char* bop(u32 op, const char* a, const char* b) {
  if (!strcmp(b, "true")) {
    if (op == 0)
      return a;
    if (op == 1)
      return "true";
    if (op == 2)
      return T("(!%s)", a);
  } /* PT */
  else if (!strcmp(b, "(!true)")) {
    if (op == 0)
      return "false";
    if (op == 1 || op == 2)
      return a;
  } /* !PT */
  switch (op) {
    case 0:
      return T("(%s && %s)", a, b);
    case 1:
      return T("(%s || %s)", a, b);
    case 2:
      return T("(%s != %s)", a, b);
  }
  return a;
}

/* ============================================================ attributes */
static char* attr_read_idx(Ctx* c, u32 addr, int is_output, const char* gs_index) {
  u32 comp = (addr >> 2) & 3;
  if (addr >= 0x80 && addr < 0x280) {
    u32 i = (addr - 0x80) >> 4;
    if (is_output) {
      c->out_used[i] = 1;
      return T("floatBitsToUint(out_attr%u.%c)", i, "xyzw"[comp]);
    }
    c->in_used[i] = 1;
    if (c->stage == ST_VS && (c->si->attr_int_mask >> i) & 1)
      return T("uint(in_attr%u.%c)", i, "xyzw"[comp]);
    if (c->stage == ST_GS)
      return T("floatBitsToUint(in_attr%u[%s].%c)", i, gs_index ? gs_index : "0", "xyzw"[comp]);
    return T("floatBitsToUint(in_attr%u.%c)", i, "xyzw"[comp]);
  }
  if (addr >= 0x70 && addr < 0x80) {
    if (c->stage == ST_FS) {
      c->si->uses_position_in = 1;
      if (comp == 3)
        return "floatBitsToUint(1.0/gl_FragCoord.w)";
      if (comp < 2)
        return T("floatBitsToUint(gl_FragCoord.%c*swr_rs.x)", "xy"[comp]);
      return T("floatBitsToUint(gl_FragCoord.%c)", "xyzw"[comp]);
    }
    if (c->stage == ST_VS)
      return T("floatBitsToUint(gl_Position.%c)", "xyzw"[comp]);
    return T("floatBitsToUint(gl_in[%s].gl_Position.%c)", gs_index ? gs_index : "0", "xyzw"[comp]);
  }
  switch (addr) {
    case 0x2FC:
      return c->stage == ST_VS ? "uint(gl_VertexID)" : "0u";
    case 0x2F8:
      return c->stage == ST_VS ? "uint(gl_InstanceID)" : "0u";
    case 0x3FC:
      c->si->uses_front_face = 1;
      return c->stage == ST_FS ? "(gl_FrontFacing? 0xFFFFFFFFu : 0u)" : "0u";
    case 0x60:
      return c->stage == ST_FS ? "uint(gl_PrimitiveID)" : "0u";
    case 0x64:
      return c->stage != ST_FS ? "0u"
             : g_vs_layer_ext  ? "uint(gl_Layer)"
                               : "uint(swr_at.w)"; /* layer by layer: the runtime passes it */
    case 0x68:
      return "0u";
    case 0x6C:
      return "floatBitsToUint(1.0)";
    case 0x2E0:
    case 0x2E4:
      return c->stage == ST_FS ? T("floatBitsToUint(gl_PointCoord.%c)", "xy"[(addr >> 2) & 1]) : "0u";
  }
  if (addr >= 0x2C0 && addr < 0x2E0)
    return "0u";
  return "0u";
}
static char* attr_read(Ctx* c, u32 addr, int is_output) {
  return attr_read_idx(c, addr, is_output, NULL);
}

static void attr_write(Ctx* c, u32 addr, const char* val) {
  u32 comp = (addr >> 2) & 3;
  if (addr >= 0x80 && addr < 0x280) {
    u32 i = (addr - 0x80) >> 4;
    c->out_used[i] = 1;
    emitl(c, "out_attr%u.%c = uintBitsToFloat(%s);", i, "xyzw"[comp], val);
    return;
  }
  if (addr >= 0x70 && addr < 0x80) {
    emitl(c, "gl_Position.%c = uintBitsToFloat(%s);", "xyzw"[comp], val);
    return;
  }
  switch (addr) {
    case 0x6C:
      c->si->writes_point_size = 1;
      emitl(c, "gl_PointSize = uintBitsToFloat(%s);", val);
      return;
    case 0x64:
      c->si->writes_layer = 1;
      emitl(c, "SWR_SET_LAYER(int(%s));", val);
      return;
    case 0x68:
      emitl(c, "/* viewport index */");
      return;
  }
  if (addr >= 0x2C0 && addr < 0x2E0) {
    emitl(c, "gl_ClipDistance[%u] = uintBitsToFloat(%s);", (addr - 0x2C0) >> 2, val);
    c->si->uses_clip_mask |= 1 << ((addr - 0x2C0) >> 2);
    return;
  }
  emitl(c, "/* escritura a atributo %x ignorada */", addr);
}
