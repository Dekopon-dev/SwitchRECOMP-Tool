/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the audren mixer. voices go into submixes, submixes run their effects and go into other mixes, and the
   final mix goes out in stereo through the game's device sink. reverbs, delays, limiters and splitters aren't
   implemented: their submix passes through dry */
#include "mixer_int.h"

#define LEVELS_LOG_BLOCKS 400 /* 2 s */

/* ============================================================ life */
Mixer* mixer_new(void) {
  return calloc(1, sizeof(Mixer));
}

void mixer_free(Mixer* m) {
  if (!m)
    return;
  free(m->buffers);
  free(m->effects);
  free(m->effect_order);
  free(m);
}

void mixer_begin_update(Mixer* m, unsigned blocks) {
  if (!m)
    return;
  m->blocks_left = blocks;
  m->update_id++;
}

/* ============================================================ the graph */
static void read_graph(MixGraph* g, const MixerInput* in) {
  memset(g, 0, sizeof *g);
  g->count = in->mix_count <= MAX_MIXES ? in->mix_count : 0;
  for (int i = 0; i < MAX_MIXES; i++)
    g->index_of[i] = -1;
  for (unsigned i = 0; i < g->count; i++) {
    const MixInfoIn* mix = &in->mixes[i];
    if (!mix->is_used || mix->mix_id >= MAX_MIXES || !mix->buffer_count ||
        mix->buffer_count > AUDREN_MAX_MIX_BUFFERS)
      continue;
    g->index_of[mix->mix_id] = (int)i;
    g->info[i] = mix;
    g->buffers[i] = mix->buffer_count;
  }
}

static int clear_buffers(Mixer* m, unsigned mixes) {
  u32 count = mixes * AUDREN_MAX_MIX_BUFFERS;
  if (m->buffers_capacity < count) {
    Block* b = realloc(m->buffers, count * sizeof *b);
    if (!b)
      return 0;
    m->buffers = b;
    m->buffers_capacity = count;
  }
  if (count)
    memset(m->buffers, 0, count * sizeof *m->buffers);
  return 1;
}

/* -1 when the mix is the last one or its destination isn't there */
static int destination(const MixGraph* g, unsigned mix) {
  u32 id = g->info[mix]->dest_mix_id;
  int to = id < MAX_MIXES ? g->index_of[id] : -1;
  return to == (int)mix ? -1 : to;
}

static void mix_into(Mixer* m, const MixGraph* g, unsigned from, unsigned to) {
  const MixInfoIn* info = g->info[from];
  Block* in = mix_buffers(m, from);
  Block* out = mix_buffers(m, to);
  float volume = clamp_gain(info->volume);
  for (unsigned s = 0; s < g->buffers[from]; s++)
    for (unsigned d = 0; d < g->buffers[to]; d++) {
      float gain = finite_or_zero(info->mix[s][d]) * volume;
      if (gain == 0)
        continue;
      for (unsigned f = 0; f < SWR_AUDIO_FRAMES; f++)
        out[d][f] += in[s][f] * gain;
    }
}

/* a mix has to have everything that feeds it before it goes on, whatever order the game lists them in */
static void run_mixes(Mixer* m, const MixGraph* g, int started) {
  int waiting_for[MAX_MIXES] = { 0 }, done[MAX_MIXES] = { 0 };
  for (unsigned i = 0; i < g->count; i++)
    if (g->info[i] && destination(g, i) >= 0)
      waiting_for[destination(g, i)]++;
  for (int progress = 1; progress;) {
    progress = 0;
    for (unsigned i = 0; i < g->count; i++) {
      if (!g->info[i] || done[i] || waiting_for[i])
        continue;
      done[i] = progress = 1;
      if (started)
        run_effects(m, g, i);
      int to = destination(g, i);
      if (to >= 0) {
        mix_into(m, g, i, (unsigned)to);
        waiting_for[to]--;
      }
    }
  }
}

/* ============================================================ the output */
typedef struct {
  unsigned count, inputs[AUDREN_MAX_CHANNELS]; /* mix buffer of each channel */
  float front, center, lfe, back;
} Output;

static const SinkInfoIn* device_sink(const MixerInput* in) {
  for (u32 i = 0; i < in->sink_count; i++) {
    const SinkInfoIn* s = &in->sinks[i];
    if (s->type == SINK_DEVICE && s->is_used && s->device.input_count > 0 &&
        s->device.input_count <= AUDREN_MAX_CHANNELS)
      return s;
  }
  return NULL;
}

static Output choose_output(const MixerInput* in, unsigned buffers) {
  Output o = { buffers < AUDREN_MAX_CHANNELS ? buffers : AUDREN_MAX_CHANNELS,
               { 0, 1, 2, 3, 4, 5 },
               1.f,
               MINUS_3DB,
               .5f,
               MINUS_3DB };
  const SinkInfoIn* sink = device_sink(in);
  if (sink) {
    o.count = sink->device.input_count;
    for (unsigned i = 0; i < o.count; i++)
      o.inputs[i] = sink->device.inputs[i];
    if (sink->device.downmix_enabled) {
      o.front = finite_or_zero(sink->device.downmix[0]);
      o.center = finite_or_zero(sink->device.downmix[1]);
      o.lfe = finite_or_zero(sink->device.downmix[2]);
      o.back = finite_or_zero(sink->device.downmix[3]);
    }
  }
  for (unsigned i = 0; i < o.count; i++)
    if (o.inputs[i] >= buffers)
      o.inputs[i] = 0;
  return o;
}

/* 5.1 keeps its center (dialogue, jingles) and back channels in the stereo the pc plays */
static void write_stereo(const Output* o, Block* mix, float volume, float* stereo) {
  enum {
    LEFT,
    RIGHT,
    CENTER,
    LFE,
    BACK_LEFT,
    BACK_RIGHT
  };
  for (unsigned f = 0; f < SWR_AUDIO_FRAMES; f++) {
    float ch[AUDREN_MAX_CHANNELS] = { 0 };
    for (unsigned i = 0; i < o->count; i++)
      ch[i] = mix[o->inputs[i]][f];
    float l = ch[LEFT], r = o->count > 1 ? ch[RIGHT] : ch[LEFT];
    if (o->count == AUDREN_MAX_CHANNELS) {
      l = o->front * ch[LEFT] + o->center * ch[CENTER] + o->lfe * ch[LFE] + o->back * ch[BACK_LEFT];
      r = o->front * ch[RIGHT] + o->center * ch[CENTER] + o->lfe * ch[LFE] + o->back * ch[BACK_RIGHT];
    }
    stereo[f * 2] += l * volume;
    stereo[f * 2 + 1] += r * volume;
  }
}

/* ============================================================ log */
static void log_output_levels(const Output* o, Block* mix, unsigned buffers, float volume) {
  float peak[AUDREN_MAX_CHANNELS] = { 0 };
  for (unsigned i = 0; i < o->count; i++)
    peak[i] = block_peak(mix[o->inputs[i]]);
  LOG("audio: sink inputs=%u final_buffers=%u peaks=%.4f %.4f %.4f %.4f %.4f %.4f volume=%.3f\n", o->count,
      buffers, (double)peak[0], (double)peak[1], (double)peak[2], (double)peak[3], (double)peak[4],
      (double)peak[5], (double)volume);
}

static void log_mix_levels(Mixer* m, const MixGraph* g) {
  for (unsigned i = 0; i < g->count; i++) {
    if (!g->info[i])
      continue;
    float peak = 0;
    for (unsigned b = 0; b < g->buffers[i]; b++) {
      float p = block_peak(mix_buffers(m, i)[b]);
      if (p > peak)
        peak = p;
    }
    LOG("audio: bus %u peak=%.5f volume=%.4f next=%u\n", g->info[i]->mix_id, (double)peak,
        (double)clamp_gain(g->info[i]->volume), g->info[i]->dest_mix_id);
  }
}

static void log_graph(const Mixer* m, const MixGraph* g) {
  for (unsigned i = 0; i < g->count; i++)
    if (g->info[i])
      LOG("audio: mix id=%u buffers=%u volume=%.4f destination=%u\n", g->info[i]->mix_id, g->buffers[i],
          (double)clamp_gain(g->info[i]->volume), g->info[i]->dest_mix_id);
  for (u32 i = 0; i < m->effect_count; i++) {
    const EffectInfoIn* e = &m->effects[i].info;
    int implemented =
        e->type == EFFECT_BUFFER_MIXER || e->type == EFFECT_AUX || e->type == EFFECT_BIQUAD_FILTER;
    if (e->type != EFFECT_INVALID)
      LOG("audio: effect %u type=%u enabled=%u mix=%u order=%u%s\n", i, e->type, e->enabled, e->mix_id,
          e->process_order, implemented ? "" : " (DSP not implemented)");
  }
}

/* ============================================================ one block */
static int render_voices(Mixer* m, const MixerInput* in, const MixGraph* g, VoiceInfoOut* status,
                         float* stereo) {
  int sounding = 0;
  for (u32 i = 0; i < in->voice_count; i++) {
    const VoiceInfoIn* info = (const VoiceInfoIn*)(in->voices + i * in->voice_stride);
    if (info->id >= SWR_AUDIO_MAX_VOICES)
      continue;
    Voice* v = &m->voices[info->id];
    sounding += voice_render(m, v, info, in, g, stereo);
    status[i].played_sample_count = v->played;
    status[i].wavebufs_consumed = v->consumed;
  }
  return sounding;
}

int mixer_render(Mixer* m, const MixerInput* in, VoiceInfoOut* status, float* stereo) {
  memset(stereo, 0, SWR_AUDIO_FRAMES * 2 * sizeof(float));
  if (!m || in->voice_count > SWR_AUDIO_MAX_VOICES || in->voice_stride < sizeof(VoiceInfoIn))
    return 0;
  MixGraph g;
  read_graph(&g, in);
  if (!clear_buffers(m, g.count))
    return 0;
  int sounding = render_voices(m, in, &g, status, stereo);
  int log_levels =
      sounding && (!m->start_logged || m->blocks_mixed - m->last_levels_log >= LEVELS_LOG_BLOCKS);
  run_mixes(m, &g, in->started);

  int final = g.index_of[AUDREN_FINAL_MIX_ID];
  if (final >= 0) {
    Block* mix = mix_buffers(m, (unsigned) final);
    float volume = clamp_gain(g.info[final]->volume);
    Output output = choose_output(in, g.buffers[final]);
    write_stereo(&output, mix, volume, stereo);
    if (log_levels) {
      m->last_levels_log = m->blocks_mixed;
      log_output_levels(&output, mix, g.buffers[final], volume);
    }
  }
  if (log_levels)
    log_mix_levels(m, &g);
  if (sounding && !m->graph_logged) {
    m->graph_logged = 1;
    log_graph(m, &g);
  }
  if (sounding && !m->start_logged) {
    m->start_logged = 1;
    LOG("audio: audren mixer active (%d voices, %u mixes), PCM/DSP-ADPCM, %s\n", sounding, g.count,
        g.count ? "mix routing" : "direct stereo fallback");
  }
  if (m->blocks_left)
    m->blocks_left--;
  m->blocks_mixed++;
  return sounding;
}
