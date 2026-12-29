/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* audout:u, PCM16 straight from the game's buffers to the pc's output. playback runs on its own deadlines, a
   block of 5 ms at a time. the game owns a buffer until all of it played */
#include "services.h"
#include "audio.h"
#include <math.h>

#define MAX_BUFFERS 32
#define MAX_BUFFER_BYTES (64ull << 20)
#define MAX_CATCH_UP_BLOCKS 200 /* 1 s */
#define MAX_VOLUME 16
#define CLOCK_STACK (256 * 1024)
#define CLOCK_PERIOD_NS 2500000
#define STATUS_LOG_NS 5000000000ull
#define DEVICE_NAME "DeviceOut"

typedef struct {
  u64 tag; /* the game's name for it */
  u64 address, frames;
} QueuedBuffer;

typedef struct AudioOut {
  struct AudioOut* next;
  KEvent* released_event;
  int started;
  u32 channels; /* 2 or 6 */
  float volume;
  QueuedBuffer queue[MAX_BUFFERS]; /* oldest first */
  int queued;
  u64 released[MAX_BUFFERS]; /* tags that played, for GetReleasedAudioOutBuffers */
  int nreleased;
  u64 cursor; /* frames into the first buffer */
  u64 deadline; /* of the next block, 0 when nothing plays */
  u64 played; /* frames */
  /* for the log */
  float peak;
  u32 unreadable;
  u64 last_log;
} AudioOut;

static AudioOut* g_outputs;
static PMutex g_lock; /* the list and everything in it */

/* ============================================================ playback */
static void release_first(AudioOut* a) {
  a->released[a->nreleased++] = a->queue[0].tag;
  a->queued--;
  a->cursor = 0;
  memmove(a->queue, a->queue + 1, a->queued * sizeof *a->queue);
}

static void keep_peak(AudioOut* a, const float* samples, unsigned count) {
  for (unsigned i = 0; i < count; i++)
    if (fabsf(samples[i]) > a->peak)
      a->peak = fabsf(samples[i]);
}

/* fills up to a block from the queue. *released says whether a buffer finished */
static unsigned read_block(AudioOut* a, float* pcm, int* released) {
  unsigned used = 0;
  while (used < SWR_AUDIO_FRAMES && a->queued && a->nreleased < MAX_BUFFERS) {
    const QueuedBuffer* b = &a->queue[0];
    u64 left = b->frames - a->cursor;
    unsigned room = SWR_AUDIO_FRAMES - used, frames = left > room ? room : (unsigned)left;
    float* out = pcm + used * 2;
    u64 address = b->address + a->cursor * a->channels * sizeof(i16);
    if (!swr_audio_read_pcm16(address, frames, a->channels, a->volume, out))
      a->unreadable++;
    keep_peak(a, out, frames * 2);
    used += frames;
    a->cursor += frames;
    a->played += frames;
    if (a->cursor == b->frames) {
      release_first(a);
      *released = 1;
    }
  }
  return used;
}

/* plays what's due. returns whether a buffer went back to the game */
static int advance(AudioOut* a, u64 now) {
  int released = 0;
  if (!a->started || !a->queued)
    return 0;
  if (!a->deadline)
    a->deadline = now + SWR_AUDIO_BLOCK_NS;
  for (int i = 0; i < MAX_CATCH_UP_BLOCKS && a->queued && now >= a->deadline; i++) {
    float pcm[SWR_AUDIO_FRAMES * 2] = { 0 };
    if (!read_block(a, pcm, &released))
      break;
    swr_audio_submit_at(pcm, SWR_AUDIO_FRAMES, a->deadline);
    a->deadline = a->queued ? a->deadline + SWR_AUDIO_BLOCK_NS : 0;
  }
  return released;
}

static void log_status(AudioOut* a, u64 now) {
  if (a->last_log && now - a->last_log < STATUS_LOG_NS)
    return;
  a->last_log = now;
  LOG("audout: state=%s queued=%d released=%d played=%llu peak=%.5f unreadable=%u volume=%.3f\n",
      a->started ? "started" : "stopped", a->queued, a->nreleased, (unsigned long long)a->played,
      (double)a->peak, a->unreadable, (double)a->volume);
  a->peak = 0;
}

/* runs from its own clock and from the frontend's loop, which covers for the clock when its thread can't
 * start */
void swr_audout_tick(void) {
  u64 now = guest_ns();
  pm_lock(&g_lock);
  for (AudioOut* a = g_outputs; a; a = a->next) {
    if (advance(a, now))
      kevent_signal(a->released_event);
    log_status(a, now);
  }
  pm_unlock(&g_lock);
}

static void playback_clock(void* arg) {
  (void)arg;
  for (;;) {
    swr_audout_tick();
    plat_sleep_ns(CLOCK_PERIOD_NS);
  }
}

/* ============================================================ IAudioOut */
/* AudioOutBuffer of libnx. next and data_offset belong to the game's side of the SDK and can hold anything */
typedef struct {
  u64 next, buffer, buffer_size, data_size, data_offset;
} AudioOutBuffer;

static void start_deadline(AudioOut* a) {
  if (a->started && a->queued && !a->deadline)
    a->deadline = guest_ns() + SWR_AUDIO_BLOCK_NS;
}

static void log_buffer(const AudioOut* a, const QueuedBuffer* b, u64 bytes) {
  static int logged;
  if (logged >= 6)
    return;
  logged++;
  LOG("audout: playing PCM16 %u channels, %llu frames (%llu us), tag=%llx data=%llx bytes=%llu\n",
      a->channels, (unsigned long long)b->frames, (unsigned long long)(b->frames * 1000000 / SWR_AUDIO_RATE),
      (unsigned long long)b->tag, (unsigned long long)b->address, (unsigned long long)bytes);
}

static int append_buffer(AudioOut* a, IpcCtx* c) {
  u64 size;
  const AudioOutBuffer* in = input_buffer(c, 0, &size);
  AudioOutBuffer b = { 0 };
  if (in && size >= offsetof(AudioOutBuffer, data_offset))
    memcpy(&b, in, offsetof(AudioOutBuffer, data_offset));
  if (a->queued == MAX_BUFFERS)
    return AUDIO_RESULT_BUFFER_COUNT_REACHED;
  u64 frames = b.data_size / (sizeof(i16) * a->channels);
  if (!b.buffer || !frames || b.data_size > b.buffer_size || b.data_size > MAX_BUFFER_BYTES ||
      b.buffer >= AS_SIZE || b.data_size > AS_SIZE - b.buffer)
    return AUDIO_RESULT_INSUFFICIENT_BUFFER;
  QueuedBuffer* q = &a->queue[a->queued++];
  *q = (QueuedBuffer){ .tag = in64(c, 0), .address = b.buffer, .frames = frames };
  log_buffer(a, q, b.data_size);
  start_deadline(a);
  return 0;
}

static void get_released_buffers(AudioOut* a, IpcCtx* c) {
  if (advance(a, guest_ns()))
    kevent_signal(a->released_event);
  u64 size;
  u64* tags = output_buffer(c, 0, &size);
  int count = 0;
  if (tags) {
    u32 room = (u32)(size / sizeof *tags);
    /* the SDK looks at the first tag even when the count is 0, and an old one there breaks its next append */
    if (room)
      tags[0] = 0;
    count = (u32)a->nreleased < room ? a->nreleased : (int)room;
    memcpy(tags, a->released, count * sizeof *tags);
    a->nreleased -= count;
    memmove(a->released, a->released + count, a->nreleased * sizeof *a->released);
  }
  out32(c, (u32)count);
}

static int contains_buffer(const AudioOut* a, u64 tag) {
  for (int i = 0; i < a->queued; i++)
    if (a->queue[i].tag == tag)
      return 1;
  return 0;
}

/* gives every buffer back right away. returns whether there was any */
static int flush_buffers(AudioOut* a) {
  int any = a->queued > 0;
  while (a->queued && a->nreleased < MAX_BUFFERS)
    release_first(a);
  a->deadline = 0;
  if (any)
    kevent_signal(a->released_event);
  return any;
}

static float valid_volume(float v) {
  return isfinite(v) && v > 0 ? (v > MAX_VOLUME ? MAX_VOLUME : v) : 0;
}

static int audio_out_locked(AudioOut* a, IpcCtx* c) {
  switch (c->cmd) {
    case IAudioOut_GetAudioOutState:
      out32(c, a->started ? AUDIO_STARTED : AUDIO_STOPPED);
      return 0;
    case IAudioOut_Start:
      LOG("audout: START (%d buffers)\n", a->queued);
      a->started = 1;
      start_deadline(a);
      return 0;
    case IAudioOut_Stop:
      LOG("audout: STOP\n");
      a->started = 0;
      a->deadline = 0;
      return 0;
    case IAudioOut_AppendAudioOutBuffer:
    case IAudioOut_AppendAudioOutBufferAuto:
      return append_buffer(a, c);
    case IAudioOut_RegisterBufferEvent:
      out_event(c, a->released_event);
      return 0;
    case IAudioOut_GetReleasedAudioOutBuffers:
    case IAudioOut_GetReleasedAudioOutBuffersAuto:
      get_released_buffers(a, c);
      return 0;
    case IAudioOut_ContainsAudioOutBuffer:
      out8(c, (u8)contains_buffer(a, in64(c, 0)));
      return 0;
    case IAudioOut_GetAudioOutBufferCount:
      out32(c, (u32)a->queued);
      return 0;
    case IAudioOut_GetAudioOutPlayedSampleCount:
      out64(c, a->played);
      return 0;
    case IAudioOut_FlushAudioOutBuffers:
      out8(c, (u8)flush_buffers(a));
      return 0;
    case IAudioOut_SetAudioOutVolume:
      a->volume = valid_volume(in_float(c, 0));
      return 0;
    case IAudioOut_GetAudioOutVolume:
      out_float(c, a->volume);
      return 0;
  }
  return 0;
}

static void log_first_calls(const AudioOut* a, u32 cmd) {
  static u8 seen[IAudioOut_GetAudioOutVolume + 1];
  if (cmd < sizeof seen && seen[cmd] < 2) {
    seen[cmd]++;
    LOG("audout: command %u queued=%d started=%d\n", cmd, a->queued, a->started);
  }
}

static int audio_out(SvcObj* o, IpcCtx* c) {
  AudioOut* a = o->data;
  pm_lock(&g_lock);
  log_first_calls(a, c->cmd);
  int result = audio_out_locked(a, c);
  pm_unlock(&g_lock);
  return result;
}

static void audio_out_destroy(SvcObj* o) {
  AudioOut* a = o->data;
  pm_lock(&g_lock);
  AudioOut** p = &g_outputs;
  while (*p && *p != a)
    p = &(*p)->next;
  if (*p)
    *p = a->next;
  pm_unlock(&g_lock);
  kobj_unref(&a->released_event->o);
}

/* ============================================================ audout:u */
typedef struct {
  u32 sample_rate;
  u16 channel_count, reserved;
} AudioOutParameter;

typedef struct {
  u32 sample_rate, channel_count, sample_format, state;
} AudioOutParameterInternal;

/* the channel count goes back the way the game asked for it, 0 means stereo. unicorn overlord's sound library
   asserts that GetAudioOutChannelCount says what it wanted */
static void open_audio_out(IpcCtx* c) {
  AudioOutParameter want;
  memcpy(&want, c->raw, sizeof want);
  u64 size;
  if (output_buffer(c, 0, &size) && size >= sizeof DEVICE_NAME)
    fill_output(c, 0, DEVICE_NAME, sizeof DEVICE_NAME);

  SvcObj* o = svcobj_new("IAudioOut", audio_out, sizeof(AudioOut));
  AudioOut* a = o->data;
  o->destroy = audio_out_destroy;
  a->released_event = permanent_event("audout buffers");
  a->channels = want.channel_count > 2 ? 6 : 2;
  a->volume = 1;
  pm_lock(&g_lock);
  a->next = g_outputs;
  g_outputs = a;
  pm_unlock(&g_lock);

  AudioOutParameterInternal got = { SWR_AUDIO_RATE, a->channels, PCM_FORMAT_INT16, AUDIO_STOPPED };
  outbytes(c, &got, sizeof got);
  out_obj(c, o);
}

static int audio_out_manager(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IAudioOutManager_ListAudioOuts:
    case IAudioOutManager_ListAudioOutsAuto:
      fill_output(c, 0, DEVICE_NAME, sizeof DEVICE_NAME);
      out32(c, 1);
      return 0;
    case IAudioOutManager_OpenAudioOut:
    case IAudioOutManager_OpenAudioOutAuto:
      open_audio_out(c);
      return 0;
  }
  return empty_ok(o, c);
}

static SvcObj* new_audio_out_manager(void) {
  return svcobj_new("audout:u", audio_out_manager, 0);
}

void audio_out_init(void) {
  static const ServiceEntry list[] = { { "audout:u", new_audio_out_manager },
                                       { "audin:u", new_audio_out_manager } };
  REGISTER_SERVICES(list);
  pm_init(&g_lock);
  if (plat_thread(playback_clock, NULL, CLOCK_STACK))
    WARN("audout: timer thread unavailable, using frontend playback pump\n");
}
