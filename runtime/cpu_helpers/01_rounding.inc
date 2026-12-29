/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of cpu_helpers.c, which includes the parts in order: one translation unit, so statics are shared */
/* =============================================================== rounding */
static f64 fabs_(f64 x) {
  u64 b;
  memcpy(&b, &x, 8);
  b &= ~(1ull << 63);
  memcpy(&x, &b, 8);
  return x;
}

static int isnan64(f64 x) {
  return x != x;
}

static int isnan32(f32 x) {
  return x != x;
}

static f64 trunc_(f64 x) {
  if (!(fabs_(x) < 4503599627370496.0))
    return x;
  f64 r = (f64)(i64)x;
  if (r == 0 && x < 0)
    return -0.0;
  return r;
}

static f64 floor_(f64 x) {
  f64 t = trunc_(x);
  if (t > x)
    t -= 1.0;
  if (t == 0 && x < 0)
    return x == 0 ? x : -0.0;
  return t;
}

static f64 ceil_(f64 x) {
  f64 t = trunc_(x);
  if (t < x)
    t += 1.0;
  if (t == 0 && x < 0)
    return -0.0;
  return t;
}

static f64 rne_(f64 x) {
  if (!(fabs_(x) < 4503599627370496.0))
    return x;
  f64 t = floor_(x), d = x - t;
  f64 r;
  if (d > 0.5)
    r = t + 1;
  else if (d < 0.5)
    r = t;
  else
    r = (((i64)t) & 1) ? t + 1 : t;
  if (r == 0 && (x < 0 || (x == 0 && 1 / x < 0)))
    return -0.0;
  return r;
}

static f64 rna_(f64 x) {
  if (!(fabs_(x) < 4503599627370496.0))
    return x;
  f64 t = trunc_(x);
  if (fabs_(x - t) >= 0.5)
    t += x < 0 ? -1.0 : 1.0;
  if (t == 0 && x < 0)
    return -0.0;
  return t;
}

f64 fp_round(f64 x, int rm) {
  if (x == 0)
    return x;
  switch (rm) {
    case 0:
      return rne_(x);
    case 1:
      return ceil_(x);
    case 2:
      return floor_(x);
    case 3:
      return trunc_(x);
    default:
      return rna_(x);
  }
}

f32 fp_round32(f32 x, int rm) {
  return (f32)fp_round((f64)x, rm);
}

f32 fp_frintx32(f32 x) {
  return (f32)rne_(x);
}

f64 fp_frintx64(f64 x) {
  return rne_(x);
}

i64 fcvt_s64(f64 x, int rm) {
  if (isnan64(x))
    return 0;
  x = fp_round(x, rm);
  if (x >= 9223372036854775808.0)
    return 0x7FFFFFFFFFFFFFFFll;
  if (x < -9223372036854775808.0)
    return (i64)0x8000000000000000ull;
  return (i64)x;
}

u64 fcvt_u64(f64 x, int rm) {
  if (isnan64(x))
    return 0;
  x = fp_round(x, rm);
  if (x >= 18446744073709551616.0)
    return ~0ull;
  if (x <= 0)
    return 0;
  if (x >= 9223372036854775808.0)
    return (u64)(i64)(x - 9223372036854775808.0) + 0x8000000000000000ull;
  return (u64)(i64)x;
}

i32 fcvt_s32(f64 x, int rm) {
  if (isnan64(x))
    return 0;
  x = fp_round(x, rm);
  if (x >= 2147483648.0)
    return 0x7FFFFFFF;
  if (x < -2147483648.0)
    return (i32)0x80000000u;
  return (i32)x;
}

u32 fcvt_u32(f64 x, int rm) {
  if (isnan64(x))
    return 0;
  x = fp_round(x, rm);
  if (x >= 4294967296.0)
    return 0xFFFFFFFFu;
  if (x <= 0)
    return 0;
  return (u32)(i64)x;
}
