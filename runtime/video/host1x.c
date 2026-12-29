/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the channels of nvdec and vic. a submit has command buffers with words for host1x, which write the methods
   of the engine. the engine's job runs right there, before the ioctl returns */
#include "video.h"
#include "nv_ioctls.h"

enum { /* host1x_class of the linux driver */
  HOST1X_CLASS_HOST1X = 0x01,
  HOST1X_CLASS_VIC = 0x5D,
  HOST1X_CLASS_NVDEC = 0xF0,
};

enum { /* bits 28 to 31 of a word */
  HOST1X_OPCODE_SETCLASS = 0,
  HOST1X_OPCODE_INCR = 1,
  HOST1X_OPCODE_NONINCR = 2,
  HOST1X_OPCODE_MASK = 3,
  HOST1X_OPCODE_IMM = 4,
};

enum { /* registers of the engine that take a method, in words: NV_THI_METHOD0 and 1 */
  THI_METHOD0 = 0x40 / 4,
  THI_METHOD1 = 0x44 / 4,
};
#define ENGINE_EXECUTE 0x300 /* the same one in both */

typedef struct {
  int is_vic;
  u32 syncpt;
  u32 method; /* byte offset */
  Methods methods;
} Channel;

/* ============================================================ command words */
typedef struct {
  const u32* word;
  const u32* end;
  u32 class_id;
} Commands;

static void write_method(Channel* ch, u32 value) {
  if (ch->method < METHODS_SIZE)
    ch->methods.value[ch->method / 4] = value;
  if (ch->method != ENGINE_EXECUTE)
    return;
  if (ch->is_vic)
    vic_execute(&ch->methods);
  else
    nvdec_execute(&ch->methods);
}

static void write_register(Channel* ch, u32 class_id, u32 reg, u32 value) {
  if (class_id == HOST1X_CLASS_HOST1X)
    return; /* waits and syncpoint increments. the submit lists those increments too */
  if (reg == THI_METHOD0)
    ch->method = value * 4;
  else if (reg == THI_METHOD1)
    write_method(ch, value);
}

/* a value for each bit of the mask */
static void write_masked(Channel* ch, Commands* c, u32 reg, u32 mask) {
  for (; mask && c->word < c->end; mask >>= 1, reg++)
    if (mask & 1)
      write_register(ch, c->class_id, reg, *c->word++);
}

static void write_run(Channel* ch, Commands* c, u32 reg, u32 count, int step) {
  for (; count && c->word < c->end; count--, reg += step)
    write_register(ch, c->class_id, reg, *c->word++);
}

/* 0 when the rest can't be read */
static int run_command(Channel* ch, Commands* c) {
  u32 word = *c->word++, reg = word >> 16 & 0xFFF, low = word & 0xFFFF;
  switch (word >> 28) {
    case HOST1X_OPCODE_SETCLASS:
      c->class_id = word >> 6 & 0x3FF;
      write_masked(ch, c, reg, word & 0x3F);
      return 1;
    case HOST1X_OPCODE_INCR:
      write_run(ch, c, reg, low, 1);
      return 1;
    case HOST1X_OPCODE_NONINCR:
      write_run(ch, c, reg, low, 0);
      return 1;
    case HOST1X_OPCODE_MASK:
      write_masked(ch, c, reg, low);
      return 1;
    case HOST1X_OPCODE_IMM:
      write_register(ch, c->class_id, reg, low);
      return 1;
  }
  LOG_FIRST(6, "video: host1x opcode %u not handled (word %08x)\n", word >> 28, word);
  return 0;
}

/* ============================================================ SUBMIT */
#define CMDBUF_WORDS_MAX 0x100000
#define SYNCPT_INCRS_MAX 64

static void run_command_buffer(Channel* ch, const nvhost_cmdbuf* b) {
  u64 address = nvmap_addr(b->mem);
  if (!address)
    address = nvmap_addr_by_id(b->mem);
  if (!address || !b->words || b->words > CMDBUF_WORDS_MAX)
    return;
  const u32* words = (const u32*)GP(address + b->offset);
  Commands c = { words, words + b->words, ch->is_vic ? HOST1X_CLASS_VIC : HOST1X_CLASS_NVDEC };
  while (c.word < c.end && run_command(ch, &c))
    ;
}

static u32 submit(Channel* ch, u8* args, u32 size) {
  nvhost_submit_args a;
  memcpy(&a, args, sizeof a);
  /* in 64 bits, so that counts from a game can't wrap around and pass the check */
  u64 cmdbufs = sizeof a;
  u64 incrs = cmdbufs + (u64)a.num_cmdbufs * sizeof(nvhost_cmdbuf) +
              (u64)a.num_relocs * (sizeof(nvhost_reloc) + sizeof(nvhost_reloc_shift));
  u64 fences = incrs + (u64)a.num_syncpt_incrs * sizeof(nvhost_syncpt_incr);
  if (fences > size)
    return 1;
  for (u32 i = 0; i < a.num_cmdbufs; i++) {
    nvhost_cmdbuf b;
    memcpy(&b, args + cmdbufs + i * sizeof b, sizeof b);
    run_command_buffer(ch, &b);
  }
  for (u32 i = 0; i < a.num_syncpt_incrs; i++) {
    nvhost_syncpt_incr incr;
    memcpy(&incr, args + incrs + i * sizeof incr, sizeof incr);
    u32 id = incr.syncpt_id ? incr.syncpt_id : ch->syncpt;
    for (u32 k = 0; k < incr.syncpt_incrs && k < SYNCPT_INCRS_MAX; k++)
      syncpt_incr(id);
    u32 value = syncpt_read(id);
    if (i < a.num_fences && fences + (i + 1) * sizeof value <= size)
      memcpy(args + fences + i * sizeof value, &value, sizeof value);
  }
  LOG_FIRST(
      3, "video: %s submit: %u command buffers, %u relocs, %u syncpoint increments, %u fences (%u bytes)\n",
      ch->is_vic ? "vic" : "nvdec", a.num_cmdbufs, a.num_relocs, a.num_syncpt_incrs, a.num_fences, size);
  return 0;
}

/* ============================================================ the other ioctls */
static void map_buffers(u8* args, u32 size) {
  nvhost_map_cmd_buffer_args a;
  memcpy(&a, args, sizeof a);
  for (u32 i = 0; i < a.num_maps; i++) {
    u32 offset = (u32)sizeof a + i * (u32)sizeof(nvhost_map_cmd_buffer_entry);
    nvhost_map_cmd_buffer_entry entry;
    if (offset + sizeof entry > size)
      break;
    memcpy(&entry, args + offset, sizeof entry);
    entry.iova = iova_map(entry.handle);
    memcpy(args + offset, &entry, sizeof entry);
  }
}

static void answer_param(u8* args, u32 value) {
  memcpy(args + offsetof(nvhost_get_param_args, value), &value, sizeof value);
}

static u32 channel_ioctl(Channel* ch, u32 cmd, u8* args, u32 size) {
  u32 type = cmd >> 8 & 0xFF;
  if (type == NVGPU_IOCTL_CHANNEL_TYPE)
    return 0; /* SET_NVMAP_FD */
  if (type == NVHOST_IOCTL_TYPE)
    switch (cmd & 0xFF) {
      case NVHOST_IOCTL_CHANNEL_SUBMIT:
        return submit(ch, args, size);
      case NVHOST_IOCTL_CHANNEL_GET_SYNCPOINT:
        answer_param(args, ch->syncpt);
        return 0;
      case NVHOST_IOCTL_CHANNEL_GET_WAITBASE:
        answer_param(args, 0);
        return 0;
      case NVHOST_IOCTL_CHANNEL_MAP_CMD_BUFFER:
        map_buffers(args, size);
        return 0;
      case NVHOST_IOCTL_CHANNEL_SET_SUBMIT_TIMEOUT:
      case NVHOST_IOCTL_CHANNEL_UNMAP_CMD_BUFFER: /* the address stays valid */
        return 0;
    }
  LOG_FIRST(8, "video: %s ioctl %08x not handled\n", ch->is_vic ? "vic" : "nvdec", cmd);
  return 0;
}

static PMutex g_lock;

void video_lock(void) {
  pm_lock(&g_lock);
}

void video_unlock(void) {
  pm_unlock(&g_lock);
}

void host1x_init(void) {
  pm_init(&g_lock);
}

/* the syncpoints come from the same allocator as the gpu's, so they're low numbers like on the console.
   NVIDIA's video library has a table with an entry per syncpoint and reads past its end with a high one: with
   id 185 super mario odyssey crashed in NvRmStreamBegin on its first vic job, and past 191 kirby star allies
   did in NvRmStreamFlush */
u32 host1x_ioctl(int is_vic, u32 cmd, u8* args, u32 size) {
  static Channel channels[2];
  Channel* ch = &channels[is_vic != 0];
  video_lock();
  ch->is_vic = is_vic;
  if (!ch->syncpt)
    ch->syncpt = syncpt_alloc();
  u32 error = channel_ioctl(ch, cmd, args, size);
  video_unlock();
  return error;
}
