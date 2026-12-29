/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of shader.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ per-instruction translation */
static u32 bra_target(u64 w, u32 idx) {
  i32 off = (i32)(B(w, 20, 24) << 8) >> 8;
  u32 t = (u32)((i32)idx + 1 + off / 8);
  if (t >= 10 && (t - 10) % 4 == 0)
    t++; /* sched control word, skip */
  return t;
}

static void unsupported(Ctx* c, const char* name, u64 w) {
  c->si->unsupported++;
  if (!c->si->first_unsupported[0])
    snprintf(c->si->first_unsupported, 64, "%s %016llx", name, (unsigned long long)w);
  emitl(c, "/* untranslated: %s */", name);
}

static void inst(Ctx* c, u32 idx, u64 w, const Op* op);

static void emit_guarded(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 pg = B(w, 16, 3), pn = B(w, 19, 1);
  int id = op->id;
  int is_flow = id == O_BRA || id == O_SYNC || id == O_BRK || id == O_EXIT || id == O_KIL || id == O_CONT ||
                id == O_SSY || id == O_PBK || id == O_PCNT;
  /* SSY/PBK/PCNT/PRET/CAL ignore the predicate field (reads as P0) */
  if (id == O_SSY || id == O_PBK || id == O_PCNT || id == O_PRET || id == O_CAL || id == O_PEXIT) {
    inst(c, idx, w, op);
    return;
  }
  if (pg == 7 && pn) {
    emitl(c, "/* never: %s */", op->name);
    return;
  }
  if (pg == 7 || is_flow == 2) {
    inst(c, idx, w, op);
    return;
  }
  emitl(c, "if(%s) {", PN(c, pg, pn));
  c->indent++;
  inst(c, idx, w, op);
  c->indent--;
  emitl(c, "}");
}

/* emit + label bookkeeping: any rN write kills its label, only instructions without a predicate set one */
static void emit_tracked(Ctx* c, u32 idx, u64 w, const Op* op) {
  size_t s0 = c->out.n;
  c->tag_r = -1;
  c->tag_v = 0;
  emit_guarded(c, idx, w, op);
  for (size_t k = s0; k + 1 < c->out.n; k++) {
    const char* p = c->out.p + k;
    if (p[0] == 'r' && p[1] >= '0' && p[1] <= '9' &&
        (k == s0 || !(isalnum((unsigned char)p[-1]) || p[-1] == '_'))) {
      u32 r = 0;
      const char* q = p + 1;
      while (*q >= '0' && *q <= '9') {
        r = r * 10 + (u32)(*q - '0');
        q++;
      }
      if (q[0] == ' ' && q[1] == '=' && q[2] != '=' && r < 256)
        c->wtag[r] = 0;
    }
  }
  if (c->tag_r >= 0 && c->tag_r < 255 && !c->nest && B(w, 16, 3) == 7 && !B(w, 19, 1))
    c->wtag[c->tag_r] = (u8)c->tag_v;
  c->tag_r = -1;
}

static void exit_epilogue(Ctx* c) {
  if (c->stage == ST_FS) {
    u32 target = c->si->sph[18], flags = c->si->sph[19];
    u32 reg = 0;
    for (int rt = 0; rt < 8; rt++) {
      u32 m = (target >> (rt * 4)) & 15;
      if (!m)
        continue;
      c->si->frag_rt_mask |= 1u << rt;
      for (int k = 0; k < 4; k++) {
        if (m & (1u << k)) {
          if ((c->si->rt_int_mask >> rt) & 1)
            emitl(c, "frag_color%d.%c = %s;", rt, "xyzw"[k],
                  ((c->si->rt_sint_mask >> rt) & 1) ? T("int(%s)", R(c, reg)) : R(c, reg));
          else
            emitl(c, "frag_color%d.%c = %s;", rt, "xyzw"[k], RF(c, reg));
        }
        reg++;
      }
    }
    /* the sample mask sits at colors_end and depth at colors_end+1, with or without a sample mask */
    if (flags & 2) {
      c->si->writes_depth = 1;
      emitl(c, "gl_FragDepth = %s;", RF(c, reg + 1));
    }
  }
  emitl(c, "return;");
}

/* integer ops that can carry a buffer base through an address calc (base + index*stride, masks, selects).
   MOV/IADD/ISCADD set their own tag below */
static int addr_op(int id, int* breg, int* creg) {
  *breg = *creg = 0;
  switch (id) {
    case O_IADD3_R:
      *breg = 1;
      *creg = 1;
      return 1;
    case O_IADD3_C:
    case O_IADD3_I:
      *creg = 1;
      return 1;
    case O_LEA_LR:
    case O_LEA_HR:
      *breg = 1;
      return 1;
    case O_LEA_LC:
    case O_LEA_LI:
    case O_LEA_HC:
      return 1;
    case O_XMAD_R:
    case O_IMAD_R:
      *breg = 1;
      *creg = 1;
      return 1;
    case O_XMAD_RC:
    case O_IMAD_RC:
      *breg = 1;
      return 1;
    case O_XMAD_CR:
    case O_IMAD_CR:
    case O_XMAD_I:
    case O_IMAD_I:
      *creg = 1;
      return 1;
    case O_IMAD32I:
      return 1;
    case O_LOP_R:
    case O_LOP3_R:
    case O_SEL_R:
      *breg = 1;
      return 1;
    case O_LOP_C:
    case O_LOP_I:
    case O_LOP32I:
    case O_LOP3_C:
    case O_LOP3_I:
    case O_SEL_C:
    case O_SEL_I:
      return 1;
    case O_IADD32I:
      return 1;
  }
  return 0;
}

/* float */
static int inst_float(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_FADD_R:
    case O_FADD_C:
    case O_FADD_I: {
      char* A = fneg_abs(RF(c, a), B(w, 48, 1), B(w, 46, 1));
      char* Bv = fneg_abs(opBf(c, w, id - O_FADD_R), B(w, 45, 1), B(w, 49, 1));
      setrf(c, d, fsat(T("(%s + %s)", A, Bv), B(w, 50, 1)));
      break;
    }
    case O_FADD32I: {
      char* A = fneg_abs(RF(c, a), B(w, 56, 1), B(w, 54, 1));
      char* Bv = fneg_abs(imm32f(w), B(w, 53, 1), B(w, 57, 1));
      setrf(c, d, T("(%s + %s)", A, Bv));
      break;
    }
    case O_FMUL_R:
    case O_FMUL_C:
    case O_FMUL_I: {
      char* Bv = opBf(c, w, id - O_FMUL_R);
      if (B(w, 48, 1))
        Bv = T("(-%s)", Bv);
      char* e = B(w, 44, 2) == 2 ? T("fmz(%s, %s)", RF(c, a), Bv) : T("(%s * %s)", RF(c, a), Bv);
      u32 sc = B(w, 41, 3); /* 0*x=0 only matters for .FMZ */
      static const char* scl[8] = { "", "*0.5", "*0.25", "*0.125", "*8.0", "*4.0", "*2.0", "" };
      if (sc)
        e = T("(%s%s)", e, scl[sc]);
      setrf(c, d, fsat(e, B(w, 50, 1)));
      break;
    }
    case O_FMUL32I:
      setrf(
          c, d,
          fsat(B(w, 53, 2) == 2 ? T("fmz(%s, %s)", RF(c, a), imm32f(w)) : T("(%s * %s)", RF(c, a), imm32f(w)),
               B(w, 55, 1)));
      break;
    case O_FFMA_R:
    case O_FFMA_RC:
    case O_FFMA_CR:
    case O_FFMA_I: {
      char *Bv, *Cv;
      if (id == O_FFMA_R) {
        Bv = RF(c, B(w, 20, 8));
        Cv = RF(c, B(w, 39, 8));
      } else if (id == O_FFMA_RC) {
        Bv = RF(c, B(w, 39, 8));
        Cv = CBF(c, cb_idx(w), cb_off(w));
      } else if (id == O_FFMA_CR) {
        Bv = CBF(c, cb_idx(w), cb_off(w));
        Cv = RF(c, B(w, 39, 8));
      } else {
        Bv = imm20f(w);
        Cv = RF(c, B(w, 39, 8));
      }
      if (B(w, 48, 1))
        Bv = T("(-%s)", Bv);
      if (B(w, 49, 1))
        Cv = T("(-%s)", Cv);
      setrf(c, d,
            fsat(B(w, 53, 2) == 2 ? T("ffmz(%s, %s, %s)", RF(c, a), Bv, Cv)
                                  : T("fma(%s, %s, %s)", RF(c, a), Bv, Cv),
                 B(w, 50, 1)));
      break;
    }
    case O_FFMA32I: {
      char* A = RF(c, a);
      if (B(w, 56, 1))
        A = T("(-%s)", A);
      char* Cv = RF(c, d);
      if (B(w, 57, 1))
        Cv = T("(-%s)", Cv);
      setrf(c, d,
            fsat(B(w, 53, 2) == 2 ? T("ffmz(%s, %s, %s)", A, imm32f(w), Cv)
                                  : T("fma(%s, %s, %s)", A, imm32f(w), Cv),
                 B(w, 55, 1)));
      break;
    }
    case O_FMNMX_R:
    case O_FMNMX_C:
    case O_FMNMX_I: {
      char* A = fneg_abs(RF(c, a), B(w, 48, 1), B(w, 46, 1));
      char* Bv = fneg_abs(opBf(c, w, id - O_FMNMX_R), B(w, 45, 1), B(w, 49, 1));
      setrf(c, d, T("(%s ? min(%s, %s) : max(%s, %s))", PN(c, B(w, 39, 3), B(w, 42, 1)), A, Bv, A, Bv));
      break;
    }
    case O_FSETP_R:
    case O_FSETP_C:
    case O_FSETP_I: {
      char* A = fneg_abs(RF(c, a), B(w, 43, 1), B(w, 7, 1));
      char* Bv = fneg_abs(opBf(c, w, id - O_FSETP_R), B(w, 6, 1), B(w, 44, 1));
      const char* t = fcmp_expr(B(w, 48, 4), A, Bv);
      const char* pc = PN(c, B(w, 39, 3), B(w, 42, 1));
      setp2(c, B(w, 3, 3), B(w, 0, 3), B(w, 45, 2), t, pc);
      break;
    }
    case O_FSET_R:
    case O_FSET_C:
    case O_FSET_I: {
      char* A = fneg_abs(RF(c, a), B(w, 43, 1), B(w, 54, 1));
      char* Bv = fneg_abs(opBf(c, w, id - O_FSET_R), B(w, 53, 1), B(w, 44, 1));
      const char* t = bop(B(w, 45, 2), fcmp_expr(B(w, 48, 4), A, Bv), PN(c, B(w, 39, 3), B(w, 42, 1)));
      setr(c, d, T("(%s ? %s : 0u)", t, B(w, 52, 1) ? "floatBitsToUint(1.0)" : "0xFFFFFFFFu"));
      break;
    }
    case O_FCMP_R:
    case O_FCMP_RC:
    case O_FCMP_CR:
    case O_FCMP_I: {
      char *Bv, *Cv;
      if (id == O_FCMP_R) {
        Bv = R(c, B(w, 20, 8));
        Cv = RF(c, B(w, 39, 8));
      } else if (id == O_FCMP_RC) {
        Bv = R(c, B(w, 39, 8));
        Cv = CBF(c, cb_idx(w), cb_off(w));
      } else if (id == O_FCMP_CR) {
        Bv = CB(c, cb_idx(w), cb_off(w));
        Cv = RF(c, B(w, 39, 8));
      } else {
        Bv = T("floatBitsToUint(%s)", imm20f(w));
        Cv = RF(c, B(w, 39, 8));
      }
      setr(c, d, T("(%s ? %s : %s)", fcmp_expr(B(w, 48, 4), Cv, "0.0"), R(c, a), Bv));
      break;
    }
    case O_MUFU: {
      char* A = fneg_abs(RF(c, a), B(w, 48, 1), B(w, 46, 1));
      const char* e;
      switch (B(w, 20, 4)) {
        case 0:
          e = T("cos(%s)", A);
          break;
        case 1:
          e = T("sin(%s)", A);
          break;
        case 2:
          e = T("exp2(%s)", A);
          break;
        case 3:
          e = T("log2(%s)", A);
          break;
        case 4:
          e = T("(1.0/%s)", A);
          break;
        case 5:
          e = T("inversesqrt(%s)", A);
          break;
        case 8:
          e = T("sqrt(%s)", A);
          break;
        default:
          e = A;
      }
      if (B(w, 20, 4) == 4 && !B(w, 48, 1) && !B(w, 46, 1) && !B(w, 50, 1) && a != 255 && c->wtag[a] == 1) {
        c->tag_r = (int)d;
        c->tag_v = 2;
      }
      setrf(c, d, fsat(e, B(w, 50, 1)));
      break;
    }
    case O_RRO_R:
    case O_RRO_C:
    case O_RRO_I:
      setrf(c, d, fneg_abs(opBf(c, w, id - O_RRO_R), B(w, 45, 1), B(w, 49, 1)));
      break;
    case O_F2F_R:
    case O_F2F_C:
    case O_F2F_I: {
      u32 ds = B(w, 8, 2), ss = B(w, 10, 2);
      char* src;
      if (ss == 1) { /* F16 */
        src = T("unpackHalf2x16(%s).%c", opB(c, w, id - O_F2F_R), B(w, 41, 1) ? 'y' : 'x');
      } else
        src = opBf(c, w, id - O_F2F_R);
      src = fneg_abs(src, B(w, 45, 1), B(w, 49, 1));
      if (ds == ss && ss == 2) {
        u32 rm = B(w, 39, 2);
        static const char* fn[4] = { "roundEven", "floor", "ceil", "trunc" };
        if (B(w, 42, 1))
          src = T("%s(%s)", fn[rm], src);
        else if (rm)
          src = T("%s(%s)", fn[rm], src);
      }
      if (ds == 1)
        setr(c, d, T("packHalf2x16(vec2(%s,0.0))", fsat(src, B(w, 50, 1))));
      else
        setrf(c, d, fsat(src, B(w, 50, 1)));
      break;
    }
    case O_F2I_R:
    case O_F2I_C:
    case O_F2I_I: {
      char* src = opBf(c, w, id - O_F2I_R);
      if (B(w, 10, 2) == 1)
        src = T("unpackHalf2x16(%s).%c", opB(c, w, id - O_F2I_R), B(w, 41, 1) ? 'y' : 'x');
      src = fneg_abs(src, B(w, 49, 1), B(w, 45, 1));
      static const char* fn[4] = { "roundEven", "floor", "ceil", "trunc" };
      src = T("%s(%s)", fn[B(w, 39, 2)], src);
      if (B(w, 12, 1))
        setr(c, d, T("uint(int(clamp(%s,-2147483648.0,2147483520.0)))", src));
      else
        setr(c, d, T("uint(clamp(%s,0.0,4294967040.0))", src));
      break;
    }
    case O_I2F_R:
    case O_I2F_C:
    case O_I2F_I: {
      char* s = opB(c, w, id - O_I2F_R);
      u32 fmt = B(w, 10, 2), sel = B(w, 41, 2);
      int sg = B(w, 13, 1);
      const char* v;
      if (fmt == 0)
        v = sg ? T("float(bitfieldExtract(int(%s),%u,8))", s, sel * 8)
               : T("float(bitfieldExtract(%s,%u,8))", s, sel * 8);
      else if (fmt == 1)
        v = sg ? T("float(bitfieldExtract(int(%s),%u,16))", s, (sel & 2) * 8)
               : T("float(bitfieldExtract(%s,%u,16))", s, (sel & 2) * 8);
      else
        v = sg ? T("float(int(%s))", s) : T("float(%s)", s);
      v = fneg_abs(v, B(w, 45, 1), B(w, 49, 1));
      if (B(w, 8, 2) == 1)
        setr(c, d, T("packHalf2x16(vec2(%s,0.0))", v));
      else
        setrf(c, d, v);
      break;
    }
    case O_I2I_R:
    case O_I2I_C:
    case O_I2I_I: {
      char* s = opB(c, w, id - O_I2I_R);
      u32 sf = B(w, 10, 2), df = B(w, 8, 2), sel = B(w, 41, 2);
      int ss = B(w, 13, 1), ds = B(w, 12, 1);
      const char* v = sf == 0   ? (ss ? T("bitfieldExtract(int(%s),%u,8)", s, sel * 8)
                                      : T("int(bitfieldExtract(%s,%u,8))", s, sel * 8))
                      : sf == 1 ? (ss ? T("bitfieldExtract(int(%s),%u,16)", s, (sel & 2) * 8)
                                      : T("int(bitfieldExtract(%s,%u,16))", s, (sel & 2) * 8))
                                : T("int(%s)", s);
      if (B(w, 49, 1))
        v = T("abs(%s)", v);
      if (B(w, 45, 1))
        v = T("(-%s)", v);
      if (B(w, 50, 1)) {
        if (df == 0)
          v = ds ? T("clamp(%s,-128,127)", v) : T("clamp(%s,0,255)", v);
        else if (df == 1)
          v = ds ? T("clamp(%s,-32768,32767)", v) : T("clamp(%s,0,65535)", v);
      } else {
        if (df == 0)
          v = ds ? T("bitfieldExtract(%s,0,8)", v) : T("(%s & 255)", v);
        else if (df == 1)
          v = ds ? T("bitfieldExtract(%s,0,16)", v) : T("(%s & 65535)", v);
      }
      setr(c, d, T("uint(%s)", v));
      break;
    }
    default:
      return 0;
  }
  return 1;
}

/* moves */
static int inst_move(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_MOV_R:
    case O_MOV_C:
    case O_MOV_I:
      if (d != 255)
        c->gtag[d] = id == O_MOV_C ? gbuf_tag(c, w) : id == O_MOV_R ? c->gtag[B(w, 20, 8)] : 0;
      setr(c, d, opB(c, w, id - O_MOV_R));
      break;
    case O_MOV32I:
      setr(c, d, imm32(w));
      break;
    case O_S2R: {
      u32 sr = B(w, 20, 8);
      const char* v = "0u";
      switch (sr) {
        case 0x00:
          v = "0u";
          break;
        case 0x12:
          v = "floatBitsToUint(1.0)";
          break;
        case 0x20:
          v = c->stage == ST_CS
                  ? "(gl_LocalInvocationID.x | (gl_LocalInvocationID.y<<16) | (gl_LocalInvocationID.z<<26))"
                  : "0u";
          break;
        case 0x21:
          v = c->stage == ST_CS ? "gl_LocalInvocationID.x" : "0u";
          break;
        case 0x22:
          v = c->stage == ST_CS ? "gl_LocalInvocationID.y" : "0u";
          break;
        case 0x23:
          v = c->stage == ST_CS ? "gl_LocalInvocationID.z" : "0u";
          break;
        case 0x25:
          v = c->stage == ST_CS ? "gl_WorkGroupID.x" : "0u";
          break;
        case 0x26:
          v = c->stage == ST_CS ? "gl_WorkGroupID.y" : "0u";
          break;
        case 0x27:
          v = c->stage == ST_CS ? "gl_WorkGroupID.z" : "0u";
          break;
        case 0x1D:
          v = c->stage == ST_FS ? "0u" : "0x00ff0000u";
          break;
        case 0x38:
          v = "1u";
          break;
        case 0x39:
          v = "0u";
          break;
        case 0x3A:
          v = "1u";
          break;
        case 0x3B:
          v = "0xFFFFFFFEu";
          break;
        case 0x3C:
          v = "0xFFFFFFFFu";
          break;
        case 0x50:
        case 0x52:
          v = "uint(0)";
          break;
        default:
          v = "0u";
      }
      setr(c, d, v);
      break;
    }
    case O_CS2R:
      setr(c, d, "0u");
      if (d != 255)
        setr(c, d + 1, "0u");
      break;
    default:
      return 0;
  }
  return 1;
}

/* integer */
static int inst_integer(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_IADD_R:
    case O_IADD_C:
    case O_IADD_I: {
      if (d != 255) {
        u8 tg = 0;
        if (id == O_IADD_C)
          tg = gbuf_tag(c, w);
        if (!tg)
          tg = c->gtag[a];
        if (!tg && id == O_IADD_R)
          tg = c->gtag[B(w, 20, 8)];
        c->gtag[d] = tg;
      }
      char* A = R(c, a);
      char* Bv = opB(c, w, id - O_IADD_R);
      if (B(w, 49, 1))
        A = T("(0u-%s)", A);
      if (B(w, 48, 1))
        Bv = T("(0u-%s)", Bv);
      const char* e = T("(%s + %s)", A, Bv);
      if (B(w, 43, 1)) {
        c->uses_cc = 1;
        e = T("(%s + (cc_c?1u:0u))", e);
      }
      if (B(w, 47, 1)) {
        c->uses_cc = 1;
        emitl(c,
              "{ uint t_ = %s; uint c1_; uint s_ = uaddCarry(%s,%s,c1_); uint c2_=0u; %s cc_c = "
              "(c1_|c2_)!=0u; cc_z = t_==0u; cc_s = int(t_)<0; t_=s_%s; %s }",
              e, A, Bv, B(w, 43, 1) ? "s_ = uaddCarry(s_, cc_c?1u:0u, c2_);" : "", "",
              d != 255 ? T("r%u = t_;", d) : "");
        c->used_reg[d] = 1;
      } else
        setr(c, d, e);
      break;
    }
    case O_IADD32I: {
      char* A = R(c, a);
      if (B(w, 56, 1))
        A = T("(0u-%s)", A);
      const char* e = T("(%s + %s)", A, imm32(w));
      if (B(w, 53, 1)) {
        c->uses_cc = 1;
        e = T("(%s + (cc_c?1u:0u))", e);
      }
      if (B(w, 52, 1)) {
        c->uses_cc = 1;
        emitl(c,
              "{ uint c1_; uint s_ = uaddCarry(%s,%s,c1_); cc_c = c1_!=0u; cc_z = s_==0u; cc_s=int(s_)<0; }",
              A, imm32(w));
      }
      setr(c, d, e);
      break;
    }
    case O_IADD3_R:
    case O_IADD3_C:
    case O_IADD3_I: {
      char* A = R(c, a);
      char* Bv = id == O_IADD3_R   ? R(c, B(w, 20, 8))
                 : id == O_IADD3_C ? CB(c, cb_idx(w), cb_off(w))
                                   : imm20i(w);
      char* Cv = R(c, B(w, 39, 8));
      if (id == O_IADD3_R) {
        static const char* hs[4] = { "%s", "(%s & 0xFFFFu)", "(%s >> 16)", "%s" };
        A = T(hs[B(w, 35, 2)], A);
        Bv = T(hs[B(w, 33, 2)], Bv);
        Cv = T(hs[B(w, 31, 2)], Cv);
      }
      if (B(w, 51, 1))
        A = T("(0u-%s)", A);
      if (B(w, 50, 1))
        Bv = T("(0u-%s)", Bv);
      if (B(w, 49, 1))
        Cv = T("(0u-%s)", Cv);
      const char* ab = T("(%s + %s)", A, Bv);
      if (id == O_IADD3_R) {
        u32 sh = B(w, 37, 2);
        if (sh == 1)
          ab = T("(%s >> 16)", ab);
        else if (sh == 2)
          ab = T("(%s << 16)", ab);
      }
      setr(c, d, T("(%s + %s)", ab, Cv));
      break;
    }
    case O_ISCADD_R:
    case O_ISCADD_C:
    case O_ISCADD_I: {
      /* base + (index << n): the base is the buffer address, the shifted operand the index */
      if (d != 255) {
        u8 tg = id == O_ISCADD_C ? gbuf_tag(c, w) : id == O_ISCADD_R ? c->gtag[B(w, 20, 8)] : 0;
        c->gtag[d] = tg;
      }
      char* A = R(c, a);
      char* Bv = opB(c, w, id - O_ISCADD_R);
      if (B(w, 49, 1))
        A = T("(0u-%s)", A);
      if (B(w, 48, 1))
        Bv = T("(0u-%s)", Bv);
      const char* sh = T("(%s << %uu)", A, B(w, 39, 5));
      /* .CC: the low half of a 64 bit address, the IADD.X after it takes the carry */
      if (B(w, 47, 1)) {
        c->uses_cc = 1;
        emitl(
            c,
            "{ uint c1_; uint s_ = uaddCarry(%s,%s,c1_); cc_c = c1_!=0u; cc_z = s_==0u; cc_s = int(s_)<0; }",
            sh, Bv);
      }
      setr(c, d, T("(%s + %s)", sh, Bv));
      break;
    }
    case O_ISCADD32I:
      setr(c, d, T("((%s << %uu) + %s)", R(c, a), B(w, 53, 5), imm32(w)));
      break;
    case O_IMNMX_R:
    case O_IMNMX_C:
    case O_IMNMX_I: {
      char* A = R(c, a);
      char* Bv = opB(c, w, id - O_IMNMX_R);
      const char* pr = PN(c, B(w, 39, 3), B(w, 42, 1));
      if (B(w, 48, 1))
        setr(c, d, T("uint(%s ? min(int(%s),int(%s)) : max(int(%s),int(%s)))", pr, A, Bv, A, Bv));
      else
        setr(c, d, T("(%s ? min(%s,%s) : max(%s,%s))", pr, A, Bv, A, Bv));
      break;
    }
    case O_ISETP_R:
    case O_ISETP_C:
    case O_ISETP_I: {
      const char* t = icmp_expr(B(w, 49, 3), R(c, a), opB(c, w, id - O_ISETP_R), B(w, 48, 1));
      const char* pc = PN(c, B(w, 39, 3), B(w, 42, 1));
      setp2(c, B(w, 3, 3), B(w, 0, 3), B(w, 45, 2), t, pc);
      break;
    }
    case O_ISET_R:
    case O_ISET_C:
    case O_ISET_I: {
      const char* t = bop(B(w, 45, 2), icmp_expr(B(w, 49, 3), R(c, a), opB(c, w, id - O_ISET_R), B(w, 48, 1)),
                          PN(c, B(w, 39, 3), B(w, 42, 1)));
      setr(c, d, T("(%s ? %s : 0u)", t, B(w, 44, 1) ? "floatBitsToUint(1.0)" : "0xFFFFFFFFu"));
      break;
    }
    case O_ICMP_R:
    case O_ICMP_RC:
    case O_ICMP_CR:
    case O_ICMP_I: {
      char *Bv, *Cv;
      if (id == O_ICMP_R) {
        Bv = R(c, B(w, 20, 8));
        Cv = R(c, B(w, 39, 8));
      } else if (id == O_ICMP_RC) {
        Bv = R(c, B(w, 39, 8));
        Cv = CB(c, cb_idx(w), cb_off(w));
      } else if (id == O_ICMP_CR) {
        Bv = CB(c, cb_idx(w), cb_off(w));
        Cv = R(c, B(w, 39, 8));
      } else {
        Bv = imm20i(w);
        Cv = R(c, B(w, 39, 8));
      }
      setr(c, d, T("(%s ? %s : %s)", icmp_expr(B(w, 49, 3), Cv, "0u", B(w, 48, 1)), R(c, a), Bv));
      break;
    }
    case O_LOP_R:
    case O_LOP_C:
    case O_LOP_I:
    case O_LOP32I: {
      char* A = R(c, a);
      char* Bv = id == O_LOP32I ? imm32(w) : opB(c, w, id - O_LOP_R);
      u32 opn = id == O_LOP32I ? B(w, 53, 2) : B(w, 41, 2);
      int ia = id == O_LOP32I ? B(w, 55, 1) : B(w, 39, 1);
      int ib = id == O_LOP32I ? B(w, 56, 1) : B(w, 40, 1);
      if (ia)
        A = T("(~%s)", A);
      if (ib)
        Bv = T("(~%s)", Bv);
      const char* e = opn == 0   ? T("(%s & %s)", A, Bv)
                      : opn == 1 ? T("(%s | %s)", A, Bv)
                      : opn == 2 ? T("(%s ^ %s)", A, Bv)
                                 : Bv;
      if (id != O_LOP32I && B(w, 48, 3) != 7) {
        u32 po = B(w, 44, 2);
        emitl(c, "{ uint t_ = %s;", e);
        c->indent++;
        setr(c, d, "t_");
        setp(c, B(w, 48, 3), po == 0 ? "false" : po == 1 ? "true" : po == 2 ? "(t_ == 0u)" : "(t_ != 0u)");
        c->indent--;
        emitl(c, "}");
      } else
        setr(c, d, e);
      if ((id == O_LOP32I ? B(w, 52, 1) : B(w, 47, 1))) {
        c->uses_cc = 1;
        emitl(c, "cc_z = (%s) == 0u; cc_s = int(%s) < 0;", R(c, d), R(c, d));
      }
      break;
    }
    case O_LOP3_R:
    case O_LOP3_C:
    case O_LOP3_I: {
      u32 lut = id == O_LOP3_R ? B(w, 28, 8) : B(w, 48, 8);
      char* A = R(c, a);
      char* Bv = id == O_LOP3_R   ? R(c, B(w, 20, 8))
                 : id == O_LOP3_C ? CB(c, cb_idx(w), cb_off(w))
                                  : imm20i(w);
      char* Cv = R(c, B(w, 39, 8));
      Sb e = { 0 };
      sb_put(&e, "(0u");
      for (int i = 0; i < 8; i++)
        if (lut & (1u << i))
          sb_f(&e, " | (%s%s & %s%s & %s%s)", (i & 4) ? "" : "~", A, (i & 2) ? "" : "~", Bv,
               (i & 1) ? "" : "~", Cv);
      sb_put(&e, ")");
      if (id == O_LOP3_R && B(w, 48, 3) != 7) {
        u32 po = B(w, 36, 2);
        emitl(c, "{ uint t_ = %s;", e.p);
        c->indent++;
        setr(c, d, "t_");
        setp(c, B(w, 48, 3), po == 0 ? "false" : po == 1 ? "true" : po == 2 ? "(t_ == 0u)" : "(t_ != 0u)");
        c->indent--;
        emitl(c, "}");
      } else
        setr(c, d, e.p);
      free(e.p);
      break;
    }
    case O_SHL_R:
    case O_SHL_C:
    case O_SHL_I: {
      char* Bv = opB(c, w, id - O_SHL_R);
      if (B(w, 39, 1))
        setr(c, d, T("(%s << (%s & 31u))", R(c, a), Bv));
      else
        setr(c, d, T("((%s) >= 32u ? 0u : (%s << (%s)))", Bv, R(c, a), Bv));
      break;
    }
    case O_SHR_R:
    case O_SHR_C:
    case O_SHR_I: {
      char* Bv = opB(c, w, id - O_SHR_R);
      char* A = R(c, a);
      if (B(w, 40, 1))
        A = T("bitfieldReverse(%s)", A);
      const char* sh = B(w, 39, 1) ? T("(%s & 31u)", Bv) : T("min(%s,31u)", Bv);
      if (B(w, 48, 1))
        setr(c, d, T("uint(int(%s) >> int(%s))", A, sh));
      else
        setr(c, d, B(w, 39, 1) ? T("(%s >> %s)", A, sh) : T("((%s) >= 32u ? 0u : (%s >> (%s)))", Bv, A, Bv));
      break;
    }
    case O_SHF_LR:
    case O_SHF_LI:
    case O_SHF_RR:
    case O_SHF_RI: {
      char* lo = R(c, a);
      char* sh = (id == O_SHF_LR || id == O_SHF_RR) ? R(c, B(w, 20, 8)) : T("%uu", B(w, 20, 6));
      char* hi = R(c, B(w, 39, 8));
      int left = id == O_SHF_LR || id == O_SHF_LI;
      const char* s = T("(%s & 63u)", sh);
      if (left)
        setr(c, d,
             T("(%s >= 32u ? (%s << (%s-32u)) : (%s == 0u ? %s : ((%s << %s) | (%s >> (32u-%s)))))", s, lo, s,
               s, hi, hi, s, lo, s));
      else
        setr(c, d,
             T("(%s >= 32u ? (%s >> (%s-32u)) : (%s == 0u ? %s : ((%s >> %s) | (%s << (32u-%s)))))", s, hi, s,
               s, lo, lo, s, hi, s));
      break;
    }
    case O_BFE_R:
    case O_BFE_C:
    case O_BFE_I: {
      char* Bv = opB(c, w, id - O_BFE_R);
      char* A = R(c, a);
      if (B(w, 40, 1))
        A = T("bitfieldReverse(%s)", A);
      const char *off = T("int(%s & 255u)", Bv), *cnt = T("int((%s >> 8) & 255u)", Bv);
      if (B(w, 48, 1))
        setr(c, d,
             T("uint((%s)==0 ? 0 : bitfieldExtract(int(%s), min(%s,31), min(%s,32-min(%s,31))))", cnt, A, off,
               cnt, off));
      else
        setr(c, d,
             T("((%s)==0 ? 0u : bitfieldExtract(%s, min(%s,31), min(%s,32-min(%s,31))))", cnt, A, off, cnt,
               off));
      break;
    }
    case O_BFI_R:
    case O_BFI_RC:
    case O_BFI_CR:
    case O_BFI_I: {
      char *Bv, *Cv;
      if (id == O_BFI_R) {
        Bv = R(c, B(w, 20, 8));
        Cv = R(c, B(w, 39, 8));
      } else if (id == O_BFI_RC) {
        Bv = R(c, B(w, 39, 8));
        Cv = CB(c, cb_idx(w), cb_off(w));
      } else if (id == O_BFI_CR) {
        Bv = CB(c, cb_idx(w), cb_off(w));
        Cv = R(c, B(w, 39, 8));
      } else {
        Bv = imm20i(w);
        Cv = R(c, B(w, 39, 8));
      }
      const char *off = T("int(%s & 255u)", Bv), *cnt = T("int((%s >> 8) & 255u)", Bv);
      setr(c, d, T("bitfieldInsert(%s, %s, min(%s,31), min(%s,32-min(%s,31)))", Cv, R(c, a), off, cnt, off));
      break;
    }
    case O_SEL_R:
    case O_SEL_C:
    case O_SEL_I:
      setr(c, d, T("(%s ? %s : %s)", PN(c, B(w, 39, 3), B(w, 42, 1)), R(c, a), opB(c, w, id - O_SEL_R)));
      break;
    case O_POPC_R:
    case O_POPC_C:
    case O_POPC_I: {
      char* Bv = opB(c, w, id - O_POPC_R);
      if (B(w, 40, 1))
        Bv = T("(~%s)", Bv);
      setr(c, d, T("uint(bitCount(%s))", Bv));
      break;
    }
    case O_FLO_R:
    case O_FLO_C:
    case O_FLO_I: {
      char* Bv = opB(c, w, id - O_FLO_R);
      if (B(w, 40, 1))
        Bv = T("(~%s)", Bv);
      const char* m = B(w, 48, 1) ? T("findMSB(int(%s))", Bv) : T("findMSB(%s)", Bv);
      if (B(w, 41, 1))
        setr(c, d, T("(%s < 0 ? 0xFFFFFFFFu : uint(31 - %s))", m, m));
      else
        setr(c, d, T("uint(%s)", m));
      break;
    }
    case O_PRMT_R:
    case O_PRMT_RC:
    case O_PRMT_CR:
    case O_PRMT_I: {
      char *Bv, *Cv;
      if (id == O_PRMT_R) {
        Bv = R(c, B(w, 20, 8));
        Cv = R(c, B(w, 39, 8));
      } else if (id == O_PRMT_RC) {
        Bv = R(c, B(w, 39, 8));
        Cv = CB(c, cb_idx(w), cb_off(w));
      } else if (id == O_PRMT_CR) {
        Bv = CB(c, cb_idx(w), cb_off(w));
        Cv = R(c, B(w, 39, 8));
      } else {
        Bv = imm20i(w);
        Cv = R(c, B(w, 39, 8));
      }
      emitl(c, "{ uint s_ = %s; uint a_ = %s, c_ = %s; uint o_ = 0u;", Bv, R(c, a), Cv);
      c->indent++;
      emitl(c, "for(int i=0;i<4;i++){ uint sel=(s_>>(i*4))&15u; uint src=(sel&4u)!=0u? c_ : a_; uint "
               "by=(src>>((sel&3u)*8u))&255u; if((sel&8u)!=0u) by=(by&128u)!=0u?255u:0u; o_ |= by<<(i*8); }");
      setr(c, d, "o_");
      c->indent--;
      emitl(c, "}");
      break;
    }
    case O_XMAD_R:
    case O_XMAD_RC:
    case O_XMAD_CR:
    case O_XMAD_I: {
      char *Bv, *Cv;
      u32 mode, hb;
      int psl = 0, mrg = 0;
      if (id == O_XMAD_R) {
        Bv = R(c, B(w, 20, 8));
        Cv = R(c, B(w, 39, 8));
        mode = B(w, 50, 3);
        hb = B(w, 35, 1);
        psl = B(w, 36, 1);
        mrg = B(w, 37, 1);
      } else if (id == O_XMAD_RC) {
        Bv = R(c, B(w, 39, 8));
        Cv = CB(c, cb_idx(w), cb_off(w));
        mode = B(w, 50, 2);
        hb = B(w, 52, 1);
      } else if (id == O_XMAD_CR) {
        Bv = CB(c, cb_idx(w), cb_off(w));
        Cv = R(c, B(w, 39, 8));
        mode = B(w, 50, 2);
        hb = B(w, 52, 1);
        psl = B(w, 55, 1);
        mrg = B(w, 56, 1);
      } /* .PSL/.MRG live at 55/56 in this form */
      else {
        Bv = T("%uu", B(w, 20, 16));
        Cv = R(c, B(w, 39, 8));
        mode = B(w, 50, 3);
        hb = 0;
        psl = B(w, 36, 1);
        mrg = B(w, 37, 1);
      }
      int sa = B(w, 48, 1), sb = B(w, 49, 1), ha = B(w, 53, 1);
      const char* A = sa ? T("uint(bitfieldExtract(int(%s),%d,16))", R(c, a), ha ? 16 : 0)
                         : T("bitfieldExtract(%s,%d,16)", R(c, a), ha ? 16 : 0);
      const char* Bb = sb ? T("uint(bitfieldExtract(int(%s),%d,16))", Bv, hb ? 16 : 0)
                          : T("bitfieldExtract(%s,%d,16)", Bv, hb ? 16 : 0);
      const char* C = mode == 1   ? T("(%s & 0xFFFFu)", Cv)
                      : mode == 2 ? T("(%s >> 16)", Cv)
                      : mode == 4 ? T("((%s << 16) + %s)", Bv, Cv)
                                  : Cv;
      const char* prod = T("(%s * %s)", A, Bb);
      if (psl)
        prod = T("(%s << 16)", prod);
      const char* e = T("(%s + %s)", prod, C);
      if (mrg)
        e = T("((%s & 0xFFFFu) | (%s << 16))", e, Bv);
      if (B(w, 47, 1)) {
        c->uses_cc = 1;
        emitl(c,
              "{ uint t_=%s; cc_z = t_==0u; cc_s = int(t_)<0; uint k_; uaddCarry(%s,%s,k_); cc_c = k_!=0u; }",
              e, prod, C);
      }
      setr(c, d, e);
      break;
    }
    case O_IMUL_R:
    case O_IMUL_C:
    case O_IMUL_I:
    case O_IMUL32I: {
      char* Bv = id == O_IMUL32I ? imm32(w) : opB(c, w, id - O_IMUL_R);
      int hi = id == O_IMUL32I ? B(w, 53, 1) : B(w, 39, 1);
      int sgn = id == O_IMUL32I ? B(w, 54, 1) : B(w, 40, 1);
      if (hi) {
        if (sgn)
          emitl(c, "{ int h_, l_; imulExtended(int(%s),int(%s),h_,l_); %s }", R(c, a), Bv,
                d != 255 ? T("r%u = uint(h_);", d) : "");
        else
          emitl(c, "{ uint h_, l_; umulExtended(%s,%s,h_,l_); %s }", R(c, a), Bv,
                d != 255 ? T("r%u = h_;", d) : "");
        if (d != 255)
          c->used_reg[d] = 1;
      } else
        setr(c, d, T("(%s * %s)", R(c, a), Bv));
      break;
    }
    case O_IMAD_R:
    case O_IMAD_RC:
    case O_IMAD_CR:
    case O_IMAD_I:
    case O_IMAD32I: {
      char *Bv, *Cv;
      if (id == O_IMAD_R) {
        Bv = R(c, B(w, 20, 8));
        Cv = R(c, B(w, 39, 8));
      } else if (id == O_IMAD_RC) {
        Bv = R(c, B(w, 39, 8));
        Cv = CB(c, cb_idx(w), cb_off(w));
      } else if (id == O_IMAD_CR) {
        Bv = CB(c, cb_idx(w), cb_off(w));
        Cv = R(c, B(w, 39, 8));
      } else if (id == O_IMAD_I) {
        Bv = imm20i(w);
        Cv = R(c, B(w, 39, 8));
      } else {
        Bv = imm32(w);
        Cv = R(c, d);
      }
      /* IMAD.HI (bit 54, A signed at 48, B signed at 53): hi32(a*b) + c. this is how div by constant gets
       * compiled */
      if (id != O_IMAD32I && B(w, 54, 1)) {
        const char* cv = Cv;
        if (d != 255) {
          if (B(w, 48, 1) || B(w, 53, 1))
            emitl(c, "{ int h_, l_; imulExtended(int(%s),int(%s),h_,l_); r%u = uint(h_) + %s; }", R(c, a), Bv,
                  d, cv);
          else
            emitl(c, "{ uint h_, l_; umulExtended(%s,%s,h_,l_); r%u = h_ + %s; }", R(c, a), Bv, d, cv);
          c->used_reg[d] = 1;
        }
        break;
      }
      setr(c, d, T("(%s * %s + %s)", R(c, a), Bv, Cv));
      break;
    }
    case O_LEA_LR:
    case O_LEA_LC:
    case O_LEA_LI:
    case O_LEA_HR:
    case O_LEA_HC: {
      char* Bv = id == O_LEA_LR || id == O_LEA_HR ? R(c, B(w, 20, 8))
                 : id == O_LEA_LI                 ? imm20i(w)
                                                  : CB(c, cb_idx(w), cb_off(w));
      u32 sh = (id == O_LEA_LR || id == O_LEA_LI || id == O_LEA_LC) ? B(w, 39, 5) : B(w, 28, 5);
      char* A = R(c, a);
      if (B(w, 45, 1))
        A = T("(0u-%s)", A);
      if (id == O_LEA_HR || id == O_LEA_HC) {
        char* hi = R(c, B(w, 39, 8));
        setr(c, d, T("((%s >> (32u-%uu)) | (%s << %uu)) + %s", A, sh ? sh : 32, hi, sh, Bv));
      } else
        setr(c, d, T("((%s << %uu) + %s)", A, sh, Bv));
      if (B(w, 48, 3) != 7 && (id == O_LEA_LR || id == O_LEA_LI || id == O_LEA_LC))
        setp(c, B(w, 48, 3), "false");
      break;
    }
    default:
      return 0;
  }
  return 1;
}

/* predicates */
static int inst_predicate(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_PSETP: {
      const char* ab = bop(B(w, 24, 2), PN(c, B(w, 12, 3), B(w, 15, 1)), PN(c, B(w, 29, 3), B(w, 32, 1)));
      const char* cc = PN(c, B(w, 39, 3), B(w, 42, 1));
      setp2(c, B(w, 3, 3), B(w, 0, 3), B(w, 45, 2), ab, cc);
      break;
    }
    case O_PSET: {
      const char* ab = bop(B(w, 24, 2), PN(c, B(w, 12, 3), B(w, 15, 1)), PN(c, B(w, 29, 3), B(w, 32, 1)));
      const char* t = bop(B(w, 45, 2), ab, PN(c, B(w, 39, 3), B(w, 42, 1)));
      setr(c, d, T("(%s ? %s : 0u)", t, B(w, 44, 1) ? "floatBitsToUint(1.0)" : "0xFFFFFFFFu"));
      break;
    }
    case O_P2R_R:
    case O_P2R_C:
    case O_P2R_I: {
      char* M = opB(c, w, id - O_P2R_R);
      u32 sh = B(w, 41, 2) * 8;
      Sb e = { 0 };
      sb_put(&e, "(0u");
      for (int i = 0; i < 7; i++)
        sb_f(&e, " | (%s ? %du : 0u)", P(c, i), 1 << i);
      sb_put(&e, ")");
      setr(c, d, T("((%s & ~(%s << %uu)) | ((%s & %s) << %uu))", R(c, a), M, sh, e.p, M, sh));
      free(e.p);
      break;
    }
    case O_R2P_R:
    case O_R2P_C:
    case O_R2P_I: {
      char* M = opB(c, w, id - O_R2P_R);
      u32 sh = B(w, 41, 2) * 8;
      emitl(c, "{ uint v_ = %s >> %uu; uint m_ = %s;", R(c, a), sh, M);
      c->indent++;
      for (int i = 0; i < 7; i++)
        emitl(c, "if((m_ & %du) != 0u) %s = (v_ & %du) != 0u;", 1 << i, P(c, i), 1 << i);
      c->indent--;
      emitl(c, "}");
      break;
    }
    case O_CSETP: { /* condition on CC */
      c->uses_cc = 1;
      u32 ft = B(w, 8, 5);
      const char* t = ft == 15              ? "true"
                      : ft == 2 || ft == 10 ? "cc_z"
                      : ft == 5 || ft == 13 ? "!cc_z"
                      : ft == 1             ? "cc_s"
                      : ft == 6             ? "!cc_s"
                                            : "true";
      const char* pc = PN(c, B(w, 39, 3), B(w, 42, 1));
      setp(c, B(w, 3, 3), bop(B(w, 45, 2), t, pc));
      setp(c, B(w, 0, 3), bop(B(w, 45, 2), T("(!%s)", t), pc));
      break;
    }
    default:
      return 0;
  }
  return 1;
}

/* attribs + memory */
static int inst_memory(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_IPA: {
      u32 addr = B(w, 30, 8) * 4;
      const char* v = attr_read(c, addr, 0);
      if (B(w, 38, 1))
        v = "0u";
      /* on hw perspective generics come out already multiplied by w (1/gl_FragCoord.w). PASS keeps that,
       MULTIPLY multiplies by the given reg */
      else if (c->stage == ST_FS && addr >= 0x80 && addr < 0x280) {
        u32 gi = (addr - 0x80) >> 4, cp = (addr >> 2) & 3;
        u32 im = (c->si->sph[6 + gi / 4] >> ((gi % 4) * 8 + cp * 2)) & 3;
        u32 mode = B(w, 54, 2);
        /* IPA.MULTIPLY by RCP(IPA pos.w) cancels out, just read the varying */
        if (im == 2 && mode == 1 && c->wtag[B(w, 20, 8)] == 2 && B(w, 20, 8) != 255) {
        } else {
          if (im == 2)
            v = T("floatBitsToUint(uintBitsToFloat(%s)*(1.0/gl_FragCoord.w))", v);
          if (mode == 1)
            v = T("floatBitsToUint(uintBitsToFloat(%s)*uintBitsToFloat(%s))", v, R(c, B(w, 20, 8)));
        }
      } else if (c->stage == ST_FS && addr == 0x7C && B(w, 54, 2) == 0 && !B(w, 51, 1)) {
        c->tag_r = (int)d;
        c->tag_v = 1;
      }
      if (B(w, 51, 1))
        v = T("floatBitsToUint(clamp(uintBitsToFloat(%s),0.0,1.0))", v);
      setr(c, d, v);
      break;
    }
    case O_ALD: {
      u32 addr = B(w, 20, 10), n = B(w, 47, 2) + 1;
      int is_out = B(w, 32, 1);
      if (c->stage == ST_GS && !is_out && B(w, 8, 8) != 255) {
        const char* ix = T("int(min(%s,%uu))", R(c, B(w, 8, 8)),
                           c->si->gs_input_vertices ? c->si->gs_input_vertices - 1 : 0);
        for (u32 k = 0; k < n; k++)
          setr(c, d + k, attr_read_idx(c, addr + k * 4, 0, ix));
        break;
      }
      if (B(w, 8, 8) != 255) { /* indexed attribs: only generic-by-register */
        for (u32 k = 0; k < n; k++)
          setr(c, d + k, "0u");
        unsupported(c, "indirect ALD", w);
        break;
      }
      for (u32 k = 0; k < n; k++)
        setr(c, d + k, attr_read(c, addr + k * 4, is_out));
      break;
    }
    case O_AST: {
      u32 addr = B(w, 20, 10), n = B(w, 47, 2) + 1;
      u32 ra = B(w, 8, 8);
      if (ra != 255) { /* runtime-indexed output */
        emitl(c, "{ uint aa_ = %s + %uu;", R(c, ra), addr);
        c->indent++;
        for (u32 k = 0; k < n; k++) {
          const char* v = R(c, d + k);
          emitl(c, "switch(aa_ + %uu){", k * 4);
          c->indent++;
          for (u32 q = 0; q < 4; q++)
            emitl(c, "case %uu: gl_Position.%c = uintBitsToFloat(%s); break;", 0x70 + q * 4, "xyzw"[q], v);
          for (u32 i = 0; i < 16; i++) {
            c->out_used[i] = 1;
            for (u32 q = 0; q < 4; q++)
              emitl(c, "case %uu: out_attr%u.%c = uintBitsToFloat(%s); break;", 0x80 + i * 16 + q * 4, i,
                    "xyzw"[q], v);
          }
          emitl(c, "default: break;");
          c->indent--;
          emitl(c, "}");
        }
        c->indent--;
        emitl(c, "}");
        break;
      }
      for (u32 k = 0; k < n; k++)
        attr_write(c, addr + k * 4, R(c, d + k));
      break;
    }
    case O_LDC: {
      u32 idx = B(w, 36, 5);
      i32 off = (i32)(B(w, 20, 16) << 16) >> 16;
      u32 sz = B(w, 48, 3);
      u32 ar = a;
      c->si->cbuf_mask |= 1u << idx;
      if (idx < 18)
        c->si->cbuf_max[idx] = 65536;
      const char* addr = ar == 255 ? T("%uu", (u32)off) : T("(%s + %uu)", R(c, ar), (u32)off);
      if (ar != 255)
        c->si->cbuf_indirect_mask |= 1u << idx;
      /* compute the address first, dst can be the same reg as the address */
      emitl(c, "{ uint ca_ = %s;", addr);
      c->indent++;
      addr = "ca_";
      const char* word = T("floatBitsToUint(cb%u.d[(%s)>>4][((%s)>>2)&3u])", idx, addr, addr);
      /* a storage buffer descriptor loaded with LDC at a fixed address: same as reading it as an operand */
      if (d != 255 && idx == 0 && ar == 255 && (sz == 4 || sz == 5))
        c->gtag[d] = gbuf_tag_off(c, (u32)off);
      if (sz == 4)
        setr(c, d, word);
      else if (sz == 5) {
        setr(c, d, word);
        setr(c, d + 1, T("floatBitsToUint(cb%u.d[((%s)+4u)>>4][(((%s)+4u)>>2)&3u])", idx, addr, addr));
      } else if (sz == 0)
        setr(c, d, T("bitfieldExtract(%s, int(((%s)&3u)*8u), 8)", word, addr));
      else if (sz == 1)
        setr(c, d, T("uint(bitfieldExtract(int(%s), int(((%s)&3u)*8u), 8))", word, addr));
      else if (sz == 2)
        setr(c, d, T("bitfieldExtract(%s, int(((%s)&2u)*8u), 16)", word, addr));
      else if (sz == 3)
        setr(c, d, T("uint(bitfieldExtract(int(%s), int(((%s)&2u)*8u), 16))", word, addr));
      else
        setr(c, d, word);
      c->indent--;
      emitl(c, "}");
      break;
    }
    case O_LDS:
    case O_STS:
    case O_LDL:
    case O_STL: {
      int shared = id == O_LDS || id == O_STS;
      int load = id == O_LDS || id == O_LDL;
      i32 off = (i32)(B(w, 20, 24) << 8) >> 8;
      u32 sz = B(w, 48, 3);
      const char* mem = shared ? "smem" : "lmem";
      if (shared)
        c->uses_shared = 1;
      else
        c->uses_local = 1;
      const char* addr = a == 255 ? T("%uu", (u32)off) : T("(%s + %uu)", R(c, a), (u32)off);
      u32 n = sz == 5 ? 2 : sz == 6 ? 4 : 1;
      emitl(c, "{ uint la_ = %s;", addr);
      c->indent++;
      addr = "la_";
      for (u32 k = 0; k < n; k++) {
        const char* ix = T("(((%s)>>2)+%uu) & %su", addr, k, shared ? "0xFFFF" : "0x3FF");
        if (load) {
          if (sz < 4)
            setr(c, d + k,
                 T("bitfieldExtract(%s[%s], int(((%s)&3u)*8u), %d)", mem, ix, addr, sz < 2 ? 8 : 16));
          else
            setr(c, d + k, T("%s[%s]", mem, ix));
        } else
          emitl(c, "%s[%s] = %s;", mem, ix, R(c, d + k));
      }
      c->indent--;
      emitl(c, "}");
      break;
    }
    case O_LDG:
      if (c->gtag[a]) {
        /* ssbo load, addr = c0[off] + offset */
        int gi = c->gtag[a] - 1;
        u32 goff = c->si->gbuf_cbuf_off[gi];
        i32 imm = (i32)(B(w, 20, 24) << 8) >> 8;
        u32 sz = B(w, 48, 3);
        c->si->uses_global = 1;
        emitl(c, "{ uint o_ = %s + %uu - %s;", R(c, a), (u32)imm, CB(c, 0, goff));
        c->indent++;
        if (sz <= 3) {
          const char* v = T("((g%d.d[o_>>2u] >> ((o_&3u)*8u)) & %s)", gi, sz <= 1 ? "0xFFu" : "0xFFFFu");
          if (sz == 1)
            v = T("uint(int(%s<<24u)>>24)", v);
          else if (sz == 3)
            v = T("uint(int(%s<<16u)>>16)", v);
          setr(c, d, v);
        } else {
          u32 n = sz == 5 ? 2 : sz >= 6 ? 4 : 1;
          for (u32 k = 0; k < n; k++)
            setr(c, d + k, T("g%d.d[(o_>>2u)+%uu]", gi, k));
        }
        c->indent--;
        emitl(c, "}");
        break;
      }
      /* unknown base -> unsupported */
    case O_STG:
      if (id == O_STG && c->gtag[a]) {
        /* ssbo store: 32/64/128 direct, 8/16 with atomics so the neighbours survive */
        int gi = c->gtag[a] - 1;
        u32 goff = c->si->gbuf_cbuf_off[gi];
        i32 imm = (i32)(B(w, 20, 24) << 8) >> 8;
        u32 sz = B(w, 48, 3);
        c->si->uses_global = 1;
        c->si->gbuf_wmask |= 1u << gi;
        emitl(c, "{ uint o_ = %s + %uu - %s;", R(c, a), (u32)imm, CB(c, 0, goff));
        c->indent++;
        if (sz <= 3) {
          const char* m = sz <= 1 ? "0xFFu" : "0xFFFFu";
          emitl(c,
                "uint s_=(o_&3u)*8u; atomicAnd(g%d.d[o_>>2u], ~(%s<<s_)); atomicOr(g%d.d[o_>>2u], (%s & "
                "%s)<<s_);",
                gi, m, gi, R(c, d), m);
          emitl(c, "swr_wmark(%du, o_>>2u);", gi);
        } else {
          u32 n = sz == 5 ? 2 : sz >= 6 ? 4 : 1;
          for (u32 k = 0; k < n; k++) {
            emitl(c, "g%d.d[(o_>>2u)+%uu] = %s;", gi, k, R(c, d + k));
            emitl(c, "swr_wmark(%du, (o_>>2u)+%uu);", gi, k);
          }
        }
        c->indent--;
        emitl(c, "}");
        break;
      }
      c->si->uses_global = 1;
      unsupported(c, id == O_LDG ? "LDG" : "STG", w);
      if (id == O_LDG) {
        u32 sz = B(w, 48, 3), n = sz == 5 ? 2 : sz >= 6 ? 4 : 1;
        for (u32 k = 0; k < n; k++)
          setr(c, d + k, "0u");
      }
      break;
    default:
      return 0;
  }
  return 1;
}

/* global atomics: ATOM (returns the old value) and RED (no result) on an ssbo */
static int inst_global_atomic(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_ATOM:
    case O_RED: {
      u32 ar = a, vreg = id == O_RED ? d : B(w, 20, 8);
      u32 sz = id == O_RED ? B(w, 20, 3) : B(w, 49, 3), aop = id == O_RED ? B(w, 23, 3) : B(w, 52, 4);
      i32 imm = (i32)(B(w, 28, 20) << 12) >> 12;
      if (!c->gtag[ar] || (sz != 0 && sz != 1 && sz != 3) || aop > 8) {
        c->si->uses_global = 1;
        unsupported(c, op->name, w);
        if (id == O_ATOM)
          setr(c, d, "0u");
        break;
      }
      int gi = c->gtag[ar] - 1;
      u32 goff = c->si->gbuf_cbuf_off[gi];
      c->si->uses_global = 1;
      c->si->gbuf_wmask |= 1u << gi;
      const char* v = R(c, vreg);
      emitl(c, "{ uint o_ = %s + %uu - %s; uint old_;", R(c, ar), (u32)imm, CB(c, 0, goff));
      c->indent++;
      const char* m = T("g%d.d[o_>>2u]", gi);
      if (sz == 3) { /* f32: only ADD in practice, done with a compare and swap loop */
        emitl(
            c,
            "old_ = %s; for(int i_=0;i_<64;i_++){ uint n_ = floatBitsToUint(uintBitsToFloat(old_) + "
            "uintBitsToFloat(%s)); uint r_ = atomicCompSwap(%s, old_, n_); if(r_==old_) break; old_ = r_; }",
            m, v, m);
      } else if (sz == 1 && (aop == 1 || aop == 2)) { /* signed min/max on a uint buffer */
        emitl(c,
              "old_ = %s; for(int i_=0;i_<64;i_++){ uint n_ = uint(%s(int(old_), int(%s))); uint r_ = "
              "atomicCompSwap(%s, old_, n_); if(r_==old_) break; old_ = r_; }",
              m, aop == 1 ? "min" : "max", v, m);
      } else {
        static const char* fn[9] = { "atomicAdd", "atomicMin", "atomicMax",     "", "", "atomicAnd",
                                     "atomicOr",  "atomicXor", "atomicExchange" };
        if (aop == 3)
          emitl(c,
                "old_ = %s; for(int i_=0;i_<64;i_++){ uint n_ = old_>=%s? 0u : old_+1u; uint r_ = "
                "atomicCompSwap(%s, old_, n_); if(r_==old_) break; old_ = r_; }",
                m, v, m); /* INC: wraps at the operand */
        else if (aop == 4)
          emitl(c,
                "old_ = %s; for(int i_=0;i_<64;i_++){ uint n_ = (old_==0u || old_>%s)? %s : old_-1u; uint r_ "
                "= atomicCompSwap(%s, old_, n_); if(r_==old_) break; old_ = r_; }",
                m, v, v, m); /* DEC */
        else
          emitl(c, "old_ = %s(%s, %s);", fn[aop], m, v);
      }
      emitl(c, "swr_wmark(%du, o_>>2u);", gi);
      if (id == O_ATOM)
        setr(c, d, "old_");
      c->indent--;
      emitl(c, "}");
      break;
    }
    default:
      return 0;
  }
  return 1;
}

/* shared memory atomics. ATOMS: d 0, addr 8, value 20, size 28 (u32 s32 u64), word
     offset 30, op 52. sonic frontiers bins its lights per tile with these, skipping the shader left the
     lighting black */
static int inst_shared_atomic(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_ATOMS: {
      u32 sz = B(w, 28, 2), aop = B(w, 52, 4);
      i32 off = ((i32)(B(w, 30, 22) << 10) >> 10) * 4;
      if (sz > 1 || aop > 8) {
        unsupported(c, op->name, w);
        setr(c, d, "0u");
        break;
      }
      c->uses_shared = 1;
      const char* addr = a == 255 ? T("%uu", (u32)off) : T("(%s + %uu)", R(c, a), (u32)off);
      const char* v = R(c, B(w, 20, 8));
      emitl(c, "{ uint sa_ = %s; uint old_;", addr);
      c->indent++;
      const char* m = "smem[(sa_>>2u) & 0xFFFFu]";
      if (sz == 1 && (aop == 1 || aop == 2))
        emitl(c,
              "old_ = %s; for(int i_=0;i_<64;i_++){ uint n_ = uint(%s(int(old_), int(%s))); uint r_ = "
              "atomicCompSwap(%s, old_, n_); if(r_==old_) break; old_ = r_; }",
              m, aop == 1 ? "min" : "max", v, m);
      else if (aop == 3)
        emitl(c,
              "old_ = %s; for(int i_=0;i_<64;i_++){ uint n_ = old_>=%s? 0u : old_+1u; uint r_ = "
              "atomicCompSwap(%s, old_, n_); if(r_==old_) break; old_ = r_; }",
              m, v, m);
      else if (aop == 4)
        emitl(c,
              "old_ = %s; for(int i_=0;i_<64;i_++){ uint n_ = (old_==0u || old_>%s)? %s : old_-1u; uint r_ = "
              "atomicCompSwap(%s, old_, n_); if(r_==old_) break; old_ = r_; }",
              m, v, v, m);
      else {
        static const char* fn[9] = { "atomicAdd", "atomicMin", "atomicMax",     "", "", "atomicAnd",
                                     "atomicOr",  "atomicXor", "atomicExchange" };
        emitl(c, "old_ = %s(%s, %s);", fn[aop], m, v);
      }
      setr(c, d, "old_");
      c->indent--;
      emitl(c, "}");
      break;
    }
    /* VMNMX: video min/max. min/max of the selected bytes/halves of a and b, then a second op with c (merge
     into c, add, min or max) */
    case O_VMNMX: {
      int breg = B(w, 50, 1), asg = B(w, 48, 1), bsg = B(w, 49, 1), mx = B(w, 56, 1); /* bit 55 is .SAT */
      u32 vop = B(w, 51, 3);
      u32 aw = B(w, 37, 2), asel = B(w, 36, 2), bw = breg ? B(w, 29, 2) : 2, bsel = breg ? B(w, 28, 2) : 0;
      const char* av = R(c, a);
      const char* bv = breg ? R(c, B(w, 20, 8)) : T("%uu", B(w, 20, 16));
#define VEXT(x, wd, sel, sg)                                                                                 \
  ((wd) == 3 ? T("%s(%s)", (sg) ? "int" : "uint", x)                                                         \
   : (wd) == 2                                                                                               \
       ? T("%s(bitfieldExtract(%s(%s),%u,16))", (sg) ? "int" : "uint", (sg) ? "int" : "uint", x,             \
           ((sel) & 1) * 16)                                                                                 \
       : T("%s(bitfieldExtract(%s(%s),%u,8))", (sg) ? "int" : "uint", (sg) ? "int" : "uint", x, (sel) * 8))
      const char* A = VEXT(av, aw, asel, asg);
      const char* Bx = VEXT(bv, bw, bsel, bsg);
#undef VEXT
      const char* l =
          (asg != bsg) ? T("uint(%s(%s(%s),%s(%s)))", mx ? "max" : "min", bsg ? "int" : "uint", A,
                           bsg ? "int" : "uint", Bx)
                       : T("uint(%s(%s,%s))", mx ? "max" : "min", A, Bx); /* first op signedness follows b */
      const char* cv = R(c, B(w, 39, 8));
      int sg2 = asg || bsg;
      const char* r;
      switch (vop) {
        case 0:
          r = T("bitfieldInsert(%s,%s,16,16)", cv, l);
          break; /* MRG_16H */
        case 1:
          r = T("bitfieldInsert(%s,%s,0,16)", cv, l);
          break; /* MRG_16L */
        case 2:
          r = T("bitfieldInsert(%s,%s,0,8)", cv, l);
          break; /* MRG_8B0 */
        case 3:
          r = T("bitfieldInsert(%s,%s,16,8)", cv, l);
          break; /* MRG_8B2 */
        case 4:
          r = T("(%s + %s)", l, cv);
          break; /* ACC */
        case 5:
          r = sg2 ? T("uint(min(int(%s),int(%s)))", l, cv) : T("min(%s,%s)", l, cv);
          break;
        case 6:
          r = sg2 ? T("uint(max(int(%s),int(%s)))", l, cv) : T("max(%s,%s)", l, cv);
          break;
        default:
          r = l;
          break;
      }
      setr(c, d, r);
      break;
    }
    default:
      return 0;
  }
  return 1;
}

/* textures */
static int inst_texture(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_TEXS: {
      u32 enc = B(w, 53, 4), ra = a, rb = B(w, 20, 8);
      u32 off = B(w, 36, 13);
      int type = 1, array = 0, shadow = 0;
      const char* crd = "vec2(0.0)";
      const char* lod = NULL;
      const char* dref = NULL;
      const char* arr = NULL;
      switch (enc) {
        case 0:
          type = 0;
          crd = RF(c, ra);
          lod = "0.0";
          break;
        case 1:
          crd = T("vec2(%s,%s)", RF(c, ra), RF(c, rb));
          break;
        case 2:
          crd = T("vec2(%s,%s)", RF(c, ra), RF(c, rb));
          lod = "0.0";
          break;
        case 3:
          crd = T("vec2(%s,%s)", RF(c, ra), RF(c, ra + 1));
          lod = RF(c, rb);
          break;
        case 4:
          shadow = 1;
          crd = T("vec2(%s,%s)", RF(c, ra), RF(c, ra + 1));
          dref = RF(c, rb);
          break;
        case 5:
          shadow = 1;
          crd = T("vec2(%s,%s)", RF(c, ra), RF(c, ra + 1));
          lod = RF(c, rb);
          dref = RF(c, rb + 1);
          break;
        case 6:
          shadow = 1;
          crd = T("vec2(%s,%s)", RF(c, ra), RF(c, ra + 1));
          dref = RF(c, rb);
          lod = "0.0";
          break;
        case 7:
          array = 1;
          arr = R(c, ra);
          crd = T("vec2(%s,%s)", RF(c, ra + 1), RF(c, rb));
          break;
        case 8:
          array = 1;
          arr = R(c, ra);
          crd = T("vec2(%s,%s)", RF(c, ra + 1), RF(c, rb));
          lod = "0.0";
          break;
        case 9:
          array = 1;
          shadow = 1;
          arr = R(c, ra);
          crd = T("vec2(%s,%s)", RF(c, ra + 1), RF(c, rb));
          dref = RF(c, rb + 1);
          lod = "0.0";
          break;
        case 10:
          type = 2;
          crd = T("vec3(%s,%s,%s)", RF(c, ra), RF(c, ra + 1), RF(c, rb));
          break;
        case 11:
          type = 2;
          crd = T("vec3(%s,%s,%s)", RF(c, ra), RF(c, ra + 1), RF(c, rb));
          lod = "0.0";
          break;
        case 12:
          type = 3;
          crd = T("vec3(%s,%s,%s)", RF(c, ra), RF(c, ra + 1), RF(c, rb));
          break;
        case 13:
          /* cube + LL: z in rb, lod in rb+1 (same as what NVN's compiler emits) */
          type = 3;
          crd = T("vec3(%s,%s,%s)", RF(c, ra), RF(c, ra + 1), RF(c, rb));
          lod = RF(c, rb + 1);
          break;
      }
      int s = tex_slot(c, off, type, array, shadow, 0);
      if (type == 0)
        crd = T("vec2(%s, 0.5)", crd);
      if (array)
        crd = T("vec3(%s, float(%s))", crd, arr);
      const char* smp;
      if (shadow) {
        const char* cc = array ? T("vec4(%s,%s)", crd, dref) : T("vec3(%s,%s)", crd, dref);
        smp = lod ? T("vec4(textureLod(tex%d, %s, %s))", s, array ? T("%s", cc) : cc, lod)
                  : T("vec4(texture(tex%d, %s))", s, cc);
        if (lod && !array)
          smp = T("vec4(textureLod(tex%d, vec3(%s,%s), %s))", s, crd, dref, lod);
        if (array)
          smp = T("vec4(texture(tex%d, vec4(%s,%s)))", s, crd, dref);
      } else
        smp = lod ? T("textureLod(tex%d, %s, %s)", s, crd, lod) : T("texture(tex%d, %s)", s, crd);
      emitl(c, "{ vec4 t_ = %s;", IW(c, s, smp));
      c->indent++;
      write_texs(c, w, "t_", !B(w, 59, 1));
      c->indent--;
      emitl(c, "}"); /* bit59: fp32 */
      break;
    }
    case O_SULD:
    case O_SUST: {
      /* compute images. SUST -> imageStore, SULD -> texelFetch on the same texture. .P = formatted
       (mask 20..23), .D = raw bytes (size 20..22) converted with the format class uniforms swr_ic / swr_tc
       that the runtime sets at dispatch */
      u32 isd = B(w, 52, 1), bound = B(w, 51, 1), ty = B(w, 33, 3), ra = a, rdd = d;
      /* SUST outside compute: formatted stores in fragment shaders work (super mario party), raw ones need
       the format uniforms and only compute dispatches set those */
      if ((id == O_SUST && c->stage != ST_CS && (c->stage != ST_FS || isd)) || ty == 1 || ty > 5) {
        unsupported(c, id == O_SUST ? "SUST" : "SULD", w);
        if (id == O_SULD && rdd != 255) {
          setr(c, rdd, "0u");
        }
        break;
      }
      u32 off = 0, bank = 0;
      int bl = 0;
      if (bound)
        off = B(w, 36, 13);
      else {
        u32 bo;
        if (!track_handle(c, idx, B(w, 39, 8), &bank, &bo)) {
          unsupported(c, id == O_SUST ? "SUST.B (untracked handle)" : "SULD.B (untracked handle)", w);
          if (id == O_SULD)
            setr(c, rdd, "0u");
          break;
        }
        off = bo / 4;
        bl = 1;
      }
      const char* crd;
      switch (ty) {
        case 0:
          crd = T("int(%s)", R(c, ra));
          break;
        case 2:
          crd = T("ivec2(int(%s), int(%s))", R(c, ra), R(c, ra + 1));
          break;
        case 3:
          crd = T("ivec2(int(%s), int(%s))", R(c, ra), R(c, ra + 1));
          break;
        default:
          crd = T("ivec3(int(%s), int(%s), int(%s))", R(c, ra), R(c, ra + 1), R(c, ra + 2));
      }
      int ba = isd && B(w, 23, 1); /* x is in bytes, divide by texel size */
      u32 sz = B(w, 20, 3), nw = isd ? (sz == 5 ? 2 : sz == 6 ? 4 : 1) : 0;
      if (id == O_SUST) {
        ShaderInfo* si = c->si;
        int k = 0;
        for (; k < si->nimg; k++)
          if (si->img[k].cbuf_off == off && si->img[k].type == ty && si->img[k].bindless == bl &&
              (!bl || si->img[k].bl_cbuf == bank))
            break;
        if (k == si->nimg) {
          if (si->nimg >= 8) {
            unsupported(c, "SUST (too many images)", w);
            break;
          }
          si->img[k].cbuf_off = off;
          si->img[k].type = (u8)ty;
          si->img[k].bindless = (u8)bl;
          si->img[k].bl_cbuf = (u8)bank;
          si->nimg++;
          if (bl && bank < 18) {
            si->cbuf_mask |= 1u << bank;
            if (off * 4 + 16 > si->cbuf_max[bank])
              si->cbuf_max[bank] = ((off * 4) | 15) + 1;
          }
        }
        if (ba) {
          c->uses_img_raw = 1;
          crd = ty == 0 || ty == 2 ? T("int(%s) / swr_ib[%d]", R(c, ra), k)
                : ty == 3          ? T("ivec2(int(%s) / swr_ib[%d], int(%s))", R(c, ra), k, R(c, ra + 1))
                          : T("ivec3(int(%s) / swr_ib[%d], int(%s), int(%s))", R(c, ra), k, R(c, ra + 1),
                              R(c, ra + 2));
          if (ty == 2)
            crd = T("ivec2(int(%s) / swr_ib[%d], int(%s))", R(c, ra), k, R(c, ra + 1));
        }
        if (!isd) {
          u32 m = B(w, 20, 4), r = rdd;
          const char* cc[4] = { "0.0", "0.0", "0.0", "1.0" };
          for (int q = 0; q < 4; q++)
            if (m & (1u << q)) {
              cc[q] = r == 255 ? "0.0" : T("uintBitsToFloat(%s)", R(c, r));
              if (r != 255)
                r++;
            }
          emitl(c, "imageStore(img%d, %s, vec4(%s, %s, %s, %s));", k, crd, cc[0], cc[1], cc[2], cc[3]);
        } else {
          c->uses_img_raw = 1;
          emitl(c, "imageStore(img%d, %s, swr_r2v(uvec4(%s, %s, %s, %s), %uu, %uu, swr_ic[%d]));", k, crd,
                R(c, rdd), nw > 1 ? R(c, rdd + 1) : "0u", nw > 2 ? R(c, rdd + 2) : "0u",
                nw > 2 ? R(c, rdd + 3) : "0u", nw, sz, k);
        }
      } else {
        int tt = ty == 5 ? 2 : (ty == 0 || ty == 2) ? 0 : 1, arr = ty == 2 || ty == 4;
        int ts = tex_slot2(c, off, tt, arr, 0, 1, bl, bank);
        if (c->stage != ST_CS) {
          /* SULD in a graphics shader (super mario party's fragment shaders): the format uniforms only exist
           for compute, so raw loads get converted like the texture was unorm of the size it asks for. not
           exact but better than all 0 */
          u32 tb = sz <= 1 ? 1 : sz <= 3 ? 2 : sz == 4 ? 4 : sz == 5 ? 8 : 16;
          if (ba && tb > 1)
            crd = ty == 0 ? T("int(%s) / %u", R(c, ra), tb)
                  : ty == 2 || ty == 3
                      ? T("ivec2(int(%s) / %u, int(%s))", R(c, ra), tb, R(c, ra + 1))
                      : T("ivec3(int(%s) / %u, int(%s), int(%s))", R(c, ra), tb, R(c, ra + 1), R(c, ra + 2));
          if (tt == 0)
            crd = ty == 0 ? T("ivec2(%s, 0)", crd) : T("ivec3((%s).x, 0, (%s).y)", crd, crd);
          const char* f = T("texelFetch(tex%d, %s, 0)", ts, crd);
          if (!isd) {
            emitl(c, "{ vec4 t_ = %s;", f);
            c->indent++;
            write_masked(c, rdd, B(w, 20, 4), "t_");
            c->indent--;
            emitl(c, "}");
          } else {
            emitl(c, "{ vec4 t_ = %s;", f);
            c->indent++;
            if (rdd != 255) {
              if (sz <= 1)
                setr(c, rdd, "uint(clamp(t_.x, 0.0, 1.0) * 255.0 + 0.5)");
              else if (sz <= 3)
                setr(c, rdd, "uint(clamp(t_.x, 0.0, 1.0) * 65535.0 + 0.5)");
              else if (sz == 4)
                setr(c, rdd, "packUnorm4x8(t_)");
              else {
                setr(c, rdd, "floatBitsToUint(t_.x)");
                setr(c, rdd + 1, "floatBitsToUint(t_.y)");
                if (sz == 6) {
                  setr(c, rdd + 2, "floatBitsToUint(t_.z)");
                  setr(c, rdd + 3, "floatBitsToUint(t_.w)");
                }
              }
            }
            c->indent--;
            emitl(c, "}");
          }
          break;
        }
        if (ba) {
          c->uses_img_raw = 1;
          c->si->sutex_mask |= 1u << ts;
          crd = ty == 0              ? T("int(%s) / swr_tb[%d]", R(c, ra), ts)
                : ty == 2 || ty == 3 ? T("ivec2(int(%s) / swr_tb[%d], int(%s))", R(c, ra), ts, R(c, ra + 1))
                                     : T("ivec3(int(%s) / swr_tb[%d], int(%s), int(%s))", R(c, ra), ts,
                                         R(c, ra + 1), R(c, ra + 2));
        }
        if (tt == 0)
          crd = ty == 0 ? T("ivec2(%s, 0)", crd)
                        : T("ivec3((%s).x, 0, (%s).y)", crd, crd); /* 1D is bound as 2D (array) */
        const char* f = T("texelFetch(tex%d, %s, 0)", ts, crd);
        if (!isd) {
          emitl(c, "{ vec4 t_ = %s;", f);
          c->indent++;
          write_masked(c, rdd, B(w, 20, 4), "t_");
          c->indent--;
          emitl(c, "}");
        } else {
          c->uses_img_raw = 1;
          c->si->sutex_mask |= 1u << ts;
          emitl(c, "{ uvec4 t_ = swr_v2r(%s, %uu, swr_tc[%d]);", f, sz, ts);
          c->indent++;
          for (u32 q = 0; q < nw; q++)
            if (rdd != 255)
              setr(c, rdd + q, T("t_.%c", "xyzw"[q]));
          c->indent--;
          emitl(c, "}");
        }
      }
      break;
    }
    case O_TLDS: {
      u32 enc = B(w, 53, 4), ra = a, rb = B(w, 20, 8);
      u32 off = B(w, 36, 13);
      int type = 1, array = 0;
      const char* crd;
      const char* lod = "0";
      const char* ofs = NULL;
      switch (enc) {
        case 0:
          type = 0;
          crd = T("int(%s)", R(c, ra));
          break;
        case 1:
          type = 0;
          crd = T("int(%s)", R(c, ra));
          lod = T("int(%s)", R(c, rb));
          break;
        case 2:
          crd = T("ivec2(%s,%s)", R(c, ra), R(c, rb));
          break;
        case 4:
          crd = T("ivec2(%s,%s)", R(c, ra), R(c, ra + 1));
          ofs = R(c, rb);
          break;
        case 5:
          crd = T("ivec2(%s,%s)", R(c, ra), R(c, ra + 1));
          lod = T("int(%s)", R(c, rb));
          break;
        case 6:
          crd = T("ivec2(%s,%s)", R(c, ra), R(c, ra + 1));
          break;
        case 7:
          type = 2;
          crd = T("ivec3(%s,%s,%s)", R(c, ra), R(c, ra + 1), R(c, rb));
          break;
        case 8:
          array = 1;
          crd = T("ivec3(%s,%s,%s)", R(c, ra + 1), R(c, rb), R(c, ra));
          break;
        case 12:
          crd = T("ivec2(%s,%s)", R(c, ra), R(c, ra + 1));
          lod = T("int(%s)", R(c, rb));
          ofs = R(c, rb + 1);
          break;
        default:
          crd = T("ivec2(%s,%s)", R(c, ra), R(c, rb));
          break;
      }
      int s = tex_slot(c, off, type, array, 0, 1);
      if (type == 0)
        crd = T("ivec2(%s, 0)", crd);
      const char* smp = ofs ? T("texelFetch(tex%d, %s + "
                                "ivec2(bitfieldExtract(int(%s),0,4),bitfieldExtract(int(%s),4,4)), %s)",
                                s, crd, ofs, ofs, lod)
                            : T("texelFetch(tex%d, %s, %s)", s, crd, lod);
      emitl(c, "{ vec4 t_ = %s;", IW(c, s, smp));
      c->indent++;
      write_texs(c, w, "t_", !B(w, 59, 1));
      c->indent--;
      emitl(c, "}"); /* bit59: fp32 */
      break;
    }
    case O_TLD4S: {
      u32 ra = a, rb = B(w, 20, 8);
      u32 off = B(w, 36, 13);
      int dc = B(w, 50, 1), ao = B(w, 51, 1);
      u32 comp = B(w, 52, 2);
      const char* crd = T("vec2(%s,%s)", RF(c, ra), RF(c, rb));
      const char* ofs = NULL;
      const char* dref = NULL;
      if (ao || dc) {
        crd = T("vec2(%s,%s)", RF(c, ra), RF(c, ra + 1));
        if (ao) {
          ofs = R(c, rb);
          if (dc)
            dref = RF(c, rb + 1);
        } else
          dref = RF(c, rb);
      }
      int s = tex_slot(c, off, 1, 0, dc, 0);
      const char* smp;
      if (dc)
        smp = ofs ? T("textureGatherOffset(tex%d, %s, %s, "
                      "ivec2(bitfieldExtract(int(%s),0,6),bitfieldExtract(int(%s),8,6)))",
                      s, crd, dref, ofs, ofs)
                  : T("textureGather(tex%d, %s, %s)", s, crd, dref);
      else
        smp = ofs ? T("textureGatherOffset(tex%d, %s, "
                      "ivec2(bitfieldExtract(int(%s),0,6),bitfieldExtract(int(%s),8,6)), %u)",
                      s, crd, ofs, ofs, comp)
                  : T("textureGather(tex%d, %s, %u)", s, crd, comp);
      emitl(c, "{ vec4 t_ = %s;", IW(c, s, smp));
      c->indent++;
      {
        u32 da = d, db = B(w, 28, 8);
        if (B(w, 55, 1)) {
          setr(c, da, "packHalf2x16(t_.xy)");
          setr(c, db, "packHalf2x16(t_.zw)");
        } else {
          setrf(c, da, "t_.x");
          if (da != 255)
            setrf(c, da + 1, "t_.y");
          if (db != 255) {
            setrf(c, db, "t_.z");
            setrf(c, db + 1, "t_.w");
          }
        }
      }
      c->indent--;
      emitl(c, "}");
      break;
    }
    case O_TEX:
    case O_TEX_B:
    case O_TLD4:
    case O_TLD:
    case O_TMML:
    case O_TMML_B:
    case O_TXD: {
      int eid = id == O_TEX_B ? O_TEX : id == O_TMML_B ? O_TMML : id, bl = id == O_TEX_B || id == O_TMML_B;
      u32 blbank = 0, bloff = 0;
      u32 ty = B(w, 28, 3), mask = B(w, 31, 4), off = B(w, 36, 13);
      u32 cr = a, mr = B(w, 20, 8);
      if (bl) {
        if (!track_handle(c, idx, mr, &blbank, &bloff)) {
          unsupported(c, "TEX.B (untracked handle)", w);
          break;
        }
        off = bloff / 4;
        mr++;
      }
      int type = (int)(ty >> 1), array = ty & 1;
      if (type > 3)
        type = 3;
      int dc = 0, aoffi = 0;
      u32 blod = 0;
      if (eid == O_TEX) {
        dc = B(w, 50, 1);
        aoffi = B(w, 54, 1);
        blod = B(w, 55, 3);
      } else if (eid == O_TLD4) {
        dc = B(w, 50, 1);
        aoffi = B(w, 54, 2) != 0;
      } else if (eid == O_TLD) {
        blod = B(w, 55, 1) ? 3 : 1;
        aoffi = B(w, 35, 1);
      }
      int dim = type == 0 ? 1 : type == 1 ? 2 : 3;
      const char* arr = NULL;
      u32 r = cr;
      if (array) {
        arr = R(c, r);
        r++;
      }
      const char* crd;
      if (eid == O_TLD) {
        crd = dim == 1   ? T("int(%s)", R(c, r))
              : dim == 2 ? T("ivec2(%s,%s)", R(c, r), R(c, r + 1))
                         : T("ivec3(%s,%s,%s)", R(c, r), R(c, r + 1), R(c, r + 2));
      } else
        crd = dim == 1   ? RF(c, r)
              : dim == 2 ? T("vec2(%s,%s)", RF(c, r), RF(c, r + 1))
                         : T("vec3(%s,%s,%s)", RF(c, r), RF(c, r + 1), RF(c, r + 2));
      u32 m = mr;
      const char* lod = NULL;
      const char* bias = NULL;
      const char* ofs = NULL;
      const char* dref = NULL;
      if (blod == 2 || blod == 6) {
        bias = RF(c, m);
        m++;
      } else if (blod == 3 || blod == 7) {
        lod = eid == O_TLD ? T("int(%s)", R(c, m)) : RF(c, m);
        m++;
      } else if (blod == 1) {
        lod = eid == O_TLD ? "0" : "0.0";
      }
      if (aoffi) {
        ofs = R(c, m);
        m++;
      }
      if (dc) {
        dref = RF(c, m);
        m++;
      }
      int s = tex_slot2(c, off, type, array, dc, eid == O_TLD, bl, blbank);
      if (type == 0) {
        crd = eid == O_TLD ? T("ivec2(%s, 0)", crd) : T("vec2(%s, 0.5)", crd);
        dim = 2;
      }
      if (array && id != O_TLD)
        crd = T("vec%d(%s, float(%s))", dim + 1, crd, arr);
      if (array && eid == O_TLD)
        crd = T("ivec%d(%s, int(%s))", dim + 1, crd, arr);
      const char* smp;
      if (eid == O_TMML) {
        smp = T("vec4(textureQueryLod(tex%d, %s), 0.0, 0.0)", s, crd);
      } else if (eid == O_TLD) {
        smp = T("texelFetch(tex%d, %s, %s)", s, crd, lod ? lod : "0");
      } else if (eid == O_TLD4) {
        u32 comp = B(w, 56, 2);
        smp = dc ? T("textureGather(tex%d, %s, %s)", s, crd, dref)
                 : T("textureGather(tex%d, %s, %u)", s, crd, comp);
      } else if (eid == O_TXD) {
        smp = T("texture(tex%d, %s)", s, crd);
      } else {
        const char* cc = crd;
        int dc_comb = dc && !(dim == 3 && array);
        if (dc)
          cc = dc_comb ? T("vec%d(%s, %s)", dim + array + 1, crd, dref) : crd;
        if (lod)
          smp = dc ? T("vec4(textureLod(tex%d, %s, %s))", s, cc, lod)
                   : T("textureLod(tex%d, %s, %s)", s, cc, lod);
        /* textureLod on 2D array / cube shadow samplers needs GL_EXT_texture_shadow_lod (nvidia takes it
         anyway, intel and AMD reject the shader). shadow maps have one level and zero gradients pick that
         same one */
        if (lod && dc && dc_comb && (array || dim == 3))
          smp = T("vec4(textureGrad(tex%d, %s, vec%d(0.0), vec%d(0.0)))", s, cc, dim, dim);
        else if (bias)
          smp =
              dc ? T("vec4(texture(tex%d, %s, %s))", s, cc, bias) : T("texture(tex%d, %s, %s)", s, cc, bias);
        else
          smp = dc ? (dc_comb ? T("vec4(texture(tex%d, %s))", s, cc)
                              : T("vec4(texture(tex%d, %s, %s))", s, cc, dref))
                   : T("texture(tex%d, %s)", s, cc);
        /* offset from a register. GLSL wants a constant expression here, nvidia lets it slide but AMD/mesa
         reject the shader. when the driver says no (g_texoff_emul, see gl_selftest) it gets added to the
         coord in level 0 texels */
        if (ofs && !dc && dim == 2 && !lod && !bias) {
          if (g_texoff_emul)
            smp = array ? T("texture(tex%d, %s + "
                            "vec3(vec2(ivec2(bitfieldExtract(int(%s),0,4),bitfieldExtract(int(%s),4,4)))/"
                            "vec2(textureSize(tex%d,0).xy), 0.0))",
                            s, cc, ofs, ofs, s)
                        : T("texture(tex%d, %s + "
                            "vec2(ivec2(bitfieldExtract(int(%s),0,4),bitfieldExtract(int(%s),4,4)))/"
                            "vec2(textureSize(tex%d,0)))",
                            s, cc, ofs, ofs, s);
          else
            smp = T(
                "textureOffset(tex%d, %s, ivec2(bitfieldExtract(int(%s),0,4),bitfieldExtract(int(%s),4,4)))",
                s, cc, ofs, ofs);
        }
      }
      emitl(c, "{ vec4 t_ = %s;", IW(c, s, smp));
      c->indent++;
      write_masked(c, d, mask ? mask : 15, "t_");
      c->indent--;
      emitl(c, "}");
      break;
    }
    case O_TXQ:
    case O_TXQ_B: {
      u32 q = B(w, 22, 6), mask = B(w, 31, 4), off = B(w, 36, 13);
      int bl = id == O_TXQ_B;
      u32 blbank = 0, bloff = 0;
      if (bl) {
        if (!track_handle(c, idx, a, &blbank, &bloff)) {
          unsupported(c, "TXQ.B (untracked handle)", w);
          break;
        }
        off = bloff / 4;
        a++;
      }
      int s = tex_slot2(c, off, 1, 0, 0, 1, bl, blbank);
      if (q == 1) {
        emitl(
            c,
            "{ ivec2 sz_ = textureSize(tex%d, int(%s)); uvec4 t_ = uvec4(uint(sz_.x), uint(sz_.y), 1u, %s);",
            s, R(c, a), T("uint(textureQueryLevels(tex%d))", s));
        c->indent++;
        u32 r = d;
        for (int k = 0; k < 4; k++)
          if (mask & (1u << k)) {
            setr(c, r, T("t_.%c", "xyzw"[k]));
            r++;
          }
        c->indent--;
        emitl(c, "}");
      } else {
        u32 r = d;
        for (int k = 0; k < 4; k++)
          if (mask & (1u << k)) {
            setr(c, r, "0u");
            r++;
          }
      }
      break;
    }
    default:
      return 0;
  }
  return 1;
}

/* control flow */
static int inst_flow(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  switch (id) {
    case O_BRX: {
      i32 off = (i32)(B(w, 20, 24) << 8) >> 8;
      emitl(c,
            "{ uint t_ = uint(%d + (int(%s) + (%d))/8); if(t_>=10u && ((t_-10u)&3u)==0u) t_++; pc = t_; "
            "break; }",
            (int)idx + 1, R(c, a), off);
      break;
    }
    case O_BRA: {
      u32 t = bra_target(w, idx);
      if (B(w, 0, 5) != 15) {
        c->uses_cc = 1;
      }
      emitl(c, "pc = %uu; break;", t);
      break;
    }
    /* if the stacks got resolved statically: push = nothing, pop = fixed jump */
    case O_SSY:
      if (!c->stk_static) {
        c->uses_stk[0] = 1;
        emitl(c, "ssy[ssy_sp++] = %uu;", bra_target(w, idx));
      }
      break;
    case O_PBK:
      if (!c->stk_static) {
        c->uses_stk[1] = 1;
        emitl(c, "pbk[pbk_sp++] = %uu;", bra_target(w, idx));
      }
      break;
    case O_PCNT:
      if (!c->stk_static) {
        c->uses_stk[2] = 1;
        emitl(c, "pcnt[pcnt_sp++] = %uu;", bra_target(w, idx));
      }
      break;
    case O_SYNC:
      if (c->stk_static)
        emitl(c, "pc = %uu; break;", c->pop_tgt[idx]);
      else {
        c->uses_stk[0] = 1;
        emitl(c, "pc = ssy[--ssy_sp]; break;");
      }
      break;
    case O_BRK:
      if (c->stk_static)
        emitl(c, "pc = %uu; break;", c->pop_tgt[idx]);
      else {
        c->uses_stk[1] = 1;
        emitl(c, "pc = pbk[--pbk_sp]; break;");
      }
      break;
    case O_CONT:
      if (c->stk_static)
        emitl(c, "pc = %uu; break;", c->pop_tgt[idx]);
      else {
        c->uses_stk[2] = 1;
        emitl(c, "pc = pcnt[--pcnt_sp]; break;");
      }
      break;
    case O_EXIT:
      exit_epilogue(c);
      break;
    /* PRET/RET without CAL: RET goes to the PRET target = end of the program (early exit in compute) */
    case O_PRET:
      break;
    case O_RET:
      exit_epilogue(c);
      break;
    case O_KIL:
      emitl(c, "discard;");
      break;
    case O_NOP:
    case O_VOTE_VTG:
    case O_DEPBAR:
    case O_MEMBAR:
    case O_CCTL:
    case O_CCTLL:
    case O_IDE:
      break;
    case O_BAR:
      if (c->stage == ST_CS)
        emitl(c, "barrier();");
      break;
    case O_VOTE: {
      const char* pr = PN(c, B(w, 39, 3), B(w, 42, 1));
      u32 vop = B(w, 48, 2);
      setp(c, B(w, 45, 3), vop == 2 ? "true" : pr);
      setr(c, d, T("(%s ? 1u : 0u)", pr));
      break;
    }
    case O_SHFL:
      setr(c, d, R(c, a));
      setp(c, B(w, 48, 3), "true");
      break;
    case O_FSWZADD: {
      /* derivatives like nouveau does them: SHFL.BFLY + FSWZADD. 0x99 = QUADOP(SUB,SUBR,SUB,SUBR) ->
       dFdx(Rb), 0xA5 = QUADOP(SUB,SUB,SUBR,SUBR) -> dFdy(Rb) */
      u32 q = B(w, 28, 8);
      u32 rb = B(w, 20, 8);
      if (c->stage == ST_FS && q == 0x99)
        setrf(c, d, T("dFdx(%s)", RF(c, rb)));
      else if (c->stage == ST_FS && q == 0xA5)
        setrf(c, d, T("dFdy(%s)", RF(c, rb)));
      else if (c->stage == ST_FS && q == 0x66)
        setrf(c, d, T("(-dFdx(%s))", RF(c, rb)));
      else if (c->stage == ST_FS && q == 0x5A)
        setrf(c, d, T("(-dFdy(%s))", RF(c, rb)));
      else
        setrf(c, d, T("(%s + %s)", RF(c, a), RF(c, rb)));
      break;
    }
    case O_OUT_R:
    case O_OUT_C:
    case O_OUT_I: {
      u32 k = B(w, 39, 2);
      if (k & 1)
        emitl(c, "EmitVertex();");
      if (k & 2)
        emitl(c, "EndPrimitive();");
      setr(c, d, R(c, a));
      break;
    }
    case O_HADD2_R:
    case O_HMUL2_R:
    case O_HFMA2_R:
    case O_HADD2_C:
    case O_HMUL2_C:
    case O_HADD2_I:
    case O_HMUL2_I:
    case O_HADD2_32I:
    case O_HMUL2_32I:
    case O_HFMA2_32I:
    case O_HFMA2_I:
    case O_HFMA2_RC:
    case O_HFMA2_CR: {
      /* packed f16 (same way as yuzu): swizzle, neg/abs, sat, merge */
      int isadd = id == O_HADD2_R || id == O_HADD2_C || id == O_HADD2_I || id == O_HADD2_32I;
      int isfma =
          id == O_HFMA2_R || id == O_HFMA2_32I || id == O_HFMA2_I || id == O_HFMA2_RC || id == O_HFMA2_CR;
      int is32 = id == O_HADD2_32I || id == O_HMUL2_32I || id == O_HFMA2_32I;
      u32 merge = is32 ? 0 : B(w, 49, 2), swa = B(w, 47, 2);
      int nega = 0, absa = 0, negb = 0, absb = 0, negc = 0, sat = 0;
      u32 swb = 0, swc = 0;
      const char* sb = NULL;
      const char* sc = NULL;
      int bimm = 0;
      if (isadd) {
        nega = B(w, 43, 1);
        absa = B(w, 44, 1);
        if (id == O_HADD2_R) {
          negb = B(w, 31, 1);
          absb = B(w, 30, 1);
          swb = B(w, 28, 2);
          sb = R(c, B(w, 20, 8));
          sat = B(w, 32, 1);
        } else if (id == O_HADD2_C) {
          negb = B(w, 56, 1);
          absb = B(w, 54, 1);
          swb = 1;
          sb = CB(c, cb_idx(w), cb_off(w));
          sat = B(w, 52, 1);
        } else if (id == O_HADD2_I) {
          bimm = 1;
          sat = B(w, 52, 1);
        } else {
          nega = B(w, 56, 1);
          absa = 0;
          swa = B(w, 53, 2);
          bimm = 2;
          sat = B(w, 52, 1);
        }
      } else if (!isfma) {
        absa = B(w, 44, 1);
        if (id == O_HMUL2_R) {
          negb = B(w, 31, 1);
          absb = B(w, 30, 1);
          swb = B(w, 28, 2);
          sb = R(c, B(w, 20, 8));
          sat = B(w, 32, 1);
        } else if (id == O_HMUL2_C) {
          nega = B(w, 43, 1);
          absb = B(w, 54, 1);
          swb = 1;
          sb = CB(c, cb_idx(w), cb_off(w));
          sat = B(w, 52, 1);
        } else if (id == O_HMUL2_I) {
          nega = B(w, 43, 1);
          bimm = 1;
          sat = B(w, 52, 1);
        } else {
          absa = 0;
          swa = B(w, 53, 2);
          bimm = 2;
          sat = B(w, 52, 1);
        }
      } else {
        if (id == O_HFMA2_R) {
          negb = B(w, 31, 1);
          negc = B(w, 30, 1);
          swb = B(w, 28, 2);
          swc = B(w, 35, 2);
          sb = R(c, B(w, 20, 8));
          sc = R(c, B(w, 39, 8));
          sat = B(w, 32, 1);
        } else if (id == O_HFMA2_RC) {
          negb = B(w, 56, 1);
          negc = B(w, 51, 1);
          swb = B(w, 53, 2);
          swc = 1;
          sb = R(c, B(w, 39, 8));
          sc = CB(c, cb_idx(w), cb_off(w));
          sat = B(w, 52, 1);
        } else if (id == O_HFMA2_CR) {
          negb = B(w, 56, 1);
          negc = B(w, 51, 1);
          swb = 1;
          swc = B(w, 53, 2);
          sb = CB(c, cb_idx(w), cb_off(w));
          sc = R(c, B(w, 39, 8));
          sat = B(w, 52, 1);
        } else if (id == O_HFMA2_I) {
          negc = B(w, 51, 1);
          swc = B(w, 53, 2);
          sc = R(c, B(w, 39, 8));
          bimm = 1;
          sat = B(w, 52, 1);
        } else {
          negc = B(w, 52, 1);
          swa = B(w, 53, 2);
          swc = 0;
          sc = R(c, d);
          bimm = 2;
        }
      }
      if (bimm == 1) {
        u32 lo = ((B(w, 20, 9) << 6) | (B(w, 29, 1) << 15)), hi = ((B(w, 30, 9) << 6) | (B(w, 56, 1) << 15));
        sb = T("0x%Xu", lo | (hi << 16));
        swb = 0;
      } else if (bimm == 2) {
        sb = imm32(w);
        swb = 0;
      }
      static const char* swz[4] = { "unpackHalf2x16(%s)", "vec2(uintBitsToFloat(%s))",
                                    "unpackHalf2x16(%s).xx", "unpackHalf2x16(%s).yy" };
      emitl(c, "{");
      emitl(c, "vec2 ha=%s;", T(swz[swa & 3], R(c, a)));
      if (absa)
        emitl(c, "ha=abs(ha);");
      if (nega)
        emitl(c, "ha=-ha;");
      emitl(c, "vec2 hb=%s;", T(swz[swb & 3], sb));
      if (absb)
        emitl(c, "hb=abs(hb);");
      if (negb)
        emitl(c, "hb=-hb;");
      if (isfma) {
        emitl(c, "vec2 hc=%s;", T(swz[swc & 3], sc));
        if (negc)
          emitl(c, "hc=-hc;");
      }
      emitl(c, "vec2 hr=%s;", isadd ? "ha+hb" : isfma ? "ha*hb+hc" : "ha*hb");
      if (sat)
        emitl(c, "hr=clamp(hr,0.0,1.0);");
      if (merge == 1)
        setr(c, d, "floatBitsToUint(hr.x)");
      else if (merge == 2)
        setr(c, d, T("((%s & 0xFFFF0000u) | (packHalf2x16(hr) & 0xFFFFu))", R(c, d)));
      else if (merge == 3)
        setr(c, d, T("((%s & 0xFFFFu) | (packHalf2x16(hr) & 0xFFFF0000u))", R(c, d)));
      else
        setr(c, d, "packHalf2x16(hr)");
      emitl(c, "}");
      break;
    }
    case O_HSETP2_R:
    case O_HSETP2_C:
    case O_HSETP2_I: {
      /* packed f16 compare; h_and combines both halves */
      static const char* swz[4] = { "unpackHalf2x16(%s)", "vec2(uintBitsToFloat(%s))",
                                    "unpackHalf2x16(%s).xx", "unpackHalf2x16(%s).yy" };
      u32 cmp, hand, swb;
      int negb, absb;
      const char* sb;
      if (id == O_HSETP2_R) {
        cmp = B(w, 35, 4);
        hand = B(w, 49, 1);
        negb = B(w, 31, 1);
        absb = B(w, 30, 1);
        swb = B(w, 28, 2);
        sb = R(c, B(w, 20, 8));
      } else if (id == O_HSETP2_C) {
        cmp = B(w, 49, 4);
        hand = B(w, 53, 1);
        negb = B(w, 56, 1);
        absb = B(w, 54, 1);
        swb = 1;
        sb = CB(c, cb_idx(w), cb_off(w));
      } else {
        cmp = B(w, 49, 4);
        hand = B(w, 53, 1);
        negb = 0;
        absb = 0;
        swb = 0;
        u32 lo = ((B(w, 20, 9) << 6) | (B(w, 29, 1) << 15)), hi = ((B(w, 30, 9) << 6) | (B(w, 56, 1) << 15));
        sb = T("0x%Xu", lo | (hi << 16));
      }
      const char* pc = PN(c, B(w, 39, 3), B(w, 42, 1));
      u32 pa = B(w, 3, 3), pb = B(w, 0, 3), bo = B(w, 45, 2);
      emitl(c, "{");
      emitl(c, "vec2 ha=%s;", T(swz[B(w, 47, 2)], R(c, a)));
      if (B(w, 44, 1))
        emitl(c, "ha=abs(ha);");
      if (B(w, 43, 1))
        emitl(c, "ha=-ha;");
      emitl(c, "vec2 hb=%s;", T(swz[swb & 3], sb));
      if (absb)
        emitl(c, "hb=abs(hb);");
      if (negb)
        emitl(c, "hb=-hb;");
      const char* cx = fcmp_expr(cmp, "ha.x", "hb.x");
      const char* cy = fcmp_expr(cmp, "ha.y", "hb.y");
      if (hand)
        setp2(c, pa, pb, bo, T("(%s && %s)", cx, cy), pc);
      else {
        setp(c, pa, bop(bo, cx, pc));
        setp(c, pb, bop(bo, cy, pc));
      }
      emitl(c, "}");
      break;
    }
    default:
      return 0;
  }
  return 1;
}

static void inst(Ctx* c, u32 idx, u64 w, const Op* op) {
  u32 d = B(w, 0, 8), a = B(w, 8, 8);
  int id = op->id;
  /* buffer base tracking (LDG/STG find their ssbo with it): integer ops pass the base on */
  if (d != 255) {
    int br, cr;
    if (addr_op(id, &br, &cr)) {
      u8 tg = c->gtag[a];
      if (!tg && br)
        tg = c->gtag[B(w, 20, 8)];
      if (!tg && cr)
        tg = c->gtag[B(w, 39, 8)];
      c->gtag[d] = tg;
    }
  }
  if (inst_float(c, idx, w, op) || inst_move(c, idx, w, op) || inst_integer(c, idx, w, op) ||
      inst_predicate(c, idx, w, op) || inst_memory(c, idx, w, op) || inst_global_atomic(c, idx, w, op) ||
      inst_shared_atomic(c, idx, w, op) || inst_texture(c, idx, w, op) || inst_flow(c, idx, w, op))
    return;
  unsupported(c, op->name, w);
}
