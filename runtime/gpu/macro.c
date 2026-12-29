/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the macro engine, which runs the little programs that the driver uploads. a call to one of them ends in
   methods for the 3D engine. envytools has the instructions (envydis/macro.c), and their names here come from
   there */
#include "gpu.h"

enum { /* bits 0 to 2 */
  MACRO_ALU,
  MACRO_ADD_IMMEDIATE,
  MACRO_EXTRINSRT, /* a field of one register into another one */
  MACRO_EXTRSHL_REGISTER, /* a field shifted by the instruction, with its place in a register */
  MACRO_EXTRSHL_IMMEDIATE, /* and the other way around */
  MACRO_READ,
  MACRO_BRANCH = 7,
};

enum { /* bits 17 to 21 of MACRO_ALU */
  ALU_ADD,
  ALU_ADC,
  ALU_SUB,
  ALU_SBB,
  ALU_XOR = 8,
  ALU_OR,
  ALU_AND,
  ALU_ANDN,
  ALU_NAND,
};

/* bits 4 to 6, what happens with the result. parm gets the next parameter, maddr sets the method and send
 * calls it */
enum {
  DST_PARM_IGN,
  DST_MOV,
  DST_MADDR,
  DST_PARM_SEND,
  DST_SEND,
  DST_PARM_MADDR,
  DST_PARMSEND_MADDR,
  DST_MADDRSEND
};

#define INSTRUCTION_KIND 2 : 0
#define INSTRUCTION_DST_OPERATION 6 : 4
#define INSTRUCTION_BRANCH_IF_NOT_ZERO 4 : 4
#define INSTRUCTION_BRANCH_ANNUL 5 : 5
#define INSTRUCTION_EXIT 7 : 7
#define INSTRUCTION_DST 10 : 8
#define INSTRUCTION_SRC_A 13 : 11
#define INSTRUCTION_SRC_B 16 : 14
#define INSTRUCTION_ALU_OPERATION 21 : 17
#define INSTRUCTION_FIELD_SRC 21 : 17
#define INSTRUCTION_FIELD_SIZE 26 : 22
#define INSTRUCTION_FIELD_DST 31 : 27
#define INSTRUCTION_IMMEDIATE(word) ((i32)(word) >> 14)

#define METHOD_MASK 0xFFF
#define METHOD_ADDRESS 11 : 0
#define METHOD_INCREMENT 17 : 12
#define INSTRUCTIONS_MAX 5000000 /* of one call */

typedef struct {
  GpuChannel* ch;
  u32 index;
  const u32* params;
  u32 param_count, next_param;
  u32 pc; /* in words */
  int has_delayed_branch;
  u32 branch_target;
  u32 regs[8]; /* the first one is always 0 */
  u32 carry;
  u32 method, increment;
} Macro;

static u32 next_param(Macro* m) {
  return m->next_param < m->param_count ? m->params[m->next_param++] : 0;
}

static void set_reg(Macro* m, u32 reg, u32 value) {
  if (reg)
    m->regs[reg] = value;
}

static void set_method(Macro* m, u32 value) {
  m->method = FIELD(METHOD_ADDRESS, value);
  m->increment = FIELD(METHOD_INCREMENT, value);
}

static void send(Macro* m, u32 value) {
  maxwell3d_method(m->ch, m->method, value, 1);
  m->method = (m->method + m->increment) & METHOD_MASK;
}

static void store_result(Macro* m, u32 word, u32 result) {
  u32 dst = FIELD(INSTRUCTION_DST, word);
  switch (FIELD(INSTRUCTION_DST_OPERATION, word)) {
    case DST_PARM_IGN:
      set_reg(m, dst, next_param(m));
      break;
    case DST_MOV:
      set_reg(m, dst, result);
      break;
    case DST_MADDR:
      set_reg(m, dst, result);
      set_method(m, result);
      break;
    case DST_PARM_SEND:
      set_reg(m, dst, next_param(m));
      send(m, result);
      break;
    case DST_SEND:
      set_reg(m, dst, result);
      send(m, result);
      break;
    case DST_PARM_MADDR:
      set_reg(m, dst, next_param(m));
      set_method(m, result);
      break;
    case DST_PARMSEND_MADDR:
      set_reg(m, dst, result);
      set_method(m, result);
      send(m, next_param(m));
      break;
    case DST_MADDRSEND:
      set_reg(m, dst, result);
      set_method(m, result);
      send(m, m->increment);
      break;
  }
}

/* the code of the macro that has the problem and where each one starts */
static void log_macros(const Macro* m) {
  const MacroState* macros = &m->ch->macros;
  u32 start = macros->start[m->index % MACRO_COUNT];
  LOG("mme: macro %u starts at word %x (upload pointer %x); code from there:", m->index, start,
      macros->code_pointer);
  for (u32 i = 0; i < 64; i++) {
    if (i % 8 == 0)
      LOG("\n  %04x:", start + i);
    LOG(" %08x", macros->code[(start + i) % MACRO_CODE_SIZE]);
  }
  LOG("\n  macro start table:");
  for (u32 i = 0; i < 0x80; i++)
    LOG("%s %x", i % 16 ? "" : "\n   ", macros->start[i]);
  LOG("\n");
}

static u32 run_alu(Macro* m, u32 operation, u32 a, u32 b) {
  static int is_logged;
  u64 result;
  switch (operation) {
    case ALU_ADD:
    case ALU_ADC:
      result = (u64)a + b + (operation == ALU_ADC ? m->carry : 0);
      m->carry = (u32)(result >> 32);
      return (u32)result;
    case ALU_SUB:
    case ALU_SBB:
      result = (u64)a - b - (operation == ALU_SBB && !m->carry);
      m->carry = !(result >> 32); /* set when there was no borrow */
      return (u32)result;
    case ALU_XOR:
      return a ^ b;
    case ALU_OR:
      return a | b;
    case ALU_AND:
      return a & b;
    case ALU_ANDN:
      return a & ~b;
    case ALU_NAND:
      return ~(a & b);
  }
  LOG_FIRST(8, "mme: alu %u (not a Maxwell ALU operation) in macro %u at pc %x\n", operation, m->index,
            (m->pc - 1) * 4);
  if (!is_logged)
    log_macros(m);
  is_logged = 1;
  return 0;
}

static u32 field_mask(u32 word) {
  return (1u << FIELD(INSTRUCTION_FIELD_SIZE, word)) - 1;
}

static u32 run_operation(Macro* m, u32 word) {
  u32 a = m->regs[FIELD(INSTRUCTION_SRC_A, word)], b = m->regs[FIELD(INSTRUCTION_SRC_B, word)];
  u32 mask = field_mask(word), src = FIELD(INSTRUCTION_FIELD_SRC, word),
      dst = FIELD(INSTRUCTION_FIELD_DST, word);
  u32 immediate = (u32)INSTRUCTION_IMMEDIATE(word);
  switch (FIELD(INSTRUCTION_KIND, word)) {
    case MACRO_ALU:
      return run_alu(m, FIELD(INSTRUCTION_ALU_OPERATION, word), a, b);
    case MACRO_ADD_IMMEDIATE:
      return a + immediate;
    case MACRO_EXTRINSRT:
      return (a & ~(mask << dst)) | (b >> src & mask) << dst;
    case MACRO_EXTRSHL_REGISTER:
      return (b >> (a & 31) & mask) << dst;
    case MACRO_EXTRSHL_IMMEDIATE:
      return (b >> src & mask) << (a & 31);
    default: /* MACRO_READ */
      return m->ch->r3d[(a + immediate) & METHOD_MASK];
  }
}

static int step(Macro* m);

/* the instruction after a branch runs too, unless it says annul */
static void branch(Macro* m, u32 word, u32 pc) {
  u32 value = m->regs[FIELD(INSTRUCTION_SRC_A, word)], target = pc + (u32)INSTRUCTION_IMMEDIATE(word);
  if ((value != 0) != FIELD(INSTRUCTION_BRANCH_IF_NOT_ZERO, word))
    return;
  if (FIELD(INSTRUCTION_BRANCH_ANNUL, word)) {
    m->pc = target;
    return;
  }
  m->has_delayed_branch = 1;
  m->branch_target = target;
  step(m);
}

/* 1 when it was the last one of the macro */
static int step(Macro* m) {
  u32 pc = m->pc, word = m->ch->macros.code[pc % MACRO_CODE_SIZE];
  m->pc = m->has_delayed_branch ? m->branch_target : pc + 1;
  m->has_delayed_branch = 0;
  switch (FIELD(INSTRUCTION_KIND, word)) {
    case MACRO_BRANCH:
      branch(m, word, pc);
      return 0;
    case 6:
      WARN("mme: op 6\n");
      break;
    default:
      store_result(m, word, run_operation(m, word));
  }
  return FIELD(INSTRUCTION_EXIT, word);
}

/* exit takes effect after one more instruction */
void macro_run(GpuChannel* ch, u32 index, const u32* params, u32 count) {
  Macro m = { .ch = ch,
              .index = index,
              .params = params,
              .param_count = count,
              .next_param = 1,
              .pc = ch->macros.start[index % MACRO_COUNT],
              .regs = { 0, count ? params[0] : 0 } };
  for (int i = 0; i < INSTRUCTIONS_MAX; i++) {
    if (step(&m)) {
      step(&m);
      return;
    }
  }
}
