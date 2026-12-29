/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* audren voices: the wave buffer queue, PCM and DSP ADPCM decoding, resampling, the two biquad filters, and
   the way into the mix */
#include "mixer_int.h"

#define MAX_SAMPLE_RATE 192000
#define MAX_PITCH 8
#define MAX_WAVE_BYTES (128ull << 20)
#define POSITION_EPSILON 1e-8 /* rounding left over from adding the step */
#define PLAYED_EPSILON 1e-9
#define MAX_LOGGED_VOICES 128

/* ============================================================ ADPCM */
/* restart starts over from the wave's own context, if not the history of the wave before carries over */
static void adpcm_reset(Voice* v, int restart) {
  AdpcmDecoder* d = &v->adpcm;
  const QueuedWave* w = v->queue;
  int carry = !restart && v->carry_valid;
  memset(d, 0, sizeof *d);
  d->frame = v->queued ? (i64)w->start / ADPCM_FRAME_SAMPLES - 1 : -1;
  d->history0 = carry ? v->carry0 : 0;
  d->history1 = carry ? v->carry1 : 0;
  if (v->queued && w->context_size >= sizeof(AdpcmContext) &&
      guest_range_has(w->context, sizeof(AdpcmContext), PERM_R)) {
    AdpcmContext context;
    memcpy(&context, GP(w->context), sizeof context);
    d->history0 = context.history0;
    d->history1 = context.history1;
  }
  d->first_history0 = d->history0;
}

/* a frame is a header byte (predictor, scale) and 14 signed nibbles */
static int adpcm_decode_frame(AdpcmDecoder* d, const QueuedWave* w, i64 frame,
                              const AdpcmParameters* params) {
  if ((u64)frame >= w->size / ADPCM_FRAME_BYTES)
    return 0;
  const u8* p = GP(w->address) + (u64)frame * ADPCM_FRAME_BYTES;
  unsigned predictor = p[0] >> 4, scale = p[0] & 15;
  if (predictor >= 8)
    return 0;
  const i16* c = params->coefficients[predictor];
  i64 frame_start = frame * ADPCM_FRAME_SAMPLES;
  int first = w->start > frame_start ? (int)(w->start - frame_start) : 0;
  memcpy(d->previous, d->pcm, sizeof d->pcm);
  for (int i = first; i < ADPCM_FRAME_SAMPLES; i++) {
    int nibble = (p[1 + i / 2] >> (i % 2 ? 0 : 4)) & 15;
    if (nibble >= 8)
      nibble -= 16;
    i64 x = (i64)nibble * (1 << scale) * 2048 + (i64)c[0] * d->history0 + (i64)c[1] * d->history1 + 1024;
    x >>= 11;
    x = x > INT16_MAX ? INT16_MAX : x < INT16_MIN ? INT16_MIN : x;
    d->history1 = d->history0;
    d->history0 = (i16)x;
    d->pcm[i] = (i16)x;
  }
  d->frame = frame;
  return 1;
}

static float adpcm_sample(Voice* v, const QueuedWave* w, i64 sample, const AdpcmParameters* params) {
  AdpcmDecoder* d = &v->adpcm;
  i64 frame = sample / ADPCM_FRAME_SAMPLES;
  if (frame == d->frame - 1 && d->frame >= 1)
    return d->previous[sample % ADPCM_FRAME_SAMPLES] / 32768.f;
  if (frame < d->frame)
    adpcm_reset(v, 1);
  while (d->frame < frame)
    if (!adpcm_decode_frame(d, w, d->frame + 1, params))
      return 0;
  return d->pcm[sample % ADPCM_FRAME_SAMPLES] / 32768.f;
}

/* ============================================================ PCM */
static unsigned bytes_per_sample(unsigned format) {
  switch (format) {
    case PCM_FORMAT_INT8:
      return 1;
    case PCM_FORMAT_INT16:
      return 2;
    case PCM_FORMAT_INT24:
      return 3;
    default:
      return 4;
  }
}

static float pcm_sample(const u8* p, unsigned format) {
  switch (format) {
    case PCM_FORMAT_INT8:
      return (i8)*p / 128.f;
    case PCM_FORMAT_INT16: {
      i16 x;
      memcpy(&x, p, sizeof x);
      return x / 32768.f;
    }
    case PCM_FORMAT_INT24:
      return ((i32)((u32)p[0] << 8 | (u32)p[1] << 16 | (u32)p[2] << 24) >> 8) / 8388608.f;
    case PCM_FORMAT_INT32: {
      i32 x;
      memcpy(&x, p, sizeof x);
      return x / 2147483648.f;
    }
    case PCM_FORMAT_FLOAT: {
      float x;
      memcpy(&x, p, sizeof x);
      return finite_or_zero(x);
    }
  }
  return 0;
}

/* ============================================================ the wave queue */
static u64 samples_in(u64 bytes, unsigned format, unsigned channels) {
  if (format == PCM_FORMAT_ADPCM)
    return bytes / ADPCM_FRAME_BYTES * ADPCM_FRAME_SAMPLES;
  return bytes / (channels * bytes_per_sample(format));
}

static int is_playable(const WaveBuffer* w, unsigned format, unsigned channels) {
  return w->start_sample_offset >= 0 && w->end_sample_offset > w->start_sample_offset &&
         (u64)w->end_sample_offset <= samples_in(w->size, format, channels) && w->size <= MAX_WAVE_BYTES &&
         guest_range_has(w->address, w->size, PERM_R);
}

static void push_wave(Voice* v, const WaveBuffer* w, int slot, u64 update_id) {
  v->queue[v->queued++] = (QueuedWave){
    .address = w->address,
    .size = w->size,
    .context = w->context_addr,
    .context_size = w->context_size,
    .start = w->start_sample_offset,
    .end = w->end_sample_offset,
    .loop = w->is_looping,
    .slot = (u8)slot,
  };
  v->slots[slot].queued = 1;
  v->slots[slot].accepted_update = update_id;
  if (v->queued == 1)
    adpcm_reset(v, 0);
}

static void pop_wave(Voice* v) {
  v->slots[v->queue[0].slot].queued = 0;
  v->consumed++;
  v->queued--;
  memmove(v->queue, v->queue + 1, v->queued * sizeof *v->queue);
  adpcm_reset(v, 0);
}

/* the game repeats its four wave buffers in every update. one is new when its slot changed since the last
 * time */
static void queue_waves(Voice* v, const VoiceInfoIn* info, unsigned channels, u64 update_id) {
  int head = info->wavebuf_head;
  if (head < 0 || head >= AUDREN_MAX_WAVE_BUFFERS)
    head = 0;
  for (int i = 0; i < AUDREN_MAX_WAVE_BUFFERS; i++) {
    int k = (head + i) % AUDREN_MAX_WAVE_BUFFERS;
    const WaveBuffer* w = &info->wavebufs[k];
    WaveSlot* slot = &v->slots[k];
    u64 signature =
        w->address ^ (w->size * 31) ^ ((u64)(u32)w->start_sample_offset << 32) ^ (u32)w->end_sample_offset;
    int is_new =
        !slot->seen || slot->accepted_update != update_id || slot->sent || slot->signature != signature;
    if (w->address && w->size && !w->sent_to_server && !slot->queued && is_new &&
        v->queued < AUDREN_MAX_WAVE_BUFFERS && is_playable(w, info->sample_format, channels))
      push_wave(v, w, k, update_id);
    slot->seen = 1;
    slot->sent = w->sent_to_server;
    slot->signature = signature;
  }
}

/* drops the waves the position went past, or goes around in a looping one. the last two ADPCM samples stay as
   history for the next wave, the resampler may have read one sample past them */
static void finish_waves(Voice* v, unsigned format, const AdpcmParameters* params) {
  while (v->queued) {
    QueuedWave* w = &v->queue[0];
    double length = (double)w->end - w->start;
    if (v->position + POSITION_EPSILON < length)
      return;
    if (v->position < length)
      v->position = length;
    if (w->loop) {
      v->position = fmod(v->position, length);
      adpcm_reset(v, 1);
      return;
    }
    if (format == PCM_FORMAT_ADPCM) {
      i16 last1 = v->adpcm.first_history0;
      if (w->end - w->start > 1)
        last1 = (i16)lrintf(adpcm_sample(v, w, w->end - 2, params) * 32768.f);
      v->carry0 = (i16)lrintf(adpcm_sample(v, w, w->end - 1, params) * 32768.f);
      v->carry1 = last1;
      v->carry_valid = 1;
    }
    v->position -= length;
    pop_wave(v);
  }
}

static void stop_voice(Voice* v) {
  while (v->queued)
    pop_wave(v);
  v->position = 0;
  v->played = 0;
  v->played_fraction = 0;
  v->carry_valid = 0;
  adpcm_reset(v, 1);
  memset(v->filters, 0, sizeof v->filters);
}

static void release_voice(Voice* v) {
  v->queued = 0;
  v->position = 0;
  v->carry_valid = 0;
  memset(v->filters, 0, sizeof v->filters);
  for (int i = 0; i < AUDREN_MAX_WAVE_BUFFERS; i++)
    v->slots[i].queued = 0;
}

/* ============================================================ rendering */
/* what doesn't change during a block */
typedef struct {
  unsigned channels, format;
  u32 rate;
  double step; /* wave samples per output sample */
  float volume;
  AdpcmParameters adpcm;
  int filter_enabled[AUDREN_MAX_BIQUAD_FILTERS];
  BiquadCoefficients filter[AUDREN_MAX_BIQUAD_FILTERS];
  int mix; /* index in the graph, -1 for none */
  float routing[AUDREN_MAX_CHANNELS][AUDREN_MAX_MIX_BUFFERS];
} VoiceSetup;

typedef struct {
  float source, filtered;
} VoicePeaks;

static float valid_pitch(float pitch) {
  return pitch > 0 && pitch <= MAX_PITCH ? pitch : 1; /* 1 for a NaN too */
}

/* each channel has its own gains per mix buffer. without them channels go one to one, and mono to both sides
 */
static void set_routing(VoiceSetup* s, const VoiceInfoIn* info, const MixerInput* in, unsigned buffers) {
  for (unsigned ch = 0; ch < s->channels; ch++) {
    u32 id = info->channel_ids[ch];
    float* gains = s->routing[ch];
    if (id < in->channel_count && in->channels[id].is_used) {
      for (unsigned b = 0; b < buffers; b++)
        gains[b] = finite_or_zero(in->channels[id].mix[b]);
    } else if (s->channels == 1) {
      gains[0] = MINUS_3DB;
      if (buffers > 1)
        gains[1] = MINUS_3DB;
    } else
      gains[ch < buffers ? ch : 0] = 1;
  }
}

static void setup_voice(VoiceSetup* s, Voice* v, const VoiceInfoIn* info, unsigned channels,
                        const MixerInput* in, const MixGraph* graph) {
  memset(s, 0, sizeof *s);
  s->channels = channels;
  s->format = info->sample_format;
  s->rate = info->sample_rate && info->sample_rate <= MAX_SAMPLE_RATE ? info->sample_rate : SWR_AUDIO_RATE;
  s->step = (double)s->rate * valid_pitch(info->pitch) / SWR_AUDIO_RATE;
  s->volume = clamp_gain(info->volume);
  int is_adpcm = s->format == PCM_FORMAT_ADPCM;
  if (is_adpcm && info->extra_params_size >= sizeof s->adpcm &&
      guest_range_has(info->extra_params, sizeof s->adpcm, PERM_R))
    memcpy(&s->adpcm, GP(info->extra_params), sizeof s->adpcm);
  if (s->format == PCM_FORMAT_INVALID || s->format > PCM_FORMAT_ADPCM || (is_adpcm && channels != 1)) {
    static int warned;
    if (warned++ < 8)
      WARN("audio: unsupported voice format %u, channels %u (timing preserved)\n", s->format, channels);
    s->volume = 0;
  }
  s->mix = info->dest_mix_id < MAX_MIXES ? graph->index_of[info->dest_mix_id] : -1;
  if (s->mix >= 0)
    set_routing(s, info, in, graph->buffers[s->mix]);
  for (int i = 0; i < AUDREN_MAX_BIQUAD_FILTERS; i++) {
    const BiquadFilterParameter* p = &info->biquads[i];
    s->filter_enabled[i] = p->enable != 0;
    s->filter[i] = biquad_coefficients(p->numerator, p->denominator);
    if (!p->enable)
      memset(v->filters[i], 0, sizeof v->filters[i]);
  }
}

static float wave_sample(Voice* v, const VoiceSetup* s, i64 n, unsigned channel) {
  const QueuedWave* w = &v->queue[0];
  n = n < w->start ? w->start : n >= w->end ? w->end - 1 : n;
  if (s->format == PCM_FORMAT_ADPCM)
    return s->channels == 1 ? adpcm_sample(v, w, n, &s->adpcm) : 0;
  unsigned bytes = bytes_per_sample(s->format);
  u64 index = (u64)n * s->channels + channel;
  return index < w->size / bytes ? pcm_sample(GP(w->address) + index * bytes, s->format) : 0;
}

static void keep_peak(float* peak, float x) {
  if (fabsf(x) > *peak)
    *peak = fabsf(x);
}

/* linear interpolation between two samples of the wave, then the filters. peaks can be NULL */
static float next_sample(Voice* v, const VoiceSetup* s, unsigned channel, VoicePeaks* peaks) {
  i64 n = v->queue[0].start + (i64)v->position;
  float fraction = (float)(v->position - floor(v->position));
  float x = wave_sample(v, s, n, channel);
  if (fraction > 0)
    x += (wave_sample(v, s, n + 1, channel) - x) * fraction;
  if (peaks)
    keep_peak(&peaks->source, x);
  for (int i = 0; i < AUDREN_MAX_BIQUAD_FILTERS; i++)
    if (s->filter_enabled[i])
      x = biquad(&v->filters[i][channel], &s->filter[i], x);
  if (peaks)
    keep_peak(&peaks->filtered, x);
  return x * s->volume;
}

/* one planar block per channel. fewer frames than a block when the queue runs dry */
static unsigned decode_block(Voice* v, const VoiceSetup* s, Block* out, VoicePeaks* peaks) {
  unsigned f = 0;
  for (; f < SWR_AUDIO_FRAMES; f++) {
    finish_waves(v, s->format, &s->adpcm);
    if (!v->queued)
      break;
    for (unsigned ch = 0; ch < s->channels; ch++)
      out[ch][f] = next_sample(v, s, ch, peaks);
    v->position += s->step;
    v->played_fraction += s->step;
    u64 whole = (u64)(v->played_fraction + PLAYED_EPSILON);
    v->played += whole;
    v->played_fraction -= whole;
  }
  finish_waves(v, s->format, &s->adpcm);
  return f;
}

static void add_to_mix(Block* buffers, unsigned count, const VoiceSetup* s, Block* decoded, unsigned frames) {
  for (unsigned ch = 0; ch < s->channels; ch++)
    for (unsigned b = 0; b < count; b++) {
      float gain = s->routing[ch][b];
      if (gain == 0)
        continue;
      for (unsigned f = 0; f < frames; f++)
        buffers[b][f] += decoded[ch][f] * gain;
    }
}

static void add_to_stereo(float* stereo, const VoiceSetup* s, Block* decoded, unsigned frames) {
  for (unsigned ch = 0; ch < s->channels; ch++) {
    if (s->channels == 1) {
      for (unsigned f = 0; f < frames; f++) {
        float x = decoded[ch][f] * MINUS_3DB;
        stereo[f * 2] += x;
        stereo[f * 2 + 1] += x;
      }
      continue;
    }
    unsigned right = ch == 1 || ch == 5; /* front right, back right */
    for (unsigned f = 0; f < frames; f++)
      stereo[f * 2 + right] += decoded[ch][f];
  }
}

/* ============================================================ log */
static void log_start(Voice* v, const VoiceInfoIn* info, const VoiceSetup* s) {
  static unsigned logged;
  if (v->start_logged || logged >= MAX_LOGGED_VOICES)
    return;
  logged++;
  v->start_logged = 1;
  const QueuedWave* w = &v->queue[0];
  LOG("audio: voice %u start fmt=%u channels=%u rate=%u volume=%.3f queued=%u samples=%d..%d bytes=%llu "
      "mix=%d\n",
      info->id, s->format, s->channels, s->rate, (double)s->volume, v->queued, w->start, w->end,
      (unsigned long long)w->size, s->mix);
  if (s->format == PCM_FORMAT_ADPCM) {
    const u8* raw = GP(w->address);
    LOG("audio: ADPCM params=%llu co=%d,%d,%d,%d first=%02x%02x%02x%02x%02x%02x%02x%02x\n",
        (unsigned long long)info->extra_params_size, s->adpcm.coefficients[0][0], s->adpcm.coefficients[0][1],
        s->adpcm.coefficients[1][0], s->adpcm.coefficients[1][1], raw[0], raw[1], raw[2], raw[3], raw[4],
        raw[5], raw[6], raw[7]);
  }
}

static unsigned g_signals_logged;

static int wants_signal_log(const Voice* v) {
  return !v->signal_logged && g_signals_logged < MAX_LOGGED_VOICES;
}

static void log_first_signal(Voice* v, u32 id, const VoiceSetup* s, unsigned buffers,
                             const VoicePeaks* peaks) {
  if (peaks->source <= .00001f)
    return;
  g_signals_logged++;
  v->signal_logged = 1;
  float route = s->mix < 0 ? 1 : 0;
  for (unsigned ch = 0; ch < s->channels; ch++)
    for (unsigned b = 0; b < buffers; b++)
      keep_peak(&route, s->routing[ch][b]);
  LOG("audio: voice %u signal source=%.5f filtered=%.5f volume=%.4f route_peak=%.4f played=%llu mix=%d\n", id,
      (double)peaks->source, (double)peaks->filtered, (double)s->volume, (double)route,
      (unsigned long long)v->played, s->mix);
}

/* ============================================================ one block */
static void update_voice(Mixer* m, Voice* v, const VoiceInfoIn* info, unsigned channels, int is_new) {
  int was_idle = !v->queued || !v->was_playing;
  queue_waves(v, info, channels, m->update_id);
  /* the blocks that catch up are for time before this update, a sound that starts now can't play in them */
  if (v->queued && info->state == VOICE_STARTED && (is_new || was_idle))
    v->blocks_to_wait = m->blocks_left > 1 ? m->blocks_left - 1 : 0;
  if (info->state == VOICE_STOPPED && v->was_playing)
    stop_voice(v);
  v->was_playing = info->state != VOICE_STOPPED;
}

int voice_render(Mixer* m, Voice* v, const VoiceInfoIn* info, const MixerInput* in, const MixGraph* graph,
                 float* stereo) {
  int is_new = info->is_new && in->is_first_block;
  if (is_new)
    memset(v, 0, sizeof *v);
  if (!info->is_used) {
    release_voice(v);
    return 0;
  }
  unsigned channels = info->channel_count;
  if (!channels || channels > AUDREN_MAX_CHANNELS)
    channels = 1;
  update_voice(m, v, info, channels, is_new);
  if (info->state != VOICE_STARTED || !v->queued || !in->started)
    return 0;
  if (v->blocks_to_wait) {
    v->blocks_to_wait--;
    return 1;
  }
  VoiceSetup setup;
  VoicePeaks peaks = { 0 };
  Block decoded[AUDREN_MAX_CHANNELS];
  setup_voice(&setup, v, info, channels, in, graph);
  log_start(v, info, &setup);
  int measure = wants_signal_log(v);
  unsigned frames = decode_block(v, &setup, decoded, measure ? &peaks : NULL);
  unsigned buffers = setup.mix >= 0 ? graph->buffers[setup.mix] : 0;
  if (setup.mix >= 0)
    add_to_mix(mix_buffers(m, setup.mix), buffers, &setup, decoded, frames);
  else
    add_to_stereo(stereo, &setup, decoded, frames);
  if (measure)
    log_first_signal(v, info->id, &setup, buffers, &peaks);
  return 1;
}
