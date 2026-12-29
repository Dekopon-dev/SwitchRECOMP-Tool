/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* shared by mixer.c, voice.c and effects.c */
#ifndef SWR_MIXER_INT_H
#define SWR_MIXER_INT_H
#include "audio.h"
#include <math.h>

#define MAX_MIXES 64
#define MAX_GAIN 16.f
#define ADPCM_FRAME_SAMPLES 14
#define ADPCM_FRAME_BYTES 8

typedef float Block[SWR_AUDIO_FRAMES]; /* one channel */

typedef struct {
  float x1, x2, y1, y2;
} BiquadState;

/* ==== voices */
typedef struct {
  u64 address, size, context, context_size;
  i32 start, end;
  u8 loop, slot;
} QueuedWave;

/* one of the four wave buffers in the game's VoiceInfoIn, as the last update had it */
typedef struct {
  u8 queued, seen, sent;
  u64 signature, accepted_update;
} WaveSlot;

typedef struct {
  i64 frame; /* the one in pcm, previous has the one before it */
  i16 history0, history1, first_history0;
  i16 pcm[ADPCM_FRAME_SAMPLES], previous[ADPCM_FRAME_SAMPLES];
} AdpcmDecoder;

typedef struct {
  QueuedWave queue[AUDREN_MAX_WAVE_BUFFERS]; /* the first one is playing */
  u32 queued, consumed;
  WaveSlot slots[AUDREN_MAX_WAVE_BUFFERS];
  double position; /* samples into the wave that's playing */
  u64 played;
  double played_fraction;
  i16 carry0, carry1; /* ADPCM history from the wave before */
  u8 carry_valid;
  unsigned blocks_to_wait;
  u8 was_playing, start_logged, signal_logged;
  AdpcmDecoder adpcm;
  BiquadState filters[AUDREN_MAX_BIQUAD_FILTERS][AUDREN_MAX_CHANNELS];
} Voice;

/* ==== effects */
typedef struct {
  EffectInfoIn info;
  BiquadState filters[AUDREN_MAX_CHANNELS];
  int aux_logged;
} Effect;

/* ==== the mixes of one RequestUpdate. index_of goes from a mix id to its place, -1 when there's none */
typedef struct {
  unsigned count;
  const MixInfoIn* info[MAX_MIXES]; /* NULL when the game doesn't use it */
  unsigned buffers[MAX_MIXES];
  int index_of[MAX_MIXES];
} MixGraph;

struct Mixer {
  Voice voices[SWR_AUDIO_MAX_VOICES];
  Block* buffers; /* AUDREN_MAX_MIX_BUFFERS per mix */
  u32 buffers_capacity;
  Effect* effects;
  Effect** effect_order;
  u32 effect_count;
  u64 update_id;
  u32 blocks_left; /* in this RequestUpdate */
  u64 blocks_mixed, last_levels_log;
  int start_logged, graph_logged;
};

static inline float finite_or_zero(float x) {
  return isfinite(x) ? x : 0;
}

static inline float clamp_gain(float x) {
  x = finite_or_zero(x);
  return x < 0 ? 0 : x > MAX_GAIN ? MAX_GAIN : x;
}

/* Q14 to float: b0, b1, b2 and then a1, a2. the renderer keeps the sign of the feedback terms in the numbers,
   so they get added */
typedef struct {
  float b0, b1, b2, a1, a2;
} BiquadCoefficients;

static inline BiquadCoefficients biquad_coefficients(const i16 numerator[3], const i16 denominator[2]) {
  const float one = 16384.f;
  return (BiquadCoefficients){ numerator[0] / one, numerator[1] / one, numerator[2] / one,
                               denominator[0] / one, denominator[1] / one };
}

static inline float biquad(BiquadState* s, const BiquadCoefficients* c, float x) {
  float y = c->b0 * x + c->b1 * s->x1 + c->b2 * s->x2 + c->a1 * s->y1 + c->a2 * s->y2;
  if (!isfinite(y)) {
    memset(s, 0, sizeof *s);
    y = 0;
  }
  s->x2 = s->x1;
  s->x1 = x;
  s->y2 = s->y1;
  s->y1 = y;
  return y;
}

static inline Block* mix_buffers(Mixer* m, unsigned mix) {
  return m->buffers + mix * AUDREN_MAX_MIX_BUFFERS;
}

static inline float block_peak(const float* samples) {
  float peak = 0;
  for (unsigned f = 0; f < SWR_AUDIO_FRAMES; f++)
    if (fabsf(samples[f]) > peak)
      peak = fabsf(samples[f]);
  return peak;
}

/* voice.c. mixes the voice into its mix, or straight into stereo when it has none. 1 when it sounded */
int voice_render(Mixer* m, Voice* v, const VoiceInfoIn* info, const MixerInput* in, const MixGraph* graph,
                 float* stereo);
/* effects.c */
void run_effects(Mixer* m, const MixGraph* graph, unsigned mix);
#endif
