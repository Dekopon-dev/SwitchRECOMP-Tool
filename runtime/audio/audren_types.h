/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the structures a game and the audio renderer exchange in RequestUpdate. names and layouts from libnx
   (audren.h); the effect parameters, which libnx leaves out, from the audio core of Strato (renderer/effect)
 */
#ifndef SWR_AUDREN_TYPES_H
#define SWR_AUDREN_TYPES_H
#include "cpu.h"

#define AUDREN_MAX_CHANNELS 6
#define AUDREN_MAX_MIX_BUFFERS 24
#define AUDREN_MAX_WAVE_BUFFERS 4
#define AUDREN_MAX_BIQUAD_FILTERS 2
#define AUDREN_FINAL_MIX_ID 0

#pragma pack(push, 1) /* the layouts are spelled out, the compiler adds nothing */
/* ==== the renderer's parameters, OpenAudioRenderer */
typedef struct {
  u32 sample_rate, sample_count;
  u32 mixes, sub_mixes, voices, sinks, effects;
  u32 perf_frames;
  u16 voice_drop_enabled;
  u8 rendering_device, execution_mode;
  u32 splitter_infos;
  i32 splitter_destinations;
  u32 external_context_size;
  u32 revision; /* 'R' 'E' 'V' and a digit */
} AudioRendererParameter;
_Static_assert(sizeof(AudioRendererParameter) == 0x34, "AudioRendererParameter");

/* ==== RequestUpdate starts with this in both directions, then come the sections in this order */
typedef struct {
  u32 revision;
  u32 behavior_size, mempools_size, voices_size, channels_size, effects_size, mixes_size, sinks_size;
  u32 performance_size, splitters_size, render_info_size;
  u32 padding[4];
  u32 total_size;
} UpdateDataHeader;
_Static_assert(sizeof(UpdateDataHeader) == 0x40, "UpdateDataHeader");

/* first revision that has each of these */
enum {
  REVISION_ELAPSED_FRAME_COUNT = 5,
  REVISION_EFFECT_INFO_VER2 = 9
};

/* ==== memory pools */
enum {
  MEMPOOL_INVALID,
  MEMPOOL_NEW,
  MEMPOOL_REQUEST_DETACH,
  MEMPOOL_DETACHED,
  MEMPOOL_REQUEST_ATTACH,
  MEMPOOL_ATTACHED,
  MEMPOOL_RELEASED,
};

typedef struct {
  u64 address, size;
  u32 state, padding[3];
} MemPoolInfoIn;
_Static_assert(sizeof(MemPoolInfoIn) == 0x20, "MemPoolInfoIn");

typedef struct {
  u32 new_state, padding[3];
} MemPoolInfoOut;
_Static_assert(sizeof(MemPoolInfoOut) == 0x10, "MemPoolInfoOut");

/* ==== voices */
enum {
  PCM_FORMAT_INVALID,
  PCM_FORMAT_INT8,
  PCM_FORMAT_INT16,
  PCM_FORMAT_INT24,
  PCM_FORMAT_INT32,
  PCM_FORMAT_FLOAT,
  PCM_FORMAT_ADPCM,
};

enum {
  VOICE_STARTED,
  VOICE_STOPPED,
  VOICE_PAUSED
};

typedef struct {
  u8 enable, padding;
  i16 numerator[3], denominator[2]; /* Q14 */
} BiquadFilterParameter;

typedef struct {
  i16 coefficients[8][2];
} AdpcmParameters;

typedef struct {
  u16 index;
  i16 history0, history1;
} AdpcmContext;

typedef struct {
  u64 address, size;
  i32 start_sample_offset, end_sample_offset;
  u8 is_looping, end_of_stream, sent_to_server;
  u8 padding1[5];
  u64 context_addr, context_size;
  u64 padding2;
} WaveBuffer;
_Static_assert(sizeof(WaveBuffer) == 0x38, "WaveBuffer");

typedef struct {
  u32 id, node_id;
  u8 is_new, is_used, state, sample_format;
  u32 sample_rate, priority, sorting_order, channel_count;
  float pitch, volume;
  BiquadFilterParameter biquads[AUDREN_MAX_BIQUAD_FILTERS];
  u32 wavebuf_count;
  i16 wavebuf_head;
  u16 padding1;
  u32 padding2;
  u64 extra_params, extra_params_size; /* AdpcmParameters */
  u32 dest_mix_id, dest_splitter_id;
  WaveBuffer wavebufs[AUDREN_MAX_WAVE_BUFFERS];
  u32 channel_ids[AUDREN_MAX_CHANNELS];
  u8 padding3[24];
} VoiceInfoIn;
_Static_assert(sizeof(VoiceInfoIn) == 0x170, "VoiceInfoIn");

typedef struct {
  u64 played_sample_count;
  u32 wavebufs_consumed, voice_drops_count;
} VoiceInfoOut;
_Static_assert(sizeof(VoiceInfoOut) == 0x10, "VoiceInfoOut");

/* where a voice's channel goes in its mix */
typedef struct {
  u32 id;
  float mix[AUDREN_MAX_MIX_BUFFERS];
  u8 is_used, padding[11];
} ChannelInfoIn;
_Static_assert(sizeof(ChannelInfoIn) == 0x70, "ChannelInfoIn");

/* ==== effects */
enum {
  EFFECT_INVALID,
  EFFECT_BUFFER_MIXER,
  EFFECT_AUX,
  EFFECT_DELAY,
  EFFECT_REVERB,
  EFFECT_I3DL2_REVERB,
  EFFECT_BIQUAD_FILTER,
  EFFECT_LIGHT_LIMITER,
  EFFECT_CAPTURE,
  EFFECT_COMPRESSOR,
};

typedef struct {
  i8 inputs[AUDREN_MAX_MIX_BUFFERS], outputs[AUDREN_MAX_MIX_BUFFERS];
  float volumes[AUDREN_MAX_MIX_BUFFERS];
  u32 mix_count;
} BufferMixerParameter;

typedef struct {
  i8 inputs[AUDREN_MAX_MIX_BUFFERS], outputs[AUDREN_MAX_MIX_BUFFERS];
  u32 mix_buffer_count, sample_rate;
  u32 count_max; /* samples a ring holds, all channels together */
  u32 mix_buffer_count_max;
  u64 send_buffer_info, send_buffer, return_buffer_info, return_buffer;
  u32 mix_buffer_sample_size, sample_count, mix_buffer_sample_count;
} AuxParameter;

typedef struct {
  i8 inputs[AUDREN_MAX_CHANNELS], outputs[AUDREN_MAX_CHANNELS];
  i16 numerator[3], denominator[2]; /* Q14 */
  i8 channel_count;
  u8 state;
} BiquadFilterEffectParameter;

typedef struct {
  u8 type, is_new, enabled, padding1;
  u32 mix_id;
  u64 workbuffer, workbuffer_size;
  u32 process_order, padding2;
  union {
    BufferMixerParameter buffer_mixer;
    AuxParameter aux;
    BiquadFilterEffectParameter biquad_filter;
    u8 bytes[0xA0];
  };
} EffectInfoIn;
_Static_assert(sizeof(EffectInfoIn) == 0xC0, "EffectInfoIn");

enum {
  EFFECT_STATUS_INVALID,
  EFFECT_STATUS_NEW,
  EFFECT_STATUS_INITIALIZED,
  EFFECT_STATUS_USED,
  EFFECT_STATUS_REMOVED
};

typedef struct {
  u8 state, padding[15];
} EffectInfoOut;

typedef struct {
  EffectInfoOut status;
  u8 result_state[0x80];
} EffectInfoOutVer2;
_Static_assert(sizeof(EffectInfoOutVer2) == 0x90, "EffectInfoOutVer2");

/* the rings an aux effect shares with the game start with two of these, one per side */
typedef struct {
  u32 read_offset, write_offset, lost_sample_count, total_sample_count;
  u32 padding[12];
} AuxInfoDsp;

typedef struct {
  AuxInfoDsp cpu_info, dsp_info;
} AuxBufferInfo;
_Static_assert(sizeof(AuxBufferInfo) == 0x80, "AuxBufferInfo");

/* ==== mixes */
typedef struct {
  float volume;
  u32 sample_rate, buffer_count;
  u8 is_used, padding1[3];
  u32 mix_id, padding2, node_id, padding3[2];
  float mix[AUDREN_MAX_MIX_BUFFERS][AUDREN_MAX_MIX_BUFFERS]; /* [source][destination] */
  u32 dest_mix_id, dest_splitter_id, padding4;
} MixInfoIn;
_Static_assert(sizeof(MixInfoIn) == 0x930, "MixInfoIn");

/* ==== sinks */
enum {
  SINK_INVALID,
  SINK_DEVICE,
  SINK_CIRCULAR_BUFFER
};

typedef struct {
  char name[255];
  u8 padding1;
  u32 input_count;
  u8 inputs[AUDREN_MAX_CHANNELS], padding2;
  u8 downmix_enabled;
  float downmix[4]; /* gain of the front, center, lfe and back channels */
} DeviceSinkInfo;

typedef struct {
  u8 type, is_used, padding1[2];
  u32 node_id;
  u64 padding2[3];
  DeviceSinkInfo device;
  u8 padding3[4];
} SinkInfoIn;
_Static_assert(sizeof(SinkInfoIn) == 0x140, "SinkInfoIn");

typedef struct {
  u32 last_written_offset, padding[7];
} SinkInfoOut;
_Static_assert(sizeof(SinkInfoOut) == 0x20, "SinkInfoOut");

/* ==== the rest of the reply */
typedef struct {
  u32 written_size, padding[3];
} PerformanceInfoOut;

typedef struct {
  u8 error_info[0xB0];
} BehaviorInfoOut;

typedef struct {
  u64 elapsed_frame_count, padding;
} RenderInfoOut;
#pragma pack(pop)
#endif
