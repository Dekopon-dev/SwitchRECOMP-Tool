/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* audren:u. the game sends its voices, effects and mixes in RequestUpdate and the mixer renders the blocks of
   5 ms that went by since the last one. every renderer shares one event, signaled once per block */
#include "services.h"
#include "audio.h"

#define EVENT_CLOCK_STACK (64 * 1024)
#define MS_NS 1000000
#define MAX_EVENT_LAG_NS (50ull * MS_NS)
#define MAX_UPDATE_BYTES (64ull << 20)
#define MAX_MEMPOOLS 4096
#define MAX_EFFECTS 4096
#define MAX_SINKS 64
#define MAX_CATCH_UP_BLOCKS 200 /* 1 s */
#define MAX_AUX_CATCH_UP_BLOCKS 4
#define MAX_AUX_DEBT_BLOCKS 50 /* 250 ms */

typedef struct {
  AudioRendererParameter params;
  Mixer* mixer;
  int started;
  u64 next_block_ns; /* when the next block starts, 0 before the first one */
  int voices_sounding; /* in the last block */
  u64 elapsed_frames;
} AudioRenderer;

/* ============================================================ the event */
static KEvent* g_renderer_event;
static int g_is_behind;

/* a renderer that's still behind wants the game to come back right away */
static void signal_if_behind(int behind) {
  __atomic_store_n(&g_is_behind, behind, __ATOMIC_RELEASE);
  if (behind)
    kevent_signal(g_renderer_event);
}

static void event_clock(void* arg) {
  (void)arg;
  u64 next = guest_ns();
  for (;;) {
    next += SWR_AUDIO_BLOCK_NS;
    u64 now;
    while ((now = guest_ns()) < next) {
      /* SDKs can reset the event after RequestUpdate, so while there's work left it gets signaled again */
      if (__atomic_load_n(&g_is_behind, __ATOMIC_ACQUIRE))
        kevent_signal(g_renderer_event);
      u64 left = next - now;
      plat_sleep_ns((i64)(left > MS_NS ? MS_NS : left));
    }
    if (now - next > MAX_EVENT_LAG_NS)
      next = now;
    kevent_signal(g_renderer_event);
  }
}

/* ============================================================ RequestUpdate, the input */
typedef struct {
  u32 count, stride;
} SectionLayout;

typedef struct {
  const UpdateDataHeader* header;
  int revision;
  const MemPoolInfoIn* mempools;
  u32 mempool_count;
  const u8 *voices, *effects;
  SectionLayout voice_layout, effect_layout;
  u32 sink_count;
} Update;

/* newer SDKs send bigger structures. the count comes from the parameters the game opened the renderer with,
   and the stride from that and the size of the section */
static SectionLayout section_layout(u32 bytes, u32 opened_with, u32 max, u32 min_stride) {
  if (opened_with && opened_with <= max && bytes && bytes % opened_with == 0 &&
      bytes / opened_with >= min_stride)
    return (SectionLayout){ opened_with, bytes / opened_with };
  return (SectionLayout){ bytes / min_stride, min_stride };
}

static u32 sink_count(u32 bytes, u32 opened_with) {
  if (opened_with <= MAX_SINKS && bytes % (opened_with ? opened_with : 1) == 0)
    return opened_with;
  return bytes / sizeof(SinkInfoIn);
}

static u64 section_bytes(const UpdateDataHeader* h) {
  return (u64)h->behavior_size + h->mempools_size + h->voices_size + h->channels_size + h->effects_size +
         h->mixes_size + h->sinks_size + h->performance_size + h->splitters_size + h->render_info_size;
}

static void log_layout_once(const Update* u) {
  static int logged;
  if (logged ||
      (u->voice_layout.stride == sizeof(VoiceInfoIn) && u->effect_layout.stride == sizeof(EffectInfoIn) &&
       u->sink_count == u->header->sinks_size / sizeof(SinkInfoIn)))
    return;
  logged = 1;
  LOG("audren: input strides voice %#x effect %#x, sinks %u (input %u bytes)\n", u->voice_layout.stride,
      u->effect_layout.stride, u->sink_count, u->header->sinks_size);
}

static int read_update(Update* u, MixerInput* mix, const AudioRenderer* r, const u8* in, u64 size) {
  const UpdateDataHeader* h = (const UpdateDataHeader*)in;
  if (size < sizeof *h || size > MAX_UPDATE_BYTES || section_bytes(h) > size - sizeof *h)
    return 0;
  int revision = (int)(h->revision >> 24) - '0';
  u->header = h;
  u->revision = revision < 0 ? 0 : revision;
  u->mempool_count = h->mempools_size / sizeof(MemPoolInfoIn);
  u->voice_layout =
      section_layout(h->voices_size, r->params.voices, SWR_AUDIO_MAX_VOICES, sizeof(VoiceInfoIn));
  u->effect_layout = section_layout(h->effects_size, r->params.effects, MAX_EFFECTS, sizeof(EffectInfoIn));
  u->sink_count = sink_count(h->sinks_size, r->params.sinks);
  log_layout_once(u);
  if (u->voice_layout.count > SWR_AUDIO_MAX_VOICES || u->mempool_count > MAX_MEMPOOLS ||
      u->effect_layout.count > MAX_EFFECTS || u->sink_count > MAX_SINKS)
    return 0;

  const u8* p = in + sizeof *h + h->behavior_size;
  u->mempools = (const MemPoolInfoIn*)p;
  p += h->mempools_size;
  const u8* channels = p;
  p += h->channels_size;
  u->voices = p;
  p += h->voices_size;
  u->effects = p;
  p += h->effects_size;
  *mix = (MixerInput){
    .voices = u->voices,
    .voice_count = u->voice_layout.count,
    .voice_stride = u->voice_layout.stride,
    .channels = (const ChannelInfoIn*)channels,
    .channel_count = h->channels_size / sizeof(ChannelInfoIn),
    .mixes = (const MixInfoIn*)p,
    .mix_count = h->mixes_size % sizeof(MixInfoIn) ? 0 : h->mixes_size / sizeof(MixInfoIn),
    .sinks = (const SinkInfoIn*)(p + h->mixes_size),
    .sink_count = h->sinks_size / sizeof(SinkInfoIn),
    .started = r->started,
  };
  return 1;
}

static const VoiceInfoIn* voice_at(const Update* u, u32 i) {
  return (const VoiceInfoIn*)(u->voices + i * u->voice_layout.stride);
}

static const EffectInfoIn* effect_at(const Update* u, u32 i) {
  return (const EffectInfoIn*)(u->effects + i * u->effect_layout.stride);
}

/* ============================================================ RequestUpdate, the reply */
static u32 effect_status_size(const Update* u) {
  return u->revision >= REVISION_EFFECT_INFO_VER2 ? sizeof(EffectInfoOutVer2) : sizeof(EffectInfoOut);
}

static UpdateDataHeader reply_header(const Update* u) {
  UpdateDataHeader h = {
    .revision = u->header->revision,
    .behavior_size = sizeof(BehaviorInfoOut),
    .mempools_size = u->mempool_count * sizeof(MemPoolInfoOut),
    .voices_size = u->voice_layout.count * sizeof(VoiceInfoOut),
    .effects_size = u->effect_layout.count * effect_status_size(u),
    .sinks_size = u->sink_count * sizeof(SinkInfoOut),
    .performance_size = sizeof(PerformanceInfoOut),
    .render_info_size = u->revision >= REVISION_ELAPSED_FRAME_COUNT ? sizeof(RenderInfoOut) : 0,
  };
  h.total_size = (u32)(sizeof h + section_bytes(&h));
  return h;
}

static void reply_mempools(const Update* u, MemPoolInfoOut* out) {
  for (u32 i = 0; i < u->mempool_count; i++) {
    u32 state = u->mempools[i].state;
    out[i].new_state = state == MEMPOOL_REQUEST_ATTACH   ? MEMPOOL_ATTACHED
                       : state == MEMPOOL_REQUEST_DETACH ? MEMPOOL_DETACHED
                                                         : state;
  }
}

static void reply_effects(const Update* u, u8* out) {
  for (u32 i = 0; i < u->effect_layout.count; i++)
    ((EffectInfoOut*)(out + i * effect_status_size(u)))->state =
        effect_at(u, i)->enabled ? EFFECT_STATUS_USED : EFFECT_STATUS_REMOVED;
}

static void warn_small_reply(const Update* u, const AudioRenderer* r, u32 needed, u64 size) {
  const UpdateDataHeader* h = u->header;
  WARN("audren: output buffer too small (%u > %llu)\n", needed, (unsigned long long)size);
  LOG("audren: REV%d header in: %x %x %x %x %x %x %x %x %x %x %x  counts: pools %u voices %u effects %u "
      "sinks %u\n",
      u->revision, h->revision, h->behavior_size, h->mempools_size, h->voices_size, h->channels_size,
      h->effects_size, h->mixes_size, h->sinks_size, h->performance_size, h->splitters_size,
      h->render_info_size, u->mempool_count, u->voice_layout.count, u->effect_layout.count, u->sink_count);
  u32 words[sizeof(AudioRendererParameter) / 4];
  memcpy(words, &r->params, sizeof words);
  LOG("audren: params %x %x %x %x %x %x %x %x %x %x %x %x %x\n", words[0], words[1], words[2], words[3],
      words[4], words[5], words[6], words[7], words[8], words[9], words[10], words[11], words[12]);
}

static void log_first_update(const Update* u) {
  static int logged;
  if (logged)
    return;
  logged = 1;
  LOG("audren: REV%d, %u pools, %u voices, %u effects, %u sinks\n", u->revision, u->mempool_count,
      u->voice_layout.count, u->effect_layout.count, u->sink_count);
}

/* ============================================================ when to render */
static int starts_a_voice(const Update* u) {
  for (u32 i = 0; i < u->voice_layout.count; i++) {
    const VoiceInfoIn* v = voice_at(u, i);
    if (v->is_new && v->is_used && v->state == VOICE_STARTED)
      return 1;
  }
  return 0;
}

/* an aux effect needs the game to read one ring and fill the other between updates, so an update can't render
   more than a lap of the smallest ring minus one block. a block per update isn't enough on a slow pc, the
   music plays at half speed. -1 when no effect needs the game */
static int smallest_aux_lap(const Update* u) {
  int lap = -1;
  for (u32 i = 0; i < u->effect_layout.count; i++) {
    const EffectInfoIn* e = effect_at(u, i);
    if (e->type != EFFECT_AUX || !e->enabled)
      continue;
    u32 block = e->aux.mix_buffer_count * SWR_AUDIO_FRAMES;
    int blocks = block ? (int)(e->aux.count_max / block) : 0;
    if (lap <= 0 || blocks < lap)
      lap = blocks;
  }
  return lap;
}

static unsigned max_blocks(int aux_lap) {
  if (aux_lap < 0)
    return MAX_CATCH_UP_BLOCKS;
  return aux_lap > MAX_AUX_CATCH_UP_BLOCKS + 1 ? MAX_AUX_CATCH_UP_BLOCKS : aux_lap > 1 ? aux_lap - 1 : 1;
}

/* waits for the next block to be due and returns how many are. renderer events get merged when the pc is
   busy, so one update has to make up for all the time that went by or the music would run ahead of the video
 */
static unsigned wait_for_blocks(AudioRenderer* r, const Update* u) {
  u64 now = guest_ns();
  /* a sound that comes after silence starts now, the time without sound doesn't get rendered */
  if (!r->next_block_ns || (!r->voices_sounding && now > r->next_block_ns && starts_a_voice(u)))
    r->next_block_ns = now;
  while (now < r->next_block_ns) {
    u64 left = r->next_block_ns - now;
    plat_sleep_ns((i64)(left > MS_NS ? MS_NS : left));
    now = guest_ns();
  }
  u64 due = (now - r->next_block_ns) / SWR_AUDIO_BLOCK_NS + 1;
  int aux_lap = smallest_aux_lap(u);
  if (aux_lap >= 0 && due > MAX_AUX_DEBT_BLOCKS) {
    r->next_block_ns = now;
    due = 1;
  }
  unsigned most = max_blocks(aux_lap);
  return due > most ? most : (unsigned)due;
}

static void render_blocks(AudioRenderer* r, const Update* u, MixerInput* mix, VoiceInfoOut* status) {
  unsigned blocks = 1; /* a stopped renderer still answers with the state of its voices */
  if (r->started)
    blocks = wait_for_blocks(r, u);
  else
    r->next_block_ns = 0;
  mixer_set_effects(r->mixer, u->effects, u->effect_layout.count, u->effect_layout.stride);
  mixer_begin_update(r->mixer, blocks);
  for (unsigned i = 0; i < blocks; i++) {
    float pcm[SWR_AUDIO_FRAMES * 2];
    mix->is_first_block = i == 0;
    r->voices_sounding = mixer_render(r->mixer, mix, status, pcm);
    if (r->started) {
      r->next_block_ns += SWR_AUDIO_BLOCK_NS;
      swr_audio_submit_at(pcm, SWR_AUDIO_FRAMES, r->next_block_ns);
    }
  }
  signal_if_behind(r->started && r->next_block_ns <= guest_ns());
}

static int in_address_space(const u8* p, u64 size) {
  u64 address = (u64)(p - g_mem);
  return address < AS_SIZE && size <= AS_SIZE - address;
}

static int request_update(AudioRenderer* r, IpcCtx* c) {
  u64 in_size = 0, out_size = 0;
  const u8* in = input_buffer(c, 0, &in_size);
  u8* out = output_buffer(c, 0, &out_size);
  Update u;
  MixerInput mix;
  if (!in || !out || !in_address_space(in, in_size) || !in_address_space(out, out_size) ||
      !read_update(&u, &mix, r, in, in_size))
    return AUDIO_RESULT_INSUFFICIENT_BUFFER;
  UpdateDataHeader reply = reply_header(&u);
  if (reply.total_size > out_size) {
    warn_small_reply(&u, r, reply.total_size, out_size);
    return AUDIO_RESULT_INSUFFICIENT_BUFFER;
  }
  log_first_update(&u);
  memset(out, 0, reply.total_size);
  memcpy(out, &reply, sizeof reply);
  out += sizeof reply;
  reply_mempools(&u, (MemPoolInfoOut*)out);
  out += reply.mempools_size;
  render_blocks(r, &u, &mix, (VoiceInfoOut*)out);
  out += reply.voices_size;
  reply_effects(&u, out);
  out += reply.effects_size + reply.sinks_size + reply.performance_size + reply.behavior_size;
  if (reply.render_info_size)
    ((RenderInfoOut*)out)->elapsed_frame_count = r->elapsed_frames++;
  return 0;
}

/* ============================================================ IAudioRenderer */
static void set_started(AudioRenderer* r, int started) {
  r->started = started;
  r->next_block_ns = 0;
  if (!started)
    signal_if_behind(0);
}

static int audio_renderer(SvcObj* o, IpcCtx* c) {
  AudioRenderer* r = o->data;
  switch (c->cmd) {
    case IAudioRenderer_GetSampleRate:
      out32(c, r->params.sample_rate);
      return 0;
    case IAudioRenderer_GetSampleCount:
      out32(c, r->params.sample_count);
      return 0;
    case IAudioRenderer_GetMixBufferCount:
      out32(c, r->params.mixes);
      return 0;
    case IAudioRenderer_GetState:
      out32(c, r->started ? AUDIO_STARTED : AUDIO_STOPPED);
      return 0;
    case IAudioRenderer_RequestUpdate:
    case IAudioRenderer_RequestUpdateAuto:
      return request_update(r, c);
    case IAudioRenderer_Start:
      set_started(r, 1);
      return 0;
    case IAudioRenderer_Stop:
      set_started(r, 0);
      return 0;
    case IAudioRenderer_QuerySystemEvent:
      out_event(c, g_renderer_event);
      return 0;
    case IAudioRenderer_SetRenderingTimeLimit:
    case IAudioRenderer_GetRenderingTimeLimit:
      return 0;
    case IAudioRenderer_ExecuteAudioRendererRendering:
      out32(c, 0);
      return 0;
  }
  return empty_ok(o, c);
}

static void audio_renderer_destroy(SvcObj* o) {
  mixer_free(((AudioRenderer*)o->data)->mixer);
}

/* ============================================================ IAudioDevice */
#define AUDIO_DEVICE_NAME_SIZE 0x100
#define AUDIO_DEVICE_NAME "AudioTvOutput"

static u32 list_devices(IpcCtx* c) {
  u64 size;
  char* out = output_buffer(c, 0, &size);
  if (!out || size < AUDIO_DEVICE_NAME_SIZE)
    return 0;
  memset(out, 0, AUDIO_DEVICE_NAME_SIZE);
  strcpy(out, AUDIO_DEVICE_NAME);
  return 1;
}

static int audio_device(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IAudioDevice_ListAudioDeviceName:
    case IAudioDevice_ListAudioDeviceNameAuto:
      out32(c, list_devices(c));
      return 0;
    case IAudioDevice_GetAudioDeviceOutputVolume:
    case IAudioDevice_GetAudioDeviceOutputVolumeAuto:
      out_float(c, 1);
      return 0;
    case IAudioDevice_GetActiveAudioDeviceName:
    case IAudioDevice_GetActiveAudioDeviceNameAuto:
    case IAudioDevice_GetActiveAudioOutputDeviceName:
      clear_output(c, 0);
      fill_output(c, 0, AUDIO_DEVICE_NAME, sizeof AUDIO_DEVICE_NAME);
      return 0;
    case IAudioDevice_QueryAudioDeviceSystemEvent:
    case IAudioDevice_QueryAudioDeviceInputEvent:
    case IAudioDevice_QueryAudioDeviceOutputEvent:
      out_new_event(c, "audio device", 1);
      return 0;
    case IAudioDevice_GetActiveChannelCount:
      out32(c, 2);
      return 0;
  }
  return 0;
}

/* ============================================================ audren:u */
/* the work buffer is the game's memory and the mixer uses its own, so this only has to be a believable size
 */
static u64 work_buffer_size(const AudioRendererParameter* p) {
  return 0x44000 + p->voices * 0x400ull + p->sinks * 0x200 + p->perf_frames * 0x800;
}

static void open_audio_renderer(IpcCtx* c) {
  SvcObj* o = svcobj_new("IAudioRenderer", audio_renderer, sizeof(AudioRenderer));
  AudioRenderer* r = o->data;
  o->destroy = audio_renderer_destroy;
  memcpy(&r->params, c->raw, sizeof r->params);
  r->mixer = mixer_new();
  out_obj(c, o);
}

static int audio_renderer_manager(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IAudioRendererManager_OpenAudioRenderer:
      open_audio_renderer(c);
      return 0;
    case IAudioRendererManager_GetWorkBufferSize: {
      AudioRendererParameter params;
      memcpy(&params, c->raw, sizeof params);
      out64(c, work_buffer_size(&params));
      return 0;
    }
    case IAudioRendererManager_GetAudioDeviceService:
    case IAudioRendererManager_GetAudioDeviceServiceWithRevisionInfo:
      out_service(c, "IAudioDevice", audio_device);
      return 0;
  }
  return empty_ok(o, c);
}

static SvcObj* new_audio_renderer_manager(void) {
  return svcobj_new("audren:u", audio_renderer_manager, 0);
}

void audio_renderer_init(void) {
  static const ServiceEntry list[] = { { "audren:u", new_audio_renderer_manager } };
  REGISTER_SERVICES(list);
  g_renderer_event = permanent_event("audio renderer");
  plat_thread(event_clock, NULL, EVENT_CLOCK_STACK);
}
