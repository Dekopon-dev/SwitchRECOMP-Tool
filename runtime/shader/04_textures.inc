/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of shader.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ textures */
static u8 g_bl2;
static u32 g_bl2_bank, g_bl2_off; /* second handle read for split handles, set by track_handle */
static int tex_slot2(Ctx* c, u32 cbuf_off_words, int type, int array, int shadow, int fetch, int bl,
                     u32 bank);

static int tex_slot(Ctx* c, u32 cbuf_off_words, int type, int array, int shadow, int fetch) {
  return tex_slot2(c, cbuf_off_words, type, array, shadow, fetch, 0, 0);
}

static int tex_slot2(Ctx* c, u32 cbuf_off_words, int type, int array, int shadow, int fetch, int bl,
                     u32 bank) {
  ShaderInfo* si = c->si;
  u8 b2 = bl ? g_bl2 : 0;
  for (int i = 0; i < si->ntex; i++) {
    ShTex* t = &si->tex[i];
    if (t->cbuf_off == cbuf_off_words && t->type == type && t->array == array && t->shadow == shadow &&
        t->bindless == bl && (!bl || t->bl_cbuf == bank) && t->bl2 == b2 &&
        (!b2 || (t->bl2_cbuf == g_bl2_bank && t->bl2_off == g_bl2_off))) {
      if (!fetch)
        t->fetch_only = 0;
      return i;
    }
  }
  if (si->ntex >= SH_MAXTEX)
    return 0;
  ShTex* t = &si->tex[si->ntex];
  memset(t, 0, sizeof *t);
  t->cbuf_off = cbuf_off_words;
  t->type = (u8)type;
  t->array = (u8)array;
  t->shadow = (u8)shadow;
  t->fetch_only = (u8)fetch;
  t->bindless = (u8)bl;
  t->bl_cbuf = (u8)bank;
  if (bl && bank < 18) {
    si->cbuf_mask |= 1u << bank;
    if (cbuf_off_words * 4 + 16 > si->cbuf_max[bank])
      si->cbuf_max[bank] = ((cbuf_off_words * 4) | 15) + 1;
  }
  if (b2) {
    t->bl2 = 1;
    t->bl2_cbuf = (u8)g_bl2_bank;
    t->bl2_off = g_bl2_off;
    u32 b = g_bl2_bank;
    if (b < 18) {
      si->cbuf_mask |= 1u << b;
      if (g_bl2_off * 4 + 16 > si->cbuf_max[b])
        si->cbuf_max[b] = ((g_bl2_off * 4) | 15) + 1;
    }
  }
  return si->ntex++;
}

/* TEX.B / TXQ.B: the handle comes in a register. find the LDC / MOV from cbuf that made it and treat it like
   a normal bound texture from that bank */
static const Op* decode(u64 w);

/* go back from rb before idx. handles show up as a plain LDC, a MOV from cbuf, reg copies, or OR/ADD of two
   LDCs (separate tex + sampler, unity does this). returns up to 2 (bank, byte offset) reads */
static int track_src(Ctx* c, u32 idx, u32 rb, u32* bank, u32* off, int* n, int depth) {
  if (rb == 255 || depth > 6)
    return 0;
  for (u32 k = 1; k <= 1024 && k < idx; k++) {
    u32 j = idx - k;
    if (!IDX_OK(j))
      continue;
    u64 w = c->w[j];
    const Op* o = decode(w);
    if (!o)
      continue;
    if (B(w, 0, 8) != rb)
      continue;
    const char* nm = o->name;
    if (strstr(nm, "SETP") || !strncmp(nm, "ST", 2) || !strncmp(nm, "BR", 2) || !strcmp(nm, "EXIT") ||
        !strcmp(nm, "SSY") || !strcmp(nm, "SYNC") || !strcmp(nm, "PBK") || !strcmp(nm, "PCNT") ||
        !strcmp(nm, "CONT") || !strcmp(nm, "KIL") || !strcmp(nm, "NOP") || !strcmp(nm, "DEPBAR") ||
        !strcmp(nm, "BAR") || !strcmp(nm, "AST") || !strcmp(nm, "RED") || !strcmp(nm, "MEMBAR") ||
        !strcmp(nm, "CAL") || !strcmp(nm, "RET"))
      continue;
    if (o->id == O_LDC) {
      u32 sz = B(w, 48, 3);
      if (sz != 4 && sz != 5)
        return 0;
      if (*n >= 2)
        return 0;
      /* indexed handle (array of textures): just use element 0 */
      bank[*n] = B(w, 36, 5);
      off[*n] = (u32)((i32)(B(w, 20, 16) << 16) >> 16);
      if (off[*n] & 3)
        return 0;
      (*n)++;
      return 1;
    }
    if (o->id == O_MOV_C) {
      if (*n >= 2)
        return 0;
      bank[*n] = cb_idx(w);
      off[*n] = cb_off(w);
      (*n)++;
      return 1;
    }
    if (o->id == O_MOV_R)
      return track_src(c, j, B(w, 20, 8), bank, off, n, depth + 1);
    if (o->id == O_LOP_R || o->id == O_LOP3_R || o->id == O_IADD_R) {
      u32 ra = B(w, 8, 8), rbb = B(w, 20, 8);
      if (ra == 255)
        return track_src(c, j, rbb, bank, off, n, depth + 1);
      if (rbb == 255)
        return track_src(c, j, ra, bank, off, n, depth + 1);
      return track_src(c, j, ra, bank, off, n, depth + 1) && track_src(c, j, rbb, bank, off, n, depth + 1);
    }
    if (o->id == O_LOP32I || o->id == O_LOP_I || o->id == O_IADD32I || o->id == O_IADD_I ||
        o->id == O_LOP_C || o->id == O_IADD_C)
      return track_src(c, j, B(w, 8, 8), bank, off, n, depth + 1);
    return 0;
  }
  return 0;
}

static int track_handle(Ctx* c, u32 idx, u32 rb, u32* bank, u32* off) {
  u32 bk[2] = { 0, 0 }, of[2] = { 0, 0 };
  int n = 0;
  g_bl2 = 0;
  if (!track_src(c, idx, rb, bk, of, &n, 0) || !n)
    return 0;
  *bank = bk[0];
  *off = of[0];
  if (n == 2) {
    g_bl2 = 1;
    g_bl2_bank = bk[1];
    g_bl2_off = of[1] / 4;
  }
  return 1;
}

static const char* IW(Ctx* c, int s, const char* smp) {
  if (s < 0 || s >= 32 || !((c->si->tex_int_mask >> s) & 1))
    return smp;
  return T("uintBitsToFloat(uvec4(%s))", smp);
}

static const char* samp_type(int type, int array, int shadow) {
  /* 1D textures get created as GL_TEXTURE_2D (tex_target), so sample them as 2D on desktop too */
  static const char* n[4] = { "1D", "2D", "3D", "Cube" };
  if (type == 0)
    type = 1;
  return T("sampler%s%s%s", n[type & 3], array ? "Array" : "", shadow ? "Shadow" : "");
}

/* store masked components of vec4 v into d, d+1, ... */
static void write_masked(Ctx* c, u32 d, u32 mask, const char* v) {
  u32 r = d;
  for (int k = 0; k < 4; k++)
    if (mask & (1u << k)) {
      if (r != 255)
        setrf(c, r, T("%s.%c", v, "xyzw"[k]));
      r = r == 255 ? 255 : r + 1;
    }
}

/* TEXS/TLDS/TLD4S write two reg pairs */
static void write_texs(Ctx* c, u64 w, const char* v, int fp16) {
  u32 da = B(w, 0, 8), db = B(w, 28, 8), sw = B(w, 50, 3);
  int comps[4];
  int n = 0;
  if (db == 255) {
    static const int tab[8][2] = { { 0, -1 }, { 1, -1 }, { 2, -1 }, { 3, -1 },
                                   { 0, 1 },  { 0, 3 },  { 1, 3 },  { 2, 3 } };
    for (int k = 0; k < 2; k++)
      if (tab[sw][k] >= 0)
        comps[n++] = tab[sw][k];
  } else {
    static const int tab[5][4] = {
      { 0, 1, 2, -1 }, { 0, 1, 3, -1 }, { 0, 2, 3, -1 }, { 1, 2, 3, -1 }, { 0, 1, 2, 3 }
    };
    if (sw > 4)
      sw = 4;
    for (int k = 0; k < 4; k++)
      if (tab[sw][k] >= 0)
        comps[n++] = tab[sw][k];
  }
  if (fp16) {
    if (n > 0)
      setr(c, da,
           n > 1 ? T("packHalf2x16(vec2(%s.%c,%s.%c))", v, "xyzw"[comps[0]], v, "xyzw"[comps[1]])
                 : T("packHalf2x16(vec2(%s.%c,0.0))", v, "xyzw"[comps[0]]));
    if (n > 2)
      setr(c, db,
           n > 3 ? T("packHalf2x16(vec2(%s.%c,%s.%c))", v, "xyzw"[comps[2]], v, "xyzw"[comps[3]])
                 : T("packHalf2x16(vec2(%s.%c,0.0))", v, "xyzw"[comps[2]]));
    return;
  }
  for (int k = 0; k < n; k++) {
    u32 r = k < 2 ? da + k : db + (k - 2);
    if (k < 2 && da == 255)
      continue;
    if (k >= 2 && db == 255)
      continue;
    setrf(c, r, T("%s.%c", v, "xyzw"[comps[k]]));
  }
}
