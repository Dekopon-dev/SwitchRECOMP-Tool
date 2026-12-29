/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of shader.c, which includes the parts in order: one translation unit, so statics are shared */
/* ============================================================ text */
typedef struct {
  char* p;
  size_t n, cap;
} Sb;

static void sb_put(Sb* s, const char* t) {
  size_t l = strlen(t);
  if (s->n + l + 1 > s->cap) {
    s->cap = (s->cap + l + 1) * 2;
    s->p = realloc(s->p, s->cap);
  }
  memcpy(s->p + s->n, t, l + 1);
  s->n += l;
}

static void sb_f(Sb* s, const char* f, ...) {
  char tmp[2048];
  va_list ap;
  va_start(ap, f);
  vsnprintf(tmp, sizeof tmp, f, ap);
  va_end(ap);
  sb_put(s, tmp);
}

/* scratch string ring for building expressions */
static __thread char ring[64][384];
static __thread int ringi;

static char* T(const char* f, ...) {
  char* r = ring[ringi++ & 63];
  va_list ap;
  va_start(ap, f);
  vsnprintf(r, 384, f, ap);
  va_end(ap);
  return r;
}
