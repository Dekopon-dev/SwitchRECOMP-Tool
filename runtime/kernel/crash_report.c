/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the .log report when the game crashes or calls svcBreak: registers, callers, code and what the registers
   point at */
#include "kernel_int.h"

#define LOWEST_POINTER 0x10000 /* below this a register holds a number, not an address */
#define BACKTRACE_MAX 24
#define CALLERS_WITH_CODE 8
#define CALLS_BEFORE_LR 0x40
#define FIRST_RESERVED_REGISTER 29 /* fp, lr and sp are printed on their own */

static void dump_backtrace(CPU* c) {
  WARN("  pc=%llx lr=%llx sp=%llx fp=%llx\n", (unsigned long long)c->pc, (unsigned long long)c->x[30],
       (unsigned long long)c->x[31], (unsigned long long)c->x[29]);
  /* PLT stubs leave the address of the GOT entry in x16 */
  u64 got = c->x[16];
  MemBlock b;
  int got_ok =
      guest_block(got, &b) && got >= LOWEST_POINTER && got < AS_SIZE - 8 && got + 8 <= b.addr + b.size;
  WARN("  pc%s  lr%s  x16->%s  x17%s\n", guest_symbol(c->pc), guest_symbol(c->x[30]),
       got_ok ? guest_symbol(gr64(got)) : "", guest_symbol(c->x[17]));
  u64 lr[BACKTRACE_MAX];
  int n = guest_callers(c->x[29], lr, BACKTRACE_MAX);
  for (int i = 0; i < n; i++)
    WARN("   #%d %llx%s\n", i, (unsigned long long)lr[i], guest_symbol(lr[i]));
}

static void dump_code_at_return(u64 lr) {
  MemBlock b;
  mem_query(lr, &b);
  if (b.state != MS_FREE && lr > 0x100)
    warn_code_rows(lr - 0xC0, lr + CODE_ROW_BYTES);
}

/* a bad pointer usually comes back from one of the functions called just before lr */
static void dump_last_callees(u64 lr) {
  MemBlock b;
  mem_query(lr, &b);
  if (b.state == MS_FREE || !(b.perm & PERM_X) || lr <= 0x100)
    return;
  int shown = 0;
  for (u64 a = lr - CALLS_BEFORE_LR; a < lr && shown < 4; a += 4) {
    u64 target;
    if (a < b.addr || !guest_call_target(a, &target))
      continue;
    shown++;
    WARN("  calls %llx (from %llx):\n", (unsigned long long)target, (unsigned long long)a);
    log_code_around(target + 0x180);
  }
}

static int valid_object(u64 a) {
  return a >= LOWEST_POINTER && a < AS_SIZE - 64 && !(a & 7);
}

static void dump_vtable_symbols(u64 vtable) {
  char line[1200];
  int n = 0;
  for (int i = 0; i < 8 && n <= 1000; i++) {
    const char* s = guest_symbol(gr64(vtable + i * 8));
    if (s[0])
      n += snprintf(line + n, sizeof line - n, " [%d]%s", i, s);
  }
  if (n)
    WARN("    vtable:%s\n", line);
}

static void dump_object(int reg, u64 a) {
  MemBlock b;
  if (!valid_object(a) || !guest_block(a, &b))
    return;
  WARN("  mem x%d %llx: %llx %llx %llx %llx\n", reg, (unsigned long long)a, (unsigned long long)gr64(a),
       (unsigned long long)gr64(a + 8), (unsigned long long)gr64(a + 16), (unsigned long long)gr64(a + 24));
  u64 v = gr64(a);
  if (!valid_object(v) || !guest_block(v, &b))
    return;
  dump_vtable_symbols(v);
  WARN("    -> %llx: %llx %llx %llx %llx %llx %llx %llx %llx\n", (unsigned long long)v,
       (unsigned long long)gr64(v), (unsigned long long)gr64(v + 8), (unsigned long long)gr64(v + 16),
       (unsigned long long)gr64(v + 24), (unsigned long long)gr64(v + 32), (unsigned long long)gr64(v + 40),
       (unsigned long long)gr64(v + 48), (unsigned long long)gr64(v + 56));
}

/* the check that failed before an abort usually sits around one of the last SVCs */
static void dump_svc_callers(void) {
  u64 lr[4];
  int n = svc_log_callers(lr, 4);
  for (int i = 0; i < n; i++)
    for (u64 row = lr[i] - 0x100; row < lr[i] + 0x100; row += CODE_ROW_BYTES) {
      MemBlock b;
      mem_query(row, &b);
      if (b.state == MS_FREE)
        break;
      warn_code_rows(row, row + CODE_ROW_BYTES);
    }
}

static void dump_caller_code(u64 fp) {
  u64 lr[CALLERS_WITH_CODE];
  int n = guest_callers(fp, lr, CALLERS_WITH_CODE);
  for (int i = 0; i < n; i++) {
    MemBlock b;
    mem_query(lr[i] - 0x60, &b);
    if (b.state != MS_FREE)
      warn_code_rows(lr[i] - 0x140, lr[i] + CODE_ROW_BYTES);
  }
}

void kernel_dump_regs(CPU* c) {
  if (c->pc < GUEST_PAGE_SIZE || getenv("SWR_UNRES"))
    dump_unresolved_imports();
  for (int i = 0; i < 32; i += 4)
    WARN("  x%-2d=%016llx x%-2d=%016llx x%-2d=%016llx x%-2d=%016llx\n", i, (unsigned long long)c->x[i], i + 1,
         (unsigned long long)c->x[i + 1], i + 2, (unsigned long long)c->x[i + 2], i + 3,
         (unsigned long long)c->x[i + 3]);
  dump_backtrace(c);
  u64 lr = c->x[30] & ~3ull;
  dump_code_at_return(lr);
  dump_last_callees(lr);
  for (int r = 0; r < FIRST_RESERVED_REGISTER; r++)
    dump_object(r, c->x[r]);
  WARN("  last SVCs (num args -> result out1, called from):\n");
  svc_log_dump(0);
  WARN("  last IPC calls:\n");
  ipc_log_dump(0);
  dump_svc_callers();
  dump_caller_code(c->x[29]);
}

/* ============================================================ svcBreak */
#define BREAK_DATA_SHOWN 64
#define MESSAGE_SHOWN 200
#define MESSAGE_MIN 4

static void dump_break_data(u64 info, u64 size) {
  if (!info || size < 4 || size >= GUEST_PAGE_SIZE)
    return;
  if (size > BREAK_DATA_SHOWN)
    size = BREAK_DATA_SHOWN;
  WARN("  data: ");
  for (u64 i = 0; i < size; i++)
    WARN("%02x", *(u8*)GP(info + i));
  WARN("\n");
}

/* a register that points at text often has the abort message */
static void dump_text(int reg, u64 a) {
  MemBlock b;
  if (a < LOWEST_POINTER || a >= AS_SIZE - 256 || !guest_block(a, &b))
    return;
  u64 room = b.addr + b.size - a;
  int limit = room < MESSAGE_SHOWN ? (int)room : MESSAGE_SHOWN, n = 0;
  const char* text = (const char*)GP(a);
  while (n < limit && text[n] >= ' ' && text[n] <= '~')
    n++;
  int ends = n == MESSAGE_SHOWN || (n < limit && !text[n]);
  if (n >= MESSAGE_MIN && ends)
    WARN("  x%d -> \"%.*s\"\n", reg, n, text);
}

void break_report(CPU* c, u32 reason, u64 info, u64 size) {
  WARN("\n*** The game called svcBreak (reason=%x, info=%llx size=%llx) ***\n", reason,
       (unsigned long long)info, (unsigned long long)size);
  dump_break_data(info, size);
  kernel_dump_regs(c);
  for (int r = 0; r < 31; r++)
    dump_text(r, c->x[r]);
}
