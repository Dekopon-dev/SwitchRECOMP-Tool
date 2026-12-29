/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of cpu_helpers.c, which includes the parts in order: one translation unit, so statics are shared */
/* ================================================================ min/max */
f32 fp_max32(f32 a, f32 b) {
  if (isnan32(a))
    return a + a;
  if (isnan32(b))
    return b + b;
  if (a == 0 && b == 0) {
    u32 x, y;
    memcpy(&x, &a, 4);
    memcpy(&y, &b, 4);
    return (x & y) >> 31 ? a : (x >> 31 ? b : a);
  }
  return a > b ? a : b;
}

f32 fp_min32(f32 a, f32 b) {
  if (isnan32(a))
    return a + a;
  if (isnan32(b))
    return b + b;
  if (a == 0 && b == 0) {
    u32 x, y;
    memcpy(&x, &a, 4);
    memcpy(&y, &b, 4);
    return (x | y) >> 31 ? (x >> 31 ? a : b) : a;
  }
  return a < b ? a : b;
}

f64 fp_max64(f64 a, f64 b) {
  if (isnan64(a))
    return a + a;
  if (isnan64(b))
    return b + b;
  if (a == 0 && b == 0) {
    u64 x, y;
    memcpy(&x, &a, 8);
    memcpy(&y, &b, 8);
    return (x & y) >> 63 ? a : (x >> 63 ? b : a);
  }
  return a > b ? a : b;
}

f64 fp_min64(f64 a, f64 b) {
  if (isnan64(a))
    return a + a;
  if (isnan64(b))
    return b + b;
  if (a == 0 && b == 0) {
    u64 x, y;
    memcpy(&x, &a, 8);
    memcpy(&y, &b, 8);
    return (x | y) >> 63 ? (x >> 63 ? a : b) : a;
  }
  return a < b ? a : b;
}

static int qnan32(f32 a) {
  u32 x;
  memcpy(&x, &a, 4);
  return isnan32(a) && (x & 0x00400000);
}

static int qnan64(f64 a) {
  u64 x;
  memcpy(&x, &a, 8);
  return isnan64(a) && (x & 0x0008000000000000ull);
}

f32 fp_maxnm32(f32 a, f32 b) {
  if (qnan32(a) && !isnan32(b))
    return b;
  if (qnan32(b) && !isnan32(a))
    return a;
  return fp_max32(a, b);
}

f32 fp_minnm32(f32 a, f32 b) {
  if (qnan32(a) && !isnan32(b))
    return b;
  if (qnan32(b) && !isnan32(a))
    return a;
  return fp_min32(a, b);
}

f64 fp_maxnm64(f64 a, f64 b) {
  if (qnan64(a) && !isnan64(b))
    return b;
  if (qnan64(b) && !isnan64(a))
    return a;
  return fp_max64(a, b);
}

f64 fp_minnm64(f64 a, f64 b) {
  if (qnan64(a) && !isnan64(b))
    return b;
  if (qnan64(b) && !isnan64(a))
    return a;
  return fp_min64(a, b);
}

f32 fp_nan32(f32 r, f32 a, f32 b) {
  (void)a;
  (void)b;
  return r;
}

f64 fp_nan64(f64 r, f64 a, f64 b) {
  (void)a;
  (void)b;
  return r;
}

f32 fp_abd32(f32 a, f32 b) {
  f32 d = a - b;
  return d < 0 ? -d : d;
}

void fp_cmp64(CPU* c, f64 a, f64 b) {
  if (isnan64(a) || isnan64(b))
    set_nzcv(c, 3);
  else if (a == b)
    set_nzcv(c, 6);
  else if (a < b)
    set_nzcv(c, 8);
  else
    set_nzcv(c, 2);
}

void fp_cmp32(CPU* c, f32 a, f32 b) {
  fp_cmp64(c, a, b);
}

/* sqrt: one Newton step on top of the hw estimate */
#if defined(__TINYC__)
f64 fp_sqrt64(f64 x) {
  if (isnan64(x) || x == 0)
    return x;
  if (x < 0) {
    u64 n = 0x7FF8000000000000ull;
    f64 r;
    memcpy(&r, &n, 8);
    return r;
  }
  /* hw sqrtsd is correctly rounded, tcc's assembler just has no mnemonic for it */
  f64 r;
  __asm__ __volatile__("movq %1, %%xmm0\n\t.byte 0xF2,0x0F,0x51,0xC0\n\tmovq %%xmm0, %0"
                       : "=m"(r)
                       : "m"(x)
                       : "memory");
  return r;
}
#else
f64 fp_sqrt64(f64 x) {
  if (x < 0) {
    u64 n = 0x7FF8000000000000ull;
    memcpy(&x, &n, 8);
    return x;
  }
  return __builtin_sqrt(x);
}
#endif

f32 fp_sqrt32(f32 x) {
  if (x < 0) {
    u32 n = 0x7FC00000u;
    memcpy(&x, &n, 4);
    return x;
  }
  return (f32)fp_sqrt64((f64)x);
}

#if defined(__FMA__) && !defined(__TINYC__)
f32 fp_fma32(f32 a, f32 b, f32 c) {
  return __builtin_fmaf(a, b, c);
}

f64 fp_fma64(f64 a, f64 b, f64 c) {
  return __builtin_fma(a, b, c);
}
#else
f32 fp_fma32(f32 a, f32 b, f32 c) {
  return (f32)((f64)a * (f64)b + (f64)c);
} /* product is exact in double */

f64 fp_fma64(f64 a, f64 b, f64 c) {
  return a * b + c;
}
#endif

f32 fp_mulx32(f32 a, f32 b) {
  u32 x, y;
  memcpy(&x, &a, 4);
  memcpy(&y, &b, 4);
  if ((!(x << 1) && (y << 1) == 0xFF000000u) || (!(y << 1) && (x << 1) == 0xFF000000u))
    return ((x ^ y) >> 31) ? -2.0f : 2.0f;
  return a * b;
}

f64 fp_mulx64(f64 a, f64 b) {
  u64 x, y;
  memcpy(&x, &a, 8);
  memcpy(&y, &b, 8);
  if ((!(x << 1) && (y << 1) == 0xFFE0000000000000ull) || (!(y << 1) && (x << 1) == 0xFFE0000000000000ull))
    return ((x ^ y) >> 63) ? -2.0 : 2.0;
  return a * b;
}

/* ---- recip estimates, straight from the ARM ARM (RecipEstimate / RecipSqrtEstimate) ---- */
static u32 recip_est(u32 a) { /* a in [256,511] */
  a = a * 2 + 1;
  u32 b = (1u << 19) / a;
  return (b + 1) >> 1;
}

static u32 rsqrt_est(u32 a) { /* a in [128,511] */
  if (a < 256)
    a = a * 2 + 1;
  else {
    a = (a >> 1) << 1;
    a = (a + 1) * 2;
  }
  u32 b = 512;
  while (a * (b + 1) * (b + 1) < (1u << 28))
    b++;
  return (b + 1) >> 1;
}

/* FPRecipEstimate / FPRSqrtEstimate, f32 and f64, assumes RN and no FZ */
static u64 recpe_bits(u64 op, int N) {
  int eb = N == 64 ? 11 : 8, fbits = N == 64 ? 52 : 23;
  u64 s = op >> (N - 1) << (N - 1);
  int e = (int)((op >> fbits) & ((1u << eb) - 1));
  u64 f = op & ((1ull << fbits) - 1);
  u64 emax = (1u << eb) - 1;
  if (e == (int)emax && f)
    return op | (1ull << (fbits - 1)); /* NaN -> quiet */
  if (e == (int)emax)
    return s; /* inf -> 0 */
  if (e == 0 && f == 0)
    return s | (emax << fbits); /* 0 -> inf */
  u64 fr = N == 64 ? f : f << 29; /* 52 bits */
  if (e == 0 && !(fr >> 50))
    return s | (emax << fbits); /* overflow -> inf (RN) */
  if (e == 0) {
    if (!(fr & (1ull << 51))) {
      e = -1;
      fr = (fr << 2) & ((1ull << 52) - 1);
    } else
      fr = (fr << 1) & ((1ull << 52) - 1);
  }
  u32 sc = (u32)(256 + (fr >> 44));
  u32 est = recip_est(sc);
  int re = (N == 64 ? 2045 : 253) - e;
  u64 rf = (u64)(est & 0xFF) << 44;
  if (re == 0)
    rf = (1ull << 51) | (rf >> 1);
  else if (re == -1) {
    rf = (1ull << 50) | (rf >> 2);
    re = 0;
  }
  return s | ((u64)re << fbits) | (N == 64 ? rf : rf >> 29);
}

static u64 rsqrte_bits(u64 op, int N) {
  int eb = N == 64 ? 11 : 8, fbits = N == 64 ? 52 : 23;
  u64 s = op >> (N - 1);
  int e = (int)((op >> fbits) & ((1u << eb) - 1));
  u64 f = op & ((1ull << fbits) - 1);
  u64 emax = (1u << eb) - 1;
  if (e == (int)emax && f)
    return op | (1ull << (fbits - 1));
  if (e == 0 && f == 0)
    return (s << (N - 1)) | (emax << fbits);
  if (s)
    return (emax << fbits) | (1ull << (fbits - 1)); /* default NaN */
  if (e == (int)emax)
    return 0;
  u64 fr = N == 64 ? f : f << 29;
  if (e == 0) {
    while (!(fr & (1ull << 51))) {
      fr <<= 1;
      e--;
    }
    fr = (fr << 1) & ((1ull << 52) - 1);
  }
  u32 sc = !(e & 1) ? (u32)(256 + (fr >> 44)) : (u32)(128 + (fr >> 45));
  u32 est = rsqrt_est(sc);
  int re = ((N == 64 ? 3068 : 380) - e) / 2;
  return ((u64)re << fbits) | ((u64)(est & 0xFF) << (fbits - 8));
}

f32 fp_recpe32(f32 x) {
  u32 b;
  memcpy(&b, &x, 4);
  b = (u32)recpe_bits(b, 32);
  memcpy(&x, &b, 4);
  return x;
}

f64 fp_recpe64(f64 x) {
  u64 b;
  memcpy(&b, &x, 8);
  b = recpe_bits(b, 64);
  memcpy(&x, &b, 8);
  return x;
}

f32 fp_rsqrte32(f32 x) {
  u32 b;
  memcpy(&b, &x, 4);
  b = (u32)rsqrte_bits(b, 32);
  memcpy(&x, &b, 4);
  return x;
}

f64 fp_rsqrte64(f64 x) {
  u64 b;
  memcpy(&b, &x, 8);
  b = rsqrte_bits(b, 64);
  memcpy(&x, &b, 8);
  return x;
}

f32 fp_recps32(f32 a, f32 b) {
  if ((a == 0 && (b > 3.4e38f || b < -3.4e38f)) || (b == 0 && (a > 3.4e38f || a < -3.4e38f)))
    return 2.0f;
  return (f32)(2.0 - (f64)a * (f64)b);
}

f64 fp_recps64(f64 a, f64 b) {
  if ((a == 0 && (b > 1.7e308 || b < -1.7e308)) || (b == 0 && (a > 1.7e308 || a < -1.7e308)))
    return 2.0;
  return 2.0 - a * b;
}

f32 fp_rsqrts32(f32 a, f32 b) {
  if ((a == 0 && (b > 3.4e38f || b < -3.4e38f)) || (b == 0 && (a > 3.4e38f || a < -3.4e38f)))
    return 1.5f;
  return (f32)((3.0 - (f64)a * (f64)b) * 0.5);
}

f64 fp_rsqrts64(f64 a, f64 b) {
  if ((a == 0 && (b > 1.7e308 || b < -1.7e308)) || (b == 0 && (a > 1.7e308 || a < -1.7e308)))
    return 1.5;
  return (3.0 - a * b) / 2.0;
}

u32 urecpe32(u32 x) {
  if (!(x & 0x80000000u))
    return 0xFFFFFFFFu;
  return (recip_est(x >> 23) | 0x100) << 23;
}

u32 ursqrte32(u32 x) {
  if (!(x & 0xC0000000u))
    return 0xFFFFFFFFu;
  return (rsqrt_est(x >> 23) | 0x100) << 23;
}

/* ---- half precision ---- */
u16 f32_to_f16(f32 x) {
  u32 b;
  memcpy(&b, &x, 4);
  u32 s = (b >> 16) & 0x8000;
  int e = (int)((b >> 23) & 0xFF) - 127 + 15;
  u32 m = b & 0x7FFFFF;
  if (((b >> 23) & 0xFF) == 0xFF)
    return (u16)(s | 0x7C00 | (m ? 0x200 | (m >> 13) : 0));
  if (e >= 31)
    return (u16)(s | 0x7C00);
  if (e <= 0) {
    if (e < -10)
      return (u16)s;
    m |= 0x800000;
    u32 sh = (u32)(14 - e);
    u32 r = m >> sh, rem = m & ((1u << sh) - 1), half = 1u << (sh - 1);
    if (rem > half || (rem == half && (r & 1)))
      r++;
    return (u16)(s | r);
  }
  u32 r = ((u32)e << 10) | (m >> 13);
  u32 rem = m & 0x1FFF;
  if (rem > 0x1000 || (rem == 0x1000 && (r & 1)))
    r++;
  return (u16)(s | r);
}

f32 f16_to_f32(u16 h) {
  u32 s = (u32)(h & 0x8000) << 16;
  int e = (h >> 10) & 0x1F;
  u32 m = h & 0x3FF, r;
  if (e == 0x1F)
    r = s | 0x7F800000 | (m << 13);
  else if (e == 0) {
    if (!m)
      r = s;
    else {
      e = 1;
      while (!(m & 0x400)) {
        m <<= 1;
        e--;
      }
      m &= 0x3FF;
      r = s | ((u32)(e - 15 + 127) << 23) | (m << 13);
    }
  } else
    r = s | ((u32)(e - 15 + 127) << 23) | (m << 13);
  f32 f;
  memcpy(&f, &r, 4);
  return f;
}

u16 f64_to_f16(f64 x) {
  u64 b;
  memcpy(&b, &x, 8);
  u32 s = (u32)(b >> 48) & 0x8000;
  int E = (int)((b >> 52) & 0x7FF), e = E - 1023 + 15;
  u64 m = b & 0xFFFFFFFFFFFFFull;
  if (E == 0x7FF)
    return (u16)(s | 0x7C00 | (m ? 0x200 | (u32)(m >> 42) : 0));
  if (e >= 31)
    return (u16)(s | 0x7C00);
  if (e <= 0) {
    if (e < -10)
      return (u16)s;
    m |= 1ull << 52;
    u32 sh = (u32)(43 - e);
    u64 r = m >> sh, rem = m & ((1ull << sh) - 1), half = 1ull << (sh - 1);
    if (rem > half || (rem == half && (r & 1)))
      r++;
    return (u16)(s | r);
  }
  u64 r = ((u64)e << 10) | (m >> 42), rem = m & ((1ull << 42) - 1);
  if (rem > (1ull << 41) || (rem == (1ull << 41) && (r & 1)))
    r++;
  return (u16)(s | r);
}

/* ================================================================ integer */
u64 swr_decode_bitmask(u32 N, u32 imms, u32 immr, u32 ds) {
  u32 v = (N << 6) | (~imms & 0x3F);
  int len = -1;
  for (int i = 6; i >= 0; i--)
    if (v & (1u << i)) {
      len = i;
      break;
    }
  if (len < 1)
    return 0;
  u32 esize = 1u << len, levels = esize - 1;
  u32 S = imms & levels, R = immr & levels;
  if (S == levels)
    return 0;
  u64 welem = bmask(S + 1);
  if (R)
    welem = ((welem >> R) | (welem << (esize - R))) & bmask(esize);
  u64 r = 0;
  for (u32 i = 0; i < ds; i += esize)
    r |= welem << i;
  return ds == 32 ? (u32)r : r;
}

u32 swr_crc32(u32 acc, u64 val, int bytes, int castagnoli) {
  u32 poly = castagnoli ? 0x82F63B78u : 0xEDB88320u;
  for (int i = 0; i < bytes; i++) {
    acc ^= (u8)(val >> (i * 8));
    for (int k = 0; k < 8; k++)
      acc = (acc >> 1) ^ ((acc & 1) ? poly : 0);
  }
  return acc;
}

#if defined(__TINYC__)
/* tcc has no __atomic but it does have inline asm. exclusives need a real lock cmpxchg here because the
   kernel side touches the same words (mutex/condvar) with real atomics, and a CAS done with a spinlock isn't
   atomic against that */
u32 swr_cas64(u64* p, u64 o, u64 n) {
  u64 prev = o;
  __asm__ __volatile__("lock; cmpxchgq %2,%1" : "+a"(prev), "+m"(*p) : "r"(n) : "memory", "cc");
  return prev == o;
}

u32 swr_cas32(u32* p, u32 o, u32 n) {
  u32 prev = o;
  __asm__ __volatile__("lock; cmpxchgl %2,%1" : "+a"(prev), "+m"(*p) : "r"(n) : "memory", "cc");
  return prev == o;
}

u32 swr_cas16(u16* p, u16 o, u16 n) {
  u16 prev = o;
  __asm__ __volatile__("lock; cmpxchgw %2,%1" : "+a"(prev), "+m"(*p) : "r"(n) : "memory", "cc");
  return prev == o;
}

u32 swr_cas8(u8* p, u8 o, u8 n) {
  u8 prev = o;
  __asm__ __volatile__("lock; cmpxchgb %2,%1" : "+a"(prev), "+m"(*p) : "q"(n) : "memory", "cc");
  return prev == o;
}

/* cmpxchg16b clobbers rbx (and the asm uses rdi), tcc won't save them so the asm does it */
u32 swr_cas128(u64* p, u64 o0, u64 o1, u64 n0, u64 n1) {
  u64 a[5];
  u64 r;
  a[0] = (u64)p;
  a[1] = o0;
  a[2] = o1;
  a[3] = n0;
  a[4] = n1;
  if (((u64)p) & 15) {
    u32 ok = swr_cas64(p, o0, n0);
    if (ok && !swr_cas64(p + 1, o1, n1)) {
      swr_cas64(p, n0, o0);
      ok = 0;
    }
    return ok;
  } /* unaligned, shouldn't happen */
  __asm__ __volatile__("push %%rbx\n\t"
                       "push %%rdi\n\t"
                       "movq 8(%%rsi),%%rax\n\t"
                       "movq 16(%%rsi),%%rdx\n\t"
                       "movq 24(%%rsi),%%rbx\n\t"
                       "movq 32(%%rsi),%%rcx\n\t"
                       "movq (%%rsi),%%rdi\n\t"
                       "lock; cmpxchg16b (%%rdi)\n\t"
                       "sete %%al\n\t"
                       "movzbq %%al,%%rax\n\t"
                       "pop %%rdi\n\t"
                       "pop %%rbx"
                       : "=a"(r)
                       : "S"(a)
                       : "rcx", "rdx", "memory", "cc");
  return (u32)r;
}

#if defined(_WIN32)
#include <windows.h>
static volatile LONG g_fz;
void swr_fence(void) {
  InterlockedExchange(&g_fz, 0);
} /* xchg is a full barrier on x86 (no __faststorefence in tcc) */
#else
void swr_fence(void) {
  __asm__ __volatile__("mfence" : : : "memory");
}
#endif
#else
u32 swr_cas128(u64* p, u64 o0, u64 o1, u64 n0, u64 n1) {
#if defined(__x86_64__) && defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16)
  unsigned __int128 o = ((unsigned __int128)o1 << 64) | o0, n = ((unsigned __int128)n1 << 64) | n0;
  return __sync_bool_compare_and_swap((unsigned __int128*)p, o, n);
#else
  /* no cmpxchg16b: CAS the low half, compare the high half */
  if (__atomic_load_n(&p[1], __ATOMIC_SEQ_CST) != o1)
    return 0;
  if (!swr_cas64(&p[0], o0, n0))
    return 0;
  __atomic_store_n(&p[1], n1, __ATOMIC_SEQ_CST);
  return 1;
#endif
}
#endif

/* ================================================================ system */
#define SYSREG(op0, op1, crn, crm, op2)                                                                      \
  ((((op0) & 1) << 14) | ((op1) << 11) | ((crn) << 7) | ((crm) << 3) | (op2))

u64 swr_mrs(CPU* c, u32 r) {
  switch (r) {
    case SYSREG(3, 3, 13, 0, 2):
      return c->tpidr;
    case SYSREG(3, 3, 13, 0, 3):
      return c->tpidrro;
    case SYSREG(3, 3, 4, 2, 0):
      return get_nzcv(c);
    case SYSREG(3, 3, 4, 4, 0):
      return c->fpcr;
    case SYSREG(3, 3, 4, 4, 1):
      return c->fpsr;
    case SYSREG(3, 3, 14, 0, 0):
      return 19200000;
    case SYSREG(3, 3, 14, 0, 1):
    case SYSREG(3, 3, 14, 0, 2):
      return c->rt->ticks();
    case SYSREG(3, 3, 0, 0, 7):
      return 4; /* DCZID = 64 bytes */
    case SYSREG(3, 3, 0, 0, 1):
      return 0x8444C004u; /* CTR_EL0 (A57) */
    case SYSREG(3, 0, 0, 0, 0):
      return 0x411FD071u; /* MIDR */
    case SYSREG(3, 0, 0, 0, 5):
      return 0x80000000u; /* MPIDR */
    default:
      return 0;
  }
}

void swr_msr(CPU* c, u32 r, u64 v) {
  switch (r) {
    case SYSREG(3, 3, 13, 0, 2):
      c->tpidr = v;
      break;
    case SYSREG(3, 3, 4, 2, 0):
      set_nzcv(c, (u32)(v >> 28));
      break;
    case SYSREG(3, 3, 4, 4, 0):
      c->fpcr = (u32)v;
      if (c->rt->fpcr_changed)
        c->rt->fpcr_changed(c);
      break;
    case SYSREG(3, 3, 4, 4, 1):
      c->fpsr = (u32)v;
      break;
    default:
      break;
  }
}
