/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of shader.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ walk */
static int is_term(int id) {
  return id == O_BRA || id == O_BRX || id == O_SYNC || id == O_BRK || id == O_CONT || id == O_EXIT ||
         id == O_RET || id == O_JMP;
}

static void mark(Ctx* c, u32 i) {
  if (i < 65536)
    c->leader[i >> 3] |= 1 << (i & 7);
}

static int is_leader(Ctx* c, u32 i) {
  return i < 65536 && (c->leader[i >> 3] >> (i & 7)) & 1;
}

static void mark_tgt(Ctx* c, u32 i) {
  mark(c, i);
  if (i < 65536)
    c->tgt[i >> 3] |= 1 << (i & 7);
}

static int is_tgt(Ctx* c, u32 i) {
  return i < 65536 && (c->tgt[i >> 3] >> (i & 7)) & 1;
}

int (*g_shader_cb_read)(u32 idx, u32 off, u32* out);

u64 shader_hash(const u8* code, u32 max_bytes, u32* out_len) {
  if (!ops_ready)
    ops_init();
  const u64* w = (const u64*)code;
  u32 n = max_bytes / 8;
  u32 i = 11, last = 11;
  /* linear scan until an unconditional EXIT past every branch target */
  u32 maxt = 0;
  for (; i < n; i++) {
    if (!IDX_OK(i))
      continue;
    const Op* op = decode(w[i]);
    last = i;
    if (!op)
      continue;
    if (op->id == O_BRA || op->id == O_SSY || op->id == O_PBK || op->id == O_PCNT) {
      u32 t = bra_target(w[i], i);
      if (t > maxt)
        maxt = t;
    }
    if (op->id == O_EXIT && B(w[i], 16, 4) == 7 && i >= maxt)
      break;
    if (op->id == O_BRA && B(w[i], 16, 4) == 7 && B(w[i], 0, 5) == 15 && i >= maxt &&
        bra_target(w[i], i) <= i)
      break;
    if (i > 16384)
      break;
  }
  u32 len = (last + 1) * 8;
  if (len > max_bytes)
    len = max_bytes;
  if (out_len)
    *out_len = len;
  u64 h = 1469598103934665603ull;
  for (u32 k = 0; k < len; k++) {
    h ^= code[k];
    h *= 1099511628211ull;
  }
  return h;
}

/* BRX targets from its jump table (LDC nearby -> cbuf). -1 when the table can't be read */
static int brx_targets(const u64* w, u32 i, u32 n, u32* out, int max) {
  if (!g_shader_cb_read)
    return -1;
  u32 ra = B(w[i], 8, 8);
  i32 imm = (i32)(B(w[i], 20, 24) << 8) >> 8;
  for (u32 k = 1; k <= 8 && k < i; k++) {
    u32 j = i - k;
    if (!IDX_OK(j))
      continue;
    const Op* o2 = decode(w[j]);
    if (!o2 || o2->id != O_LDC || B(w[j], 0, 8) != ra)
      continue;
    u32 cidx = B(w[j], 36, 5);
    i32 coff = (i32)(B(w[j], 20, 16) << 16) >> 16;
    int cnt = 0, seen = 0;
    for (u32 e = 0; e < 64 && cnt < max; e++) {
      u32 v;
      if (!g_shader_cb_read(cidx, (u32)(coff + (i32)e * 4), &v))
        break;
      i32 bb = (i32)v + imm;
      if (bb < 0 || (bb & 7))
        break;
      u32 t = i + 1 + (u32)(bb / 8);
      if (t >= 10 && ((t - 10) & 3) == 0)
        t++;
      if (t < 11)
        break;
      seen++;
      if (t >= n)
        continue;
      out[cnt++] = t;
    }
    return seen ? cnt : -1;
  }
  return -1;
}

/* ---- static SSY/PBK/PCNT resolution ---- walk the CFG carrying the 3 stacks. if every reachable block sees
   the same stacks from all incoming paths then every SYNC/BRK/CONT has a fixed target and the stacks can
   go. any conflict (or underflow, or depth > 16) goes back to the dynamic version */
typedef struct {
  u8 n[3];
  u32 s[3][16];
} Stk;

static int stk_eq(const Stk* a, const Stk* b) {
  for (int k = 0; k < 3; k++) {
    if (a->n[k] != b->n[k] || memcmp(a->s[k], b->s[k], a->n[k] * 4))
      return 0;
  }
  return 1;
}

typedef struct {
  Ctx* c;
  u32 n;
  int fwd;
  int* lid;
  Stk* st;
  u8* has;
  int* wl;
  int nwl;
} StkA;

/* edge i -> tg, 0 on conflict */
static int stk_succ(StkA* A, u32 i, u32 tg, const Stk* s) {
  if (A->fwd && tg <= i)
    return 1; /* linear mode: no later block -> return */
  if (tg >= A->n || !is_leader(A->c, tg))
    return 1; /* no block -> return */
  int L = A->lid[tg];
  if (A->has[L])
    return stk_eq(&A->st[L], s);
  A->st[L] = *s;
  A->has[L] = 1;
  A->wl[A->nwl++] = L;
  return 1;
}

static int stk_resolve(Ctx* c, u32 n, int fwd, const u32* brx_all, int brx_n) {
  int nl = 0;
  for (u32 i = 11; i < n; i++)
    if (IDX_OK(i) && is_leader(c, i))
      nl++;
  StkA A = { c, n, fwd };
  A.lid = malloc(sizeof(int) * (n + 1));
  u32* ldr = malloc(sizeof(u32) * (nl + 1));
  A.st = malloc(sizeof(Stk) * (nl + 1));
  A.has = calloc(nl + 1, 1);
  A.wl = malloc(sizeof(int) * (nl + 1));
  int k = 0;
  for (u32 i = 11; i < n; i++)
    if (IDX_OK(i) && is_leader(c, i)) {
      A.lid[i] = k;
      ldr[k++] = i;
    }
  c->pop_tgt = calloc(n + 1, sizeof(u32));
  int ok = 1;
  Stk s0;
  memset(&s0, 0, sizeof s0);
  A.st[0] = s0;
  A.has[0] = 1;
  A.wl[A.nwl++] = 0;
  while (ok && A.nwl) {
    int L = A.wl[--A.nwl];
    Stk s = A.st[L];
    for (u32 i = ldr[L]; i < n && ok; i++) {
      if (!IDX_OK(i))
        continue;
      if (i != ldr[L] && is_leader(c, i)) {
        ok = stk_succ(&A, i - 1, i, &s);
        break;
      } /* fall through */
      const Op* op = decode(c->w[i]);
      if (!op)
        continue;
      u64 w = c->w[i];
      int id = op->id;
      u32 pg = B(w, 16, 3), pn = B(w, 19, 1);
      int always = pg == 7 && !pn;
      int kk = id == O_SSY || id == O_SYNC ? 0 : id == O_PBK || id == O_BRK ? 1 : 2;
      if (id == O_SSY || id == O_PBK || id == O_PCNT) {
        if (s.n[kk] >= 16) {
          ok = 0;
          break;
        }
        s.s[kk][s.n[kk]++] = bra_target(w, i);
        continue;
      } /* unpredicated */
      if (pg == 7 && pn)
        continue; /* never runs */
      if (id == O_SYNC || id == O_BRK || id == O_CONT) {
        if (!s.n[kk]) {
          ok = 0;
          break;
        }
        u32 tg = s.s[kk][s.n[kk] - 1];
        if (c->pop_tgt[i] && c->pop_tgt[i] != tg) {
          ok = 0;
          break;
        }
        c->pop_tgt[i] = tg;
        Stk s2 = s;
        s2.n[kk]--;
        ok = stk_succ(&A, i, tg, &s2);
        if (always)
          break;
        continue;
      }
      if (id == O_BRA) {
        ok = stk_succ(&A, i, bra_target(w, i), &s);
        if (always)
          break;
        continue;
      }
      if (id == O_BRX) {
        for (int q = 0; q < brx_n && ok; q++)
          ok = stk_succ(&A, i, brx_all[q], &s);
        if (always)
          break;
        continue;
      }
      if (id == O_EXIT && always)
        break;
    }
  }
  free(A.lid);
  free(ldr);
  free(A.st);
  free(A.has);
  free(A.wl);
  return ok;
}

/* ---- structured emission for forward only shaders (nested if/else, no pc var) ---- a forward branch i->t
   (BRA, or SYNC/BRK once resolved) opens 'if(!cond){' and closes at t. the ranges have to be properly nested,
   an unconditional branch right before a close turns into 'else'. if not, use the pc guards */
typedef struct {
  u32 end, end2;
  u8 els, in_else;
} Iv;

#define ST_MAX 64

/* target of branch i, 0 if not a branch, ~0u if it breaks structuring */
static u32 st_jump(Ctx* c, u32 i, const Op* op) {
  u64 w = c->w[i];
  int id = op->id;
  if (id != O_BRA && id != O_SYNC && id != O_BRK)
    return 0;
  if (B(w, 16, 3) == 7 && B(w, 19, 1))
    return 0; /* never runs */
  u32 t = id == O_BRA ? bra_target(w, i) : c->pop_tgt ? c->pop_tgt[i] : 0;
  if (t <= i)
    return ~0u; /* backward branch or unreachable pop */
  u32 nx = i + 1;
  while (nx < c->nwords && !IDX_OK(nx))
    nx++;
  return t == nx ? 0 : t;
} /* branch to i+1, no-op */

static int st_uncond(Ctx* c, u32 i) {
  u64 w = c->w[i];
  return B(w, 16, 3) == 7 && !B(w, 19, 1);
}

/* jt[i]: 0 normal, ~0u becomes 'else', anything else is the same target but closer */
static int st_check(Ctx* c, u32 n, u32* jt) {
  Iv S[ST_MAX];
  int sp = 0;
  for (u32 i = 11; i < n; i++) {
    if (!IDX_OK(i))
      continue;
    while (sp && S[sp - 1].end == i) {
      if (S[sp - 1].els && !S[sp - 1].in_else) {
        S[sp - 1].in_else = 1;
        S[sp - 1].end = S[sp - 1].end2;
      } else
        sp--;
    }
    const Op* op = decode(c->w[i]);
    if (!op)
      continue;
    u32 t = st_jump(c, i, op);
    if (!t)
      continue;
    if (t == ~0u)
      return 0;
    if (sp && t > S[sp - 1].end) { /* jumps into the current if */
      Iv* tp = &S[sp - 1];
      u32 e = tp->end, g = e - 1;
      while (g > i && !IDX_OK(g))
        g--;
      /* then-block that ends in a jump to the same target: same as targeting that jump */
      const Op* og = g > i && g < n ? decode(c->w[g]) : NULL;
      if (og && st_uncond(c, g) && st_jump(c, g, og) == t) {
        jt[i] = g;
        t = g;
      } else { /* uncond branch right before the close, so the rest up to t is the else */
        u32 nx = i + 1;
        while (nx < n && !IDX_OK(nx))
          nx++;
        if (st_uncond(c, i) && nx == e && e < n && !tp->els &&
            (sp < 2 || (S[sp - 2].end > e && t <= S[sp - 2].end))) {
          tp->els = 1;
          tp->end2 = t;
          jt[i] = ~0u;
          continue;
        }
        return 0;
      }
    }
    if (sp >= ST_MAX)
      return 0;
    S[sp].end = t;
    S[sp].end2 = 0;
    S[sp].els = 0;
    S[sp].in_else = 0;
    sp++;
  }
  return 1;
}

char* shader_to_glsl(const u8* code, u32 max_bytes, int stage, ShaderInfo* si) {
  if (!ops_ready)
    ops_init();
  Ctx* c = calloc(1, sizeof(Ctx));
  c->w = (const u64*)code;
  c->stage = stage;
  c->si = si;
  u32 attr_int = si->attr_int_mask, attr_sint = si->attr_sint_mask, flat = si->fs_flat_mask;
  u32 ktm = si->tex_int_mask, kts = si->tex_sint_mask, krm = si->rt_int_mask, krs = si->rt_sint_mask;
  u32 gs_input_vertices = si->gs_input_vertices;
  u32 kcl[3] = { si->cs_local[0], si->cs_local[1], si->cs_local[2] };
  int ksh = si->shared_size;
  /* keep attr_sint_mask too, signed integer attributes have to be declared ivec4 and not uvec4 */
  memset(si, 0, sizeof *si);
  si->stage = stage;
  si->gs_input_vertices = gs_input_vertices;
  memcpy(si->cs_local, kcl, sizeof kcl);
  si->shared_size = ksh;
  si->attr_int_mask = attr_int;
  si->attr_sint_mask = attr_sint;
  si->fs_flat_mask = flat;
  si->tex_int_mask = ktm;
  si->tex_sint_mask = kts;
  si->rt_int_mask = krm;
  si->rt_sint_mask = krs;
  memcpy(si->sph, code, 80);
  u32 len;
  u64 code_hash = shader_hash(code, max_bytes, &len);
  u32 n = len / 8;
  c->nwords = n;
  int loop_slot = -1; /* atomic counter slot of the runaway-loop bound, -1 none */
  /* leaders + branch targets */
  mark(c, 11);
  int flow = 0, has_brx = 0, all_ldr = 0, has_stk = 0;
  for (u32 i = 11; i < n; i++) {
    if (!IDX_OK(i))
      continue;
    const Op* op = decode(c->w[i]);
    if (!op)
      continue;
    int id = op->id;
    if (id == O_BRA || id == O_SSY || id == O_PBK || id == O_PCNT) {
      mark_tgt(c, bra_target(c->w[i], i));
      flow = 1;
    }
    if (id == O_SSY || id == O_PBK || id == O_PCNT)
      has_stk = 1;
    if (id == O_BRX) {
      u32 tg[64];
      int nt = brx_targets(c->w, i, n, tg, 64);
      has_brx = 1; /* with a known table only its targets go in the switch */
      if (nt >= 0) {
        for (int q = 0; q < nt; q++)
          mark_tgt(c, tg[q]);
      } else {
        all_ldr = 1;
        for (u32 k = 11; k < n; k++)
          if (IDX_OK(k))
            mark_tgt(c, k);
      }
      flow = 1;
    }
    if (is_term(id) || id == O_BRA) {
      u32 nx = i + 1;
      while (nx < n && !IDX_OK(nx))
        nx++;
      mark(c, nx);
      if (id != O_EXIT)
        flow = 1;
    }
  }
  c->has_flow = flow;
  /* all branches go forward (no loops): skip the switch loop and emit the blocks in order behind pc guards,
     compiles and runs a lot faster. a BRX with a forward only table works this way too */
  int fwd = flow && !getenv("SWR_SHADER_SWITCH");
  for (u32 i = 11; i < n && fwd; i++) {
    if (!IDX_OK(i))
      continue;
    const Op* op = decode(c->w[i]);
    if (!op)
      continue;
    int id = op->id;
    if (id == O_BRX) {
      u32 tg[64];
      int nt = brx_targets(c->w, i, n, tg, 64);
      if (nt < 0)
        fwd = 0;
      for (int q = 0; q < nt; q++)
        if (tg[q] <= i)
          fwd = 0;
    } else if (id == O_PCNT || id == O_CONT || id == O_CAL || id == O_RET || id == O_JMP)
      fwd = 0;
    else if ((id == O_BRA || id == O_SSY || id == O_PBK) && bra_target(c->w[i], i) <= i)
      fwd = 0;
  }
  /* resolve the stacks. a BRX can reach any block so all of them count as successors */
  if (flow && has_stk && !all_ldr && !getenv("SWR_SHADER_DYNSTACK")) {
    u32* bl = NULL;
    int nb = 0;
    if (has_brx) {
      bl = malloc(sizeof(u32) * (n + 1));
      for (u32 i = 11; i < n; i++)
        if (IDX_OK(i) && is_leader(c, i))
          bl[nb++] = i;
    }
    c->stk_static = stk_resolve(c, n, fwd, bl, nb);
    free(bl);
  }
  /* linear, no BRX: only branch targets need a guard */
  int merge = fwd && !has_brx;
  u32* jt = NULL;
  int stru = 0;
  if (fwd && !has_brx && (!has_stk || c->stk_static) && !getenv("SWR_SHADER_NOSTRUCT")) {
    jt = calloc(n + 1, sizeof(u32));
    stru = st_check(c, n, jt);
  }
  /* body */
  c->indent = flow ? 3 : 1;
  size_t exit_end = (size_t)-1; /* where the last top level EXIT's text ends */
  if (stru) {
    Iv S[ST_MAX];
    int sp = 0;
    for (u32 i = 11; i < n; i++) {
      if (!IDX_OK(i))
        continue;
      while (sp && S[sp - 1].end == i) {
        if (S[sp - 1].els && !S[sp - 1].in_else) {
          c->indent = sp;
          emitl(c, "} else {");
          S[sp - 1].in_else = 1;
          S[sp - 1].end = S[sp - 1].end2;
        } else {
          sp--;
          c->indent = sp + 1;
          emitl(c, "}");
        }
      }
      c->indent = sp + 1;
      c->nest = sp; /* forward only, so writes in any branch already clear the labels on the way */
      const Op* op = decode(c->w[i]);
      if (!op) {
        c->si->unsupported++;
        emitl(c, "/* unknown %016llx */", (unsigned long long)c->w[i]);
        continue;
      }
      u32 t = st_jump(c, i, op);
      if (t) {
        if (jt[i] != ~0u) {
          u64 w = c->w[i];
          u32 pg = B(w, 16, 3);
          if (jt[i])
            t = jt[i];
          emitl(c, "if(%s) {", pg == 7 ? "false" : B(w, 19, 1) ? P(c, pg) : T("(!%s)", P(c, pg)));
          S[sp].end = t;
          S[sp].end2 = 0;
          S[sp].els = 0;
          S[sp].in_else = 0;
          sp++;
        } else {
          S[sp - 1].els = 1;
          S[sp - 1].end2 = t;
        } /* branch ending the then -> else */
        continue;
      }
      if (op->id == O_BRA || op->id == O_SYNC || op->id == O_BRK)
        continue; /* never taken / goes to i+1 */
      emit_tracked(c, i, c->w[i], op);
      if (sp == 0 && op->id == O_EXIT && st_uncond(c, i))
        exit_end = c->out.n;
    }
    while (sp) {
      sp--;
      c->indent = sp + 1;
      emitl(c, "}");
    }
    if (exit_end != c->out.n) {
      c->indent = 1;
      emitl(c, "return;");
    }
  } /* no second return after the final EXIT */
  else if (fwd)
    sb_put(&c->out, "  uint pc = 11u;\n");
  else if (flow) {
    if (g_loop_hit_slots && stage < 6 && g_loop_hit_ok[stage]) {
      loop_slot = (int)(code_hash % g_loop_hit_slots);
      g_loop_hit_hash[loop_slot] = code_hash;
      g_loop_hit_stage[loop_slot] = (u8)stage;
      sb_f(&c->out,
           "  uint pc = 11u; uint guard_ = 0u;\n  while(true){\n    if(++guard_ > %uu){ "
           "atomicCounterIncrement(swr_loop_hits); return; }\n    switch(pc){\n",
           g_loop_limit);
    } else
      sb_f(&c->out,
           "  uint pc = 11u; uint guard_ = 0u;\n  while(true){\n    if(++guard_ > %uu) return;\n    "
           "switch(pc){\n",
           g_loop_limit);
  }
  /* dead code still goes through translation (keeps ShaderInfo/decls the same), only the text gets thrown
   * away
   */
  int dead = 0;
  Sb live = { 0 };
  for (u32 i = 11; i < n && !stru; i++) {
    if (!IDX_OK(i))
      continue;
    int opens = flow && is_leader(c, i) && (i == 11 || !merge || is_tgt(c, i));
    if (opens && dead) {
      free(c->out.p);
      c->out = live;
      dead = 0;
    } else if (opens && fwd && i != 11) {
      c->indent = 3;
      emitl(c, "pc = %uu; break;", i);
    }
    if (opens && fwd) {
      if (i != 11) {
        c->indent = 2;
        emitl(c, "} while(false);");
      }
      c->indent = 2;
      emitl(c, "if(pc == %uu) do {", i);
      c->indent = 3;
    } else if (opens) {
      c->indent = 2;
      emitl(c, "case %uu:", i);
      c->indent = 3;
    } /* no 'pc = i; break;', fall through */
    if (is_leader(c, i))
      memset(c->wtag, 0, sizeof c->wtag);
    const Op* op = decode(c->w[i]);
    if (!op) {
      c->si->unsupported++;
      emitl(c, "/* unknown %016llx */", (unsigned long long)c->w[i]);
      continue;
    }
    emit_tracked(c, i, c->w[i], op);
    int id = op->id;
    u64 w = c->w[i];
    if (!flow && id == O_EXIT && B(w, 16, 3) == 7 && !B(w, 19, 1))
      exit_end = c->out.n;
    if (flow && !dead && B(w, 16, 3) == 7 && !B(w, 19, 1) &&
        (id == O_BRA || id == O_BRX || id == O_SYNC || id == O_BRK || id == O_CONT || id == O_EXIT)) {
      dead = 1;
      live = c->out;
      memset(&c->out, 0, sizeof c->out);
    }
  }
  if (dead) {
    free(c->out.p);
    c->out = live;
  }
  free(jt);
  if (stru) {
  } else if (fwd) {
    if (!dead) {
      c->indent = 3;
      emitl(c, "return;");
    }
    c->indent = 2;
    emitl(c, "} while(false);");
    c->indent = 1;
    emitl(c, "return;");
  } else if (flow) {
    if (!dead) {
      c->indent = 3;
      emitl(c, "return;");
    }
    sb_put(&c->out, "      default: return;\n    }\n  }\n");
  } else if (exit_end != c->out.n) {
    c->indent = 1;
    exit_epilogue(c);
  } /* dead if the shader already ended with EXIT */
  /* declarations */
  Sb* D = &c->decl;
  sb_f(D, "#version %d core\n", g_glsl_version);
  if (loop_slot >= 0)
    sb_f(D, "layout(binding=%d, offset=%d) uniform atomic_uint swr_loop_hits;\n", SWR_LOOP_HIT_BINDING,
         loop_slot * 4);
  /* gl_Layer from the VS needs an extension on desktop GL, without one everything goes to layer 0 */
  if (stage != ST_FS && si->writes_layer) {
    if (g_vs_layer_ext == 1)
      sb_put(
          D,
          "#extension GL_ARB_shader_viewport_layer_array : require\n#define SWR_SET_LAYER(v) gl_Layer=(v)\n");
    else if (g_vs_layer_ext == 2)
      sb_put(D, "#extension GL_AMD_vertex_shader_layer : require\n#define SWR_SET_LAYER(v) gl_Layer=(v)\n");
    else if (g_vs_layer_ext == 3)
      sb_put(D, "#extension GL_NV_viewport_array2 : require\n#define SWR_SET_LAYER(v) gl_Layer=(v)\n");
    /* no extension: the runtime draws once per layer with the target layer in swr_vp.z, and vertices meant
       for another layer get pushed off screen */
    else
      sb_put(D, "bool swr_lk=false;\n#define SWR_SET_LAYER(v) swr_lk=(int(v)!=int(swr_vp.z))\n");
  }
  if (stage == ST_FS && (si->sph[0] >> 15 & 1)) {
  }
  if (stage == ST_FS && si->uses_position_in)
    sb_f(D, "layout(std140, binding=%d) uniform SWR_RS { vec4 swr_rs; };\n", g_rs_binding); /* 1/res scale */
  /* packed binding numbers, intel's windows driver has very few: VS 0.., FS 1.., the rest 2.. */
  int slot = stage == ST_VS ? 0 : stage == ST_FS ? 1 : 2;
  int base_bind = slot * 18;
  si->cbuf_ssbo_mask = 0;
  if (stage != ST_CS) {
    int max_blocks = g_gl_ubo_blocks[stage];
    if (max_blocks < 1)
      max_blocks = 18;
    int used = 0;
    for (int i = 0; i < 18; i++)
      used += (si->cbuf_mask >> i) & 1;
    if (stage == ST_FS && si->uses_position_in)
      used++;
    for (int i = 17; i >= 0 && used > max_blocks; i--)
      if (si->cbuf_mask & (1u << i)) {
        si->cbuf_ssbo_mask |= 1u << i;
        used--;
      }
  }
  for (int i = 0; i < si->ngbuf; i++)
    sb_f(D, "layout(std430, binding=%d) %sbuffer S%d_G%d { uint d[]; } g%d;\n",
         stage == ST_CS ? i : slot * 8 + i, ((si->gbuf_wmask >> i) & 1) ? "" : "readonly ", stage, i, i);
  /* which words got stored to, one bit each, so only those go back to guest memory (like on hw). the runtime
     fills the header: d[b] = where buffer b's bits start, d[16+b] = its size in words. compute and draws
     both: tomodachi's depth pass does atomicMax into a buffer that a compute reads after */
  if (si->gbuf_wmask) {
    if (stage == ST_CS || si->ngbuf < 8)
      sb_f(D,
           "layout(std430, binding=%d) buffer SWR_WM { uint d[]; } swr_wm;\n"
           "void swr_wmark(uint b, uint w){ if(w < swr_wm.d[16u+b]) atomicOr(swr_wm.d[swr_wm.d[b] + "
           "(w>>5u)], 1u << (w&31u)); }\n",
           stage == ST_CS ? si->ngbuf : slot * 8 + si->ngbuf);
    else
      sb_put(D, "void swr_wmark(uint b, uint w){}\n");
  }
  if (stage == ST_CS)
    sb_f(D, "layout(local_size_x=%u, local_size_y=%u, local_size_z=%u) in;\n",
         si->cs_local[0] ? si->cs_local[0] : 1, si->cs_local[1] ? si->cs_local[1] : 1,
         si->cs_local[2] ? si->cs_local[2] : 1);
  int cb_ssbo_rank = 0;
  for (int i = 0; i < 18; i++)
    if (si->cbuf_mask & (1u << i)) {
      if (si->cbuf_ssbo_mask & (1u << i))
        sb_f(D, "layout(std430, binding=%d) readonly buffer S%d_CB%d { vec4 d[4096]; } cb%d;\n",
             24 + slot * 4 + cb_ssbo_rank++, stage, i, i);
      else
        sb_f(D, "layout(std140, binding=%d) uniform S%d_CB%d { vec4 d[4096]; } cb%d;\n", base_bind + i, stage,
             i, i);
    }
  for (int i = 0; i < si->ntex; i++) {
    ShTex* t = &si->tex[i];
    sb_f(D, "layout(binding=%d) uniform %s S%d_tex%d;\n#define tex%d S%d_tex%d\n", slot * 32 + i,
         T("%s%s",
           (!t->shadow && ((si->tex_int_mask >> i) & 1)) ? (((si->tex_sint_mask >> i) & 1) ? "i" : "u") : "",
           samp_type(t->type, t->array, t->shadow)),
         stage, i, i, stage, i);
  } /* stage-unique name */
  if (stage == ST_VS) {
    for (int i = 0; i < 32; i++)
      if (c->in_used[i]) {
        si->in_mask |= 1u << i;
        int isint = (attr_int >> i) & 1;
        sb_f(D, "layout(location=%d) in %s in_attr%d;\n", i,
             isint ? ((si->attr_sint_mask >> i) & 1 ? "ivec4" : "uvec4") : "vec4", i);
      }
    for (int i = 0; i < 32; i++)
      if (c->out_used[i]) {
        si->out_mask |= 1u << i;
        sb_f(D, "layout(location=%d) out vec4 out_attr%d;\n", i, i);
      }
    /* invariant so depth matches across passes with different shaders */
    if (si->writes_layer)
      sb_put(D, "invariant gl_Position;\nout float gl_ClipDistance[8];\n"); /* Mesa drops gl_Layer when the
                                                                               block is redeclared */
    else
      sb_put(D, "out gl_PerVertex { invariant vec4 gl_Position; float gl_PointSize; float "
                "gl_ClipDistance[8]; };\n");
  } else if (stage == ST_FS) {
    const u8* imap = (const u8*)si->sph + 0x18;
    for (int i = 0; i < 32; i++)
      if (c->in_used[i]) {
        si->in_mask |= 1u << i;
        u8 m = imap[i];
        int f = (m & 3) == 1 || ((m >> 2) & 3) == 1 || (flat >> i) & 1;
        int lin = (m & 3) == 3;
        sb_f(D, "layout(location=%d) %sin vec4 in_attr%d;\n", i,
             f     ? "flat "
             : lin ? "noperspective "
                   : "",
             i);
      }
    u32 target = si->sph[18];
    for (int rt = 0; rt < 8; rt++)
      if ((target >> (rt * 4)) & 15)
        sb_f(D, "layout(location=%d) out %s frag_color%d;\n", rt,
             ((si->rt_int_mask >> rt) & 1) ? (((si->rt_sint_mask >> rt) & 1) ? "ivec4" : "uvec4") : "vec4",
             rt);
  } else if (stage == ST_GS) {
    static const char* in_prim[] = { "points", "lines", "triangles", "lines_adjacency",
                                     "triangles_adjacency" };
    static const char* out_prim[] = { "points", "line_strip", "triangle_strip" };
    u32 iv = si->gs_input_vertices, oi = (si->sph[3] >> 24) & 15, mv = si->sph[4] & 0xFFF,
        inv = si->sph[2] >> 24;
    u32 ip = iv == 1 ? 0 : iv == 2 ? 1 : iv == 4 ? 3 : iv == 6 ? 4 : 2;
    u32 op = oi == 1 ? 0 : oi == 6 ? 1 : 2;
    if (!mv)
      mv = 1;
    if (inv > 1)
      sb_f(D, "layout(%s, invocations=%u) in;\n", in_prim[ip], inv);
    else
      sb_f(D, "layout(%s) in;\n", in_prim[ip]);
    sb_f(D, "layout(%s, max_vertices=%u) out;\n", out_prim[op], mv);
    sb_put(D, "in gl_PerVertex { vec4 gl_Position; } gl_in[];\nout gl_PerVertex { vec4 gl_Position; };\n");
    for (int i = 0; i < 32; i++)
      if (c->in_used[i]) {
        si->in_mask |= 1u << i;
        sb_f(D, "layout(location=%d) in vec4 in_attr%d[];\n", i, i);
      }
    for (int i = 0; i < 32; i++)
      if (c->out_used[i]) {
        si->out_mask |= 1u << i;
        sb_f(D, "layout(location=%d) out vec4 out_attr%d;\n", i, i);
      }
  }
  if (c->uses_local)
    sb_put(D, "uint lmem[1024];\n");
  if (c->uses_shared)
    sb_f(D, "shared uint smem[%d];\n",
         stage == ST_CS && si->shared_size > 0 ? (si->shared_size + 3) / 4 : 16384);
  if (stage == ST_FS && si->nimg) {
    static const char* it[6] = { "image1D", "imageBuffer",  "image1DArray",
                                 "image2D", "image2DArray", "image3D" };
    for (int k = 0; k < si->nimg; k++)
      sb_f(D, "layout(binding=%d) writeonly uniform %s img%d;\n", k, it[si->img[k].type], k);
  }
  if (stage == ST_CS) {
    static const char* it[6] = { "image1D", "imageBuffer",  "image1DArray",
                                 "image2D", "image2DArray", "image3D" };
    for (int k = 0; k < si->nimg; k++)
      sb_f(D, "layout(binding=%d) writeonly uniform %s img%d;\n", k, it[si->img[k].type], k);
    if (c->uses_img_raw) {
      /* format class: 0 f32, 1 f16, 2 unorm8, 3 unorm16 */
      sb_put(
          D,
          "uniform int swr_ic[8];\nuniform int swr_tc[32];\nuniform int swr_ib[8];\nuniform int swr_tb[32];\n"
          "vec4 swr_r2v(uvec4 r, uint n, uint sz, int cls){\n"
          "  if(sz<4u){ uint v = sz<2u? (r.x&0xFFu) : (r.x&0xFFFFu); if(cls==1) return "
          "vec4(unpackHalf2x16(v).x,0.0,0.0,1.0); if(cls==2) return vec4(float(v&0xFFu)/255.0,0.0,0.0,1.0); "
          "if(cls==3) return vec4(float(v)/65535.0,0.0,0.0,1.0); return "
          "vec4(uintBitsToFloat(v),0.0,0.0,1.0); }\n"
          "  if(cls==1) return n>=2u? vec4(unpackHalf2x16(r.x),unpackHalf2x16(r.y)) : "
          "vec4(unpackHalf2x16(r.x),0.0,1.0);\n"
          "  if(cls==2) return unpackUnorm4x8(r.x);\n"
          "  if(cls==3) return n>=2u? vec4(unpackUnorm2x16(r.x),unpackUnorm2x16(r.y)) : "
          "vec4(unpackUnorm2x16(r.x),0.0,1.0);\n"
          "  return vec4(uintBitsToFloat(r.x), n>=2u? uintBitsToFloat(r.y) : 0.0, n>=4u? "
          "uintBitsToFloat(r.z) : 0.0, n>=4u? uintBitsToFloat(r.w) : 1.0); }\n"
          "uvec4 swr_v2r(vec4 v, uint sz, int cls){\n"
          "  uvec4 o;\n"
          "  if(cls==1) o=uvec4(packHalf2x16(v.xy),packHalf2x16(v.zw),0u,0u); else if(cls==2) "
          "o=uvec4(packUnorm4x8(v),0u,0u,0u);\n"
          "  else if(cls==3) o=uvec4(packUnorm2x16(v.xy),packUnorm2x16(v.zw),0u,0u); else "
          "o=floatBitsToUint(v);\n"
          "  if(sz<2u) o.x&=0xFFu; else if(sz<4u) o.x&=0xFFFFu; return o; }\n");
    }
  }
  /* FMZ multiply: 0 * anything = 0, inf/NaN included */
  {
    const char* b = c->out.p ? c->out.p : "";
    int f1 = 0, f2 = strstr(b, "ffmz(") != NULL; /* only when needed */
    for (const char* q = b; (q = strstr(q, "fmz(")); q++)
      if (q == b || q[-1] != 'f') {
        f1 = 1;
        break;
      }
    if (f1)
      sb_put(D, "float fmz(float a, float b){ return (a==0.0 || b==0.0) ? 0.0 : a*b; }\n");
    if (f2)
      sb_put(D, "float ffmz(float a, float b, float c){ return (a==0.0 || b==0.0) ? c : fma(a,b,c); }\n");
  }
  sb_put(D, "void main(){\n");
  if (c->stage == ST_VS && !c->si->writes_point_size)
    sb_put(D, "  gl_PointSize = 1.0;\n");
  /* outputs the program never stores keep the hw defaults (0,0,0,1). totk's tiled lighting VS only writes
     position xyz and some drivers clip the whole draw when w is undefined */
  if (c->stage == ST_VS) {
    sb_put(D, "  gl_Position = vec4(0.0,0.0,0.0,1.0);\n");
    for (int i = 0; i < 32; i++)
      if (c->out_used[i])
        sb_f(D, "  out_attr%d = vec4(0.0,0.0,0.0,1.0);\n", i);
  }
  /* VS regs are precise. the depth prepass and the color pass use different shaders with the same position
     math, if the driver fuses an fma in only one of them the depths differ by an ulp and the EQUAL test fails
   */
  {
    const char* rq = c->stage == ST_VS ? "precise uint" : "uint";
    for (int i = 0; i < 255; i++)
      if (c->used_reg[i])
        sb_f(D, "  %s r%d = 0u;\n", rq, i);
  }
  for (int i = 0; i < 7; i++)
    if (c->used_pred[i])
      sb_f(D, "  bool p%d = false;\n", i);
  /* any instruction that reads a flag needs them, even one that forgot to say so */
  if (c->uses_cc ||
      (c->out.p && (strstr(c->out.p, "cc_c") || strstr(c->out.p, "cc_z") || strstr(c->out.p, "cc_s"))))
    sb_put(D, "  bool cc_z=false, cc_s=false, cc_c=false;\n");
  if (c->uses_stk[0])
    sb_put(D, "  uint ssy[16]; int ssy_sp=0;\n");
  if (c->uses_stk[1])
    sb_put(D, "  uint pbk[16]; int pbk_sp=0;\n");
  if (c->uses_stk[2])
    sb_put(D, "  uint pcnt[16]; int pcnt_sp=0;\n");
  if (stage == ST_FS) {
    u32 target = si->sph[18];
    for (int rt = 0; rt < 8; rt++)
      if ((target >> (rt * 4)) & 15)
        sb_f(D, "  frag_color%d = %s(0);\n", rt,
             ((si->rt_int_mask >> rt) & 1) ? (((si->rt_sint_mask >> rt) & 1) ? "ivec4" : "uvec4") : "vec4");
  }
  sb_put(D, c->out.p ? c->out.p : "");
  sb_put(D, "}\n");
  char* r = D->p;
  free(c->out.p);
  free(c->pop_tgt);
  free(c);
  return r;
}
