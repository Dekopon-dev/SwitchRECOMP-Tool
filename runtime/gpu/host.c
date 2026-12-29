/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* reads the commands that the game submits: each channel has its own state, and each method goes to the
   engine of its subchannel */
#include "gpu.h"
#include "gpu_gl.h"

#define WAIT_TIMEOUT_NS 2000000000ull /* so a wrong value can't stop a channel for good */
#define CHANNELS_MAX 64

static struct {
  PMutex lock;
  GpuChannel* channels[CHANNELS_MAX];
  int count;
} g_host;

/* ============================================================ methods of the host */
static int is_acquired(u32 operation, u32 value, u32 payload) {
  switch (operation) {
    case MHOST_SEMAPHORED_OPERATION_ACQUIRE:
      return value == payload;
    case MHOST_SEMAPHORED_OPERATION_ACQ_GEQ:
      return (i32)(value - payload) >= 0;
    default: /* ACQ_AND */
      return (value & payload) != 0;
  }
}

static void acquire_semaphore(u64 address, u32 operation, u32 payload) {
  gpu_gl_before_syncwait();
  u64 end = plat_ns() + WAIT_TIMEOUT_NS;
  u32 tries = 0, value;
  while (!is_acquired(operation, value = gmem_r32(address), payload)) {
    if (plat_ns() > end) {
      WARN("gpu: semaphore %llx waits for %x (has %x)\n", (unsigned long long)address, payload, value);
      return;
    }
    plat_backoff(&tries);
  }
}

static void run_semaphore(const u32* regs, u32 command) {
  u64 address =
      (u64)FIELD(MHOST_SEMAPHOREA_OFFSET_UPPER, regs[MHOST_SEMAPHOREA]) << 32 | regs[MHOST_SEMAPHOREB];
  u32 payload = regs[MHOST_SEMAPHOREC];
  u32 operation = FIELD(MHOST_SEMAPHORED_OPERATION, command);
  LOG_FIRST(24, "gpu: channel semaphore op %u at %llx payload %x (word %x, now %x)\n", operation,
            (unsigned long long)address, payload, command, gmem_r32(address));
  switch (operation) {
    case MHOST_SEMAPHORED_OPERATION_REDUCTION:
      semaphore_reduce(address, FIELD(MHOST_SEMAPHORED_REDUCTION, command), payload,
                       FIELD(MHOST_SEMAPHORED_FORMAT, command) == MHOST_SEMAPHORED_FORMAT_SIGNED);
      break;
    case MHOST_SEMAPHORED_OPERATION_RELEASE:
      semaphore_release(address, payload,
                        FIELD(MHOST_SEMAPHORED_RELEASE_SIZE, command) == MHOST_SEMAPHORED_RELEASE_SIZE_4BYTE);
      break;
    case MHOST_SEMAPHORED_OPERATION_ACQUIRE:
    case MHOST_SEMAPHORED_OPERATION_ACQ_GEQ:
    case MHOST_SEMAPHORED_OPERATION_ACQ_AND:
      acquire_semaphore(address, operation, payload);
      break;
  }
}

static void run_syncpoint(u32 payload, u32 command) {
  u32 id = FIELD(MHOST_SYNCPOINTB_SYNCPT_INDEX, command);
  if (FIELD(MHOST_SYNCPOINTB_OPERATION, command) == MHOST_SYNCPOINTB_OPERATION_INCR) {
    gpu_gl_stream_incr(id);
  } else {
    gpu_gl_before_syncwait();
    syncpt_wait(id, payload, WAIT_TIMEOUT_NS);
  }
}

static void host_method(GpuChannel* ch, u32 subchannel, u32 method, u32 value) {
  ch->host[method] = value;
  switch (method) {
    case MHOST_SET_OBJECT:
      ch->classes[subchannel] = FIELD(MHOST_SET_OBJECT_NVCLASS, value);
      break;
    case MHOST_SEMAPHORED:
      run_semaphore(ch->host, value);
      break;
    case MHOST_SYNCPOINTB:
      run_syncpoint(ch->host[MHOST_SYNCPOINTA], value);
      break;
  }
}

/* ============================================================ the engines */
static const u32 g_default_classes[] = { MAXWELL_B, MAXWELL_COMPUTE_B, KEPLER_INLINE_TO_MEMORY_B,
                                         FERMI_TWOD_A, MAXWELL_DMA_COPY_A };

static int is_known_class(u32 class) {
  for (int i = 0; i < ARRAY_LEN(g_default_classes); i++)
    if (g_default_classes[i] == class)
      return 1;
  return 0;
}

static void call_method(GpuChannel* ch, u32 subchannel, u32 method, u32 value, int is_last) {
  if (method < ARRAY_LEN(ch->host)) {
    r3d_pending_flush();
    host_method(ch, subchannel, method, value);
    return;
  }
  u32 class = ch->classes[subchannel];
  if (!is_known_class(class))
    class = subchannel < ARRAY_LEN(g_default_classes) ? g_default_classes[subchannel] : 0;
  if (class != MAXWELL_B)
    r3d_pending_flush();
  switch (class) {
    case MAXWELL_B:
      maxwell3d_method(ch, method, value, is_last);
      break;
    case MAXWELL_COMPUTE_B:
      compute_method(ch, method, value, is_last);
      break;
    case KEPLER_INLINE_TO_MEMORY_B:
      kepler_i2m_method(ch, method, value);
      break;
    case FERMI_TWOD_A:
      fermi2d_method(ch, method, value);
      break;
    case MAXWELL_DMA_COPY_A:
      dma_method(ch, method, value);
      break;
  }
}

/* ============================================================ command headers */
/* the method of the nth data word */
static u32 batch_method(const MethodBatch* b, u32 n) {
  switch (b->operation) {
    case MHOST_DMA_SEC_OP_INC_METHOD:
      return b->method + n;
    case MHOST_DMA_SEC_OP_ONE_INC:
      return b->method + (n ? 1 : 0);
    default:
      return b->method;
  }
}

/* returns how many words it took. it can end before the batch does, and the next entry of the gpfifo has the
 * rest */
static u32 run_batch(GpuChannel* ch, const u32* words, u32 count) {
  MethodBatch* b = &ch->batch;
  u32 used = 0;
  while (b->done < b->count && used < count) {
    u32 method = batch_method(b, b->done++);
    call_method(ch, b->subchannel, method, words[used++], b->done == b->count);
  }
  if (b->done < b->count)
    LOG_FIRST(6,
              "gpu: method batch continues in the next GPFIFO entry (sub %u method %x mode %u, %u of %u "
              "words done)\n",
              b->subchannel, b->method, b->operation, b->done, b->count);
  return used;
}

static void log_odd_header(const GpuChannel* ch, const u32* words, u32 count, u32 at) {
  static int times;
  if (times++ >= 6)
    return;
  LOG("gpu: odd command header %08x (mode %u) at word %u of %u in channel %u; words around:", words[at],
      FIELD(MHOST_DMA_SEC_OP, words[at]), at, count, ch->id);
  for (u32 i = at > 4 ? at - 4 : 0; i < at + 7 && i < count; i++)
    LOG(" %s%08x", i == at ? "*" : "", words[i]);
  LOG("\n");
}

static void run_header(GpuChannel* ch, const u32* words, u32 count, u32 at) {
  u32 header = words[at], operation = FIELD(MHOST_DMA_SEC_OP, header);
  u32 subchannel = FIELD(MHOST_DMA_METHOD_SUBCHANNEL, header),
      method = FIELD(MHOST_DMA_METHOD_ADDRESS, header);
  switch (operation) {
    case MHOST_DMA_SEC_OP_INC_METHOD:
    case MHOST_DMA_SEC_OP_NON_INC_METHOD:
    case MHOST_DMA_SEC_OP_ONE_INC:
      ch->batch = (MethodBatch){ operation, subchannel, method, FIELD(MHOST_DMA_METHOD_COUNT, header), 0 };
      break;
    case MHOST_DMA_SEC_OP_IMMD_DATA_METHOD:
      call_method(ch, subchannel, method, FIELD(MHOST_DMA_IMMD_DATA, header), 1);
      break;
    default: /* no data goes with these */
      if (header)
        log_odd_header(ch, words, count, at);
  }
}

static void run_pushbuffer(GpuChannel* ch, const u32* words, u32 count) {
  u32 at = run_batch(ch, words, count);
  while (at < count) {
    run_header(ch, words, count, at++);
    at += run_batch(ch, words + at, count - at);
  }
}

/* ============================================================ channels */
/* what the registers have at the start, for the ones that games count on and never write */
static void reset_registers(GpuChannel* ch) {
  memcpy(ch->classes, g_default_classes, sizeof g_default_classes);
  ch->r3d[M3D_SET_ALPHA_TO_COVERAGE_DITHER_CONTROL] =
      1; /* the OpenGL renderer writes srgb while it has a 1 */
  ch->r3d[M3D_SET_GLOBAL_RENDER_ENABLE_C] = M3D_SET_GLOBAL_RENDER_ENABLE_C_MODE_TRUE;
  ch->r3d[M3D_SET_RENDER_ENABLE_C] = M3D_SET_RENDER_ENABLE_C_MODE_TRUE;
  for (int i = 0; i < 8;
       i++) /* all the colors. the game boy advance games of nintendo switch online don't set it */
    ch->r3d[M3D_SET_CT_WRITE(i)] = 0x1111;
}

static GpuChannel* get_channel(u32 id) {
  for (int i = 0; i < g_host.count; i++)
    if (g_host.channels[i]->id == id)
      return g_host.channels[i];
  if (g_host.count == CHANNELS_MAX) {
    LOG_FIRST(1, "gpu: more than 64 channels, sharing the last one\n");
    return g_host.channels[CHANNELS_MAX - 1];
  }
  GpuChannel* ch = calloc(1, sizeof *ch);
  ch->id = id;
  reset_registers(ch);
  g_host.channels[g_host.count++] = ch;
  return ch;
}

/* ============================================================ submits */
#define ENTRY_ADDRESS(entry) ((entry) & 0xFFFFFFFFFCull) /* GP_ENTRY0_GET and GP_ENTRY1_GET_HI */
#define ENTRY_WORDS(entry) FIELD(MHOST_GP_ENTRY1_LENGTH, (u32)((entry) >> 32))

static void run_entry(GpuChannel* ch, u64 entry) {
  u64 address = ENTRY_ADDRESS(entry);
  u32 count = ENTRY_WORDS(entry);
  u64 size = (u64)count * sizeof(u32);
  if (!count)
    return;
  u32* words = (u32*)gmem_ptr(address, size);
  if (words) {
    run_pushbuffer(ch, words, count);
    return;
  }
  words = malloc(size);
  gmem_read(address, words, size);
  run_pushbuffer(ch, words, count);
  free(words);
}

void gpu_submit_now(u64* entries, u32 n, u32 channel) {
  pm_lock(&g_host.lock);
  GpuChannel* ch = get_channel(channel);
  for (u32 i = 0; i < n; i++)
    run_entry(ch, entries[i]);
  r3d_pending_flush();
  pm_unlock(&g_host.lock);
}

volatile u64 g_gpu_submits;

/* the OpenGL renderer runs them on its thread */
void gpu_submit(u64* entries, u32 n, u32 channel, u32 increments, u32 wait_id, u32 wait_value) {
  g_gpu_submits++;
  if (gpu_async_submit(entries, n, channel, increments, wait_id, wait_value))
    return;
  if (wait_id != ~0u)
    syncpt_wait(wait_id, wait_value, WAIT_TIMEOUT_NS);
  gpu_submit_now(entries, n, channel);
  for (u32 i = 0; i < increments; i++)
    syncpt_incr(channel);
}

void gpu_init(void) {
  pm_init(&g_host.lock);
}
