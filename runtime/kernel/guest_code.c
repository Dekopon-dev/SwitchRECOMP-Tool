/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* looking at the game's memory for reports: symbols, callers, instructions. everything here also runs from
   the crash handler, so nothing may touch memory that isn't committed */
#include "kernel_int.h"
#include "guest_elf.h"

#define MAX_MODULES 16
#define MAX_DYNAMIC_ENTRIES 256
#define MAX_SYMBOLS 2000000
#define MAX_SYMBOL_DISTANCE 0x20000 /* further away than this, the closest symbol says nothing */

int guest_block(u64 addr, MemBlock* b) {
  mem_query(addr, b);
  return b->state != MS_FREE && b->state != MS_INACCESSIBLE;
}

/* ============================================================ the dynamic section of a module */
typedef struct {
  u64 base, symtab, strtab, hash, jmprel, pltrelsz, rela, relasz;
} DynamicInfo;

static int read_dynamic(u32 module, DynamicInfo* d) {
  u64 base = g_mod->mods[module].base;
  MemBlock b;
  if (!base)
    return 0;
  mem_query(base, &b);
  if (b.state == MS_FREE)
    return 0;
  u64 mod0 = base + gr32(base + MOD0_OFFSET_FIELD);
  Mod0Header h;
  memcpy(&h, GP(mod0), sizeof h);
  if (h.magic != MOD0_MAGIC)
    return 0;
  *d = (DynamicInfo){ .base = base };
  const u8* dyn = GP(mod0 + (u64)(i64)h.dynamic_offset);
  for (int i = 0; i < MAX_DYNAMIC_ENTRIES; i++) {
    Elf64Dyn e;
    memcpy(&e, dyn + i * sizeof e, sizeof e);
    switch (e.d_tag) {
      case DT_NULL:
        return d->symtab && d->strtab;
      case DT_SYMTAB:
        d->symtab = e.d_val;
        break;
      case DT_STRTAB:
        d->strtab = e.d_val;
        break;
      case DT_HASH:
        d->hash = e.d_val;
        break;
      case DT_JMPREL:
        d->jmprel = e.d_val;
        break;
      case DT_PLTRELSZ:
        d->pltrelsz = e.d_val;
        break;
      case DT_RELA:
        d->rela = e.d_val;
        break;
      case DT_RELASZ:
        d->relasz = e.d_val;
        break;
    }
  }
  return d->symtab && d->strtab;
}

/* DT_HASH has the count (nchain). without it the string table normally follows the symbols */
static u64 symbol_count(const DynamicInfo* d) {
  u64 n = 0;
  if (d->hash)
    n = gr32(d->base + d->hash + 4);
  else if (d->strtab > d->symtab)
    n = (d->strtab - d->symtab) / sizeof(Elf64Sym);
  return n > MAX_SYMBOLS ? 0 : n;
}

static Elf64Sym read_symbol(const DynamicInfo* d, u64 index) {
  Elf64Sym s;
  memcpy(&s, GP(d->base + d->symtab + index * sizeof s), sizeof s);
  return s;
}

static const char* symbol_name(const DynamicInfo* d, const Elf64Sym* s) {
  return (const char*)GP(d->base + d->strtab + s->st_name);
}

/* ============================================================ exported symbols of every module, by address
 */
typedef struct {
  u64 addr;
  const char* name;
} GuestSymbol;

static GuestSymbol* g_symbols;
static int g_nsymbols;

static int by_address(const void* a, const void* b) {
  u64 x = ((const GuestSymbol*)a)->addr, y = ((const GuestSymbol*)b)->addr;
  return x < y ? -1 : x > y;
}

static void load_module_symbols(u32 module) {
  DynamicInfo d;
  if (!read_dynamic(module, &d))
    return;
  u64 n = symbol_count(&d);
  g_symbols = realloc(g_symbols, (g_nsymbols + n) * sizeof *g_symbols);
  for (u64 i = 1; i < n; i++) {
    Elf64Sym s = read_symbol(&d, i);
    if (s.st_value && s.st_shndx)
      g_symbols[g_nsymbols++] = (GuestSymbol){ d.base + s.st_value, symbol_name(&d, &s) };
  }
}

static void load_symbols(void) {
  static int done;
  if (done)
    return;
  done = 1;
  for (u32 m = 0; m < g_mod->nmods && m < MAX_MODULES; m++)
    load_module_symbols(m);
  if (g_nsymbols)
    qsort(g_symbols, g_nsymbols, sizeof *g_symbols, by_address);
}

void guest_symbols_each(void (*fn)(const char* name, u64 addr)) {
  load_symbols();
  for (int i = 0; i < g_nsymbols; i++)
    fn(g_symbols[i].name, g_symbols[i].addr);
}

static const GuestSymbol* closest_symbol(u64 addr) {
  int lo = 0, hi = g_nsymbols - 1;
  const GuestSymbol* best = NULL;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (g_symbols[mid].addr <= addr) {
      best = &g_symbols[mid];
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  return best && addr - best->addr <= MAX_SYMBOL_DISTANCE ? best : NULL;
}

/* up to four results stay valid at a time, enough for one log line */
const char* guest_symbol(u64 addr) {
  static char text[4][200];
  static int next;
  char* out = text[next++ & 3];
  load_symbols();
  const GuestSymbol* s = closest_symbol(addr);
  if (s)
    snprintf(out, sizeof text[0], " <%.150s+%llx>", s->name, (unsigned long long)(addr - s->addr));
  else
    out[0] = 0;
  return out;
}

/* ============================================================ imports rtld couldn't resolve (left at 0) */
#define UNRESOLVED_SHOWN 80

static int is_linker_symbol(const char* name, const Elf64Sym* s) {
  return name[0] == '_' && name[1] == '_' && ELF64_ST_BIND(s->st_info) == STB_WEAK;
}

static int unresolved_in_table(u32 module, const DynamicInfo* d, u64 table, u64 size, int shown) {
  if (!table)
    return shown;
  for (u64 off = 0; off + sizeof(Elf64Rela) <= size; off += sizeof(Elf64Rela)) {
    Elf64Rela r;
    memcpy(&r, GP(d->base + table + off), sizeof r);
    int is_import =
        r.r_type == R_AARCH64_JUMP_SLOT || r.r_type == R_AARCH64_GLOB_DAT || r.r_type == R_AARCH64_ABS64;
    if (!r.r_sym || !is_import || gr64(d->base + r.r_offset) != 0)
      continue;
    Elf64Sym s = read_symbol(d, r.r_sym);
    const char* name = symbol_name(d, &s);
    if (is_linker_symbol(name, &s))
      continue;
    if (shown++ < UNRESOLVED_SHOWN)
      WARN("  unresolved in %s: %s%s (GOT %llx)\n", g_mod->mods[module].name, name,
           ELF64_ST_BIND(s.st_info) == STB_WEAK ? " [weak]" : "", (unsigned long long)(d->base + r.r_offset));
  }
  return shown;
}

void dump_unresolved_imports(void) {
  int shown = 0;
  for (u32 m = 0; m < g_mod->nmods; m++) {
    DynamicInfo d;
    if (!read_dynamic(m, &d))
      continue;
    shown = unresolved_in_table(m, &d, d.jmprel, d.pltrelsz, shown);
    shown = unresolved_in_table(m, &d, d.rela, d.relasz, shown);
  }
  if (shown)
    WARN("  %d unresolved imports in total\n", shown);
}

/* ============================================================ callers and instructions */
static int valid_frame(u64 fp) {
  MemBlock b;
  return fp >= AS_BASE && fp < AS_SIZE && !(fp & 7) && guest_block(fp, &b);
}

/* a frame record is the caller's frame pointer and the return address */
int guest_callers(u64 fp, u64* lr, int max) {
  int n = 0;
  while (n < max && valid_frame(fp)) {
    lr[n++] = gr64(fp + 8);
    fp = gr64(fp);
  }
  return n;
}

/* BL imm26 */
int guest_call_target(u64 addr, u64* target) {
  u32 ins = gr32(addr);
  if (ins >> 26 != 0x25)
    return 0;
  i64 words = (i32)(ins << 6) >> 6;
  *target = addr + (u64)(words * 4);
  return 1;
}

#define CODE_BEFORE 0x180
#define CODE_WORDS 0x70

/* the instructions around a return address, mostly before it */
void log_code_around(u64 lr) {
  MemBlock b;
  if (!guest_block(lr, &b) || !(b.perm & PERM_R))
    return;
  u64 a = (lr & ~3ull) - CODE_BEFORE;
  if (a < b.addr)
    a = b.addr;
  LOG("    code %llx:", (unsigned long long)a);
  for (int i = 0; i < CODE_WORDS && a + i * 4 < b.addr + b.size; i++)
    LOG("%s%08x", i % 16 == 0 ? "\n     " : " ", gr32(a + i * 4));
  LOG("\n");
}

void warn_code_rows(u64 from, u64 to) {
  for (u64 row = from; row < to; row += CODE_ROW_BYTES) {
    char line[400];
    int n = snprintf(line, sizeof line, "  code %llx:", (unsigned long long)row);
    for (u64 a = row; a < row + CODE_ROW_BYTES; a += 4)
      n += snprintf(line + n, sizeof line - n, " %08x", gr32(a));
    WARN("%s\n", line);
  }
}
