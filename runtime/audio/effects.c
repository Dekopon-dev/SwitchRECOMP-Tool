/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the effects of a submix, run in the order the game gives them before the submix goes on to its destination
 */
#include "mixer_int.h"
#include <limits.h>

#define MAX_EFFECTS 4096
#define MAX_AUX_SAMPLES (1u << 24)

static int by_process_order(const void* x, const void* y) {
  const Effect* a = *(Effect* const*)x;
  const Effect* b = *(Effect* const*)y;
  if (a->info.process_order != b->info.process_order)
    return a->info.process_order < b->info.process_order ? -1 : 1;
  return (a > b) - (a < b);
}

static int resize_effects(Mixer* m, u32 count) {
  Effect* effects = count ? calloc(count, sizeof *effects) : NULL;
  Effect** order = count ? calloc(count, sizeof *order) : NULL;
  if (count && (!effects || !order)) {
    free(effects);
    free(order);
    return 0;
  }
  free(m->effects);
  free(m->effect_order);
  m->effects = effects;
  m->effect_order = order;
  m->effect_count = count;
  return 1;
}

void mixer_set_effects(Mixer* m, const u8* effects, u32 count, u32 stride) {
  if (!m || count > MAX_EFFECTS || (count && (!effects || stride < sizeof(EffectInfoIn))))
    return;
  if (m->effect_count != count && !resize_effects(m, count))
    return;
  for (u32 i = 0; i < count; i++) {
    Effect* e = &m->effects[i];
    const EffectInfoIn* info = (const EffectInfoIn*)(effects + i * stride);
    if (info->is_new || info->type != e->info.type || info->enabled != e->info.enabled)
      memset(e->filters, 0, sizeof e->filters);
    e->info = *info;
    m->effect_order[i] = e;
  }
  if (count)
    qsort(m->effect_order, count, sizeof *m->effect_order, by_process_order);
}

/* NULL for an index past the submix's buffers. games use -1 for a channel they don't connect */
static float* connected(Block* mix, unsigned buffers, i8 index) {
  return (u8)index < buffers ? mix[(u8)index] : NULL;
}

static void copy_block(float* to, const float* from) {
  if (from)
    memcpy(to, from, sizeof(Block));
  else
    memset(to, 0, sizeof(Block));
}

/* ============================================================ buffer mixer */
static void run_buffer_mixer(const Effect* e, Block* mix, unsigned buffers) {
  const BufferMixerParameter* p = &e->info.buffer_mixer;
  if (!e->info.enabled || p->mix_count > AUDREN_MAX_MIX_BUFFERS)
    return;
  for (u32 i = 0; i < p->mix_count; i++) {
    const float* in = connected(mix, buffers, p->inputs[i]);
    float* out = connected(mix, buffers, p->outputs[i]);
    float volume = finite_or_zero(p->volumes[i]);
    if (in && out)
      for (unsigned f = 0; f < SWR_AUDIO_FRAMES; f++)
        out[f] += in[f] * volume;
  }
}

/* ============================================================ biquad filter */
static void run_biquad_filter(Effect* e, Block* mix, unsigned buffers) {
  const BiquadFilterEffectParameter* p = &e->info.biquad_filter;
  unsigned channels = (u8)p->channel_count;
  if (!channels || channels > AUDREN_MAX_CHANNELS)
    return;
  BiquadCoefficients c = biquad_coefficients(p->numerator, p->denominator);
  Block input[AUDREN_MAX_CHANNELS]; /* all of them first, an output can be the next one's input */
  for (unsigned ch = 0; ch < channels; ch++)
    copy_block(input[ch], connected(mix, buffers, p->inputs[ch]));
  for (unsigned ch = 0; ch < channels; ch++) {
    float* out = connected(mix, buffers, p->outputs[ch]);
    if (!out)
      continue;
    if (!e->info.enabled)
      memcpy(out, input[ch], sizeof(Block));
    else
      for (unsigned f = 0; f < SWR_AUDIO_FRAMES; f++)
        out[f] = biquad(&e->filters[ch], &c, input[ch][f]);
  }
}

/* ============================================================ aux */
/* the game processes this one itself. the submix goes out through one ring in guest memory and comes back
   through another, each with two headers and then PCM16 amplitudes in 32 bits, a block per channel. here
   dsp_info belongs to the renderer and cpu_info to the game */
static u64 ring_bytes(const AuxParameter* p) {
  return sizeof(AuxBufferInfo) + (u64)p->count_max * sizeof(i32);
}

static int rings_are_mapped(const AuxParameter* p) {
  return p->count_max >= p->mix_buffer_count * SWR_AUDIO_FRAMES && p->count_max <= MAX_AUX_SAMPLES &&
         guest_range_has(p->send_buffer_info, ring_bytes(p), PERM_R | PERM_W) &&
         guest_range_has(p->return_buffer_info, ring_bytes(p), PERM_R | PERM_W);
}

static void reset_ring(u64 address) {
  AuxInfoDsp* dsp = &((AuxBufferInfo*)GP(address))->dsp_info;
  dsp->read_offset = dsp->write_offset = dsp->lost_sample_count = 0;
}

static i32 to_ring_sample(float x) {
  double scaled = (double)x * 32768.0;
  return !isfinite(scaled) ? 0 : scaled >= INT_MAX ? INT_MAX : scaled <= INT_MIN ? INT_MIN : (i32)scaled;
}

/* the offsets go last, so the game never sees a new offset before the samples */
static void exchange_rings(const AuxParameter* p, Block* input, Block* mix, unsigned buffers) {
  u32 capacity = p->count_max, samples = p->mix_buffer_count * SWR_AUDIO_FRAMES;
  AuxInfoDsp* send_info = &((AuxBufferInfo*)GP(p->send_buffer_info))->dsp_info;
  AuxInfoDsp* return_info = &((AuxBufferInfo*)GP(p->return_buffer_info))->dsp_info;
  u8* send = GP(p->send_buffer_info) + sizeof(AuxBufferInfo);
  const u8* back = GP(p->return_buffer_info) + sizeof(AuxBufferInfo);
  u32 write = send_info->write_offset, read = return_info->read_offset;
  for (unsigned ch = 0; ch < p->mix_buffer_count; ch++) {
    float* out = connected(mix, buffers, p->outputs[ch]);
    for (unsigned f = 0; f < SWR_AUDIO_FRAMES; f++) {
      u32 at = ch * SWR_AUDIO_FRAMES + f;
      i32 sent = to_ring_sample(input[ch][f]), returned;
      memcpy(send + (u64)((write + at) % capacity) * sizeof sent, &sent, sizeof sent);
      if (!out)
        continue;
      memcpy(&returned, back + (u64)((read + at) % capacity) * sizeof returned, sizeof returned);
      out[f] = returned / 32768.f;
    }
  }
  __atomic_thread_fence(__ATOMIC_RELEASE);
  send_info->write_offset = (write + samples) % capacity;
  return_info->read_offset = (read + samples) % capacity;
}

static void bypass_aux(const AuxParameter* p, Block* input, Block* mix, unsigned buffers) {
  if (rings_are_mapped(p)) {
    reset_ring(p->send_buffer_info);
    reset_ring(p->return_buffer_info);
  }
  for (unsigned ch = 0; ch < p->mix_buffer_count; ch++) {
    float* out = connected(mix, buffers, p->outputs[ch]);
    if (out)
      memcpy(out, input[ch], sizeof(Block));
  }
}

/* a ring that can't be used leaves the submix as it was */
static const char* aux_problem(const AuxParameter* p) {
  if (!rings_are_mapped(p))
    return "auxiliary ring unavailable; preserving dry signal";
  if (((AuxBufferInfo*)GP(p->send_buffer_info))->dsp_info.write_offset >= p->count_max ||
      ((AuxBufferInfo*)GP(p->return_buffer_info))->dsp_info.read_offset >= p->count_max)
    return "auxiliary ring offset outside storage";
  return NULL;
}

static void run_aux(Effect* e, Block* mix, unsigned buffers) {
  const AuxParameter* p = &e->info.aux;
  if (!p->mix_buffer_count || p->mix_buffer_count > AUDREN_MAX_MIX_BUFFERS)
    return;
  Block input[AUDREN_MAX_MIX_BUFFERS];
  for (unsigned ch = 0; ch < p->mix_buffer_count; ch++)
    copy_block(input[ch], connected(mix, buffers, p->inputs[ch]));
  if (!e->info.enabled) {
    bypass_aux(p, input, mix, buffers);
    return;
  }
  const char* problem = aux_problem(p);
  if (!problem)
    exchange_rings(p, input, mix, buffers);
  if (e->aux_logged)
    return;
  e->aux_logged = 1;
  if (problem)
    WARN("audio: %s (channels=%u samples=%u)\n", problem, p->mix_buffer_count, p->count_max);
  else
    LOG("audio: auxiliary guest DSP exchange active (%u channels, %u samples)\n", p->mix_buffer_count,
        p->count_max);
}

/* ============================================================ */
void run_effects(Mixer* m, const MixGraph* graph, unsigned mix) {
  Block* buffers = mix_buffers(m, mix);
  for (u32 i = 0; i < m->effect_count; i++) {
    Effect* e = m->effect_order[i];
    if (e->info.mix_id != graph->info[mix]->mix_id)
      continue;
    switch (e->info.type) {
      case EFFECT_BUFFER_MIXER:
        run_buffer_mixer(e, buffers, graph->buffers[mix]);
        break;
      case EFFECT_AUX:
        run_aux(e, buffers, graph->buffers[mix]);
        break;
      case EFFECT_BIQUAD_FILTER:
        run_biquad_filter(e, buffers, graph->buffers[mix]);
        break;
    }
  }
}
