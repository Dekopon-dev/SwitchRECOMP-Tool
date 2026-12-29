/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* sound: the audren mixer and the pc's output. both work in blocks of 5 ms of interleaved stereo at 48 kHz */
#ifndef SWR_AUDIO_H
#define SWR_AUDIO_H
#include "rt.h"
#include "audio/audren_types.h"

#define SWR_AUDIO_RATE 48000
#define SWR_AUDIO_FRAMES 240
#define SWR_AUDIO_BLOCK_NS 5000000ull
#define SWR_AUDIO_MAX_VOICES 4096
#define MINUS_3DB 0.70710678f

/* ==== the pc's side, audio/output.c */
extern int g_opt_audio_slowdown;
void swr_audio_init(void);
void swr_audio_submit_at(const float* stereo, unsigned frames, u64 sample_end);

/* ==== audout's side, audio/guest_pcm.c */
int guest_range_has(u64 address, u64 size, u32 perm);
int swr_audio_read_pcm16(u64 address, unsigned frames, unsigned channels, float volume, float* stereo);

/* ==== audren's side, audio/mixer.c. the strides are there because newer SDKs send bigger structures */
typedef struct Mixer Mixer;

typedef struct {
  const u8* voices; /* VoiceInfoIn */
  u32 voice_count, voice_stride;
  const ChannelInfoIn* channels;
  u32 channel_count;
  const MixInfoIn* mixes;
  u32 mix_count;
  const SinkInfoIn* sinks;
  u32 sink_count;
  int started; /* the game called Start */
  int is_first_block; /* of this RequestUpdate */
} MixerInput;

Mixer* mixer_new(void);
void mixer_free(Mixer* m);
void mixer_set_effects(Mixer* m, const u8* effects, u32 count, u32 stride);
void mixer_begin_update(Mixer* m, unsigned blocks);
/* fills one block and returns how many voices sounded in it */
int mixer_render(Mixer* m, const MixerInput* in, VoiceInfoOut* status, float* stereo);
#endif
