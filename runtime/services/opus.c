/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* hwopus: Opus packets decoded with libopus. a build without it answers with silence of the right length,
   sonic 1 (sega ages) asks for the same packet forever when it gets 0 samples */
#include "services.h"
#include "audio.h"
#ifndef SWR_NO_OPUS
#include "opus.h"
#include "opus_multistream.h"
#endif

#define WORK_BUFFER_SIZE 0x10000 /* the game allocates it, libopus has its own memory */

/* HwopusHeader of libnx, in front of each packet and big endian */
typedef struct {
  u32 size, final_range;
} PacketHeader;

/* HwopusMultistreamState of libnx. the Ex commands have 8 more bytes before the mapping */
typedef struct {
  u32 sample_rate, channel_count, stream_count, stereo_stream_count;
} MultiStreamParameters;

#define MAPPING_OFFSET sizeof(MultiStreamParameters)
#define MAPPING_OFFSET_EX (MAPPING_OFFSET + 8)

typedef struct {
  void* decoder; /* NULL for silence */
  int multistream;
  u32 rate, channels;
} HwOpus;

/* ============================================================ libopus */
#ifndef SWR_NO_OPUS
static void create_decoder(HwOpus* h, const MultiStreamParameters* p, const u8* mapping) {
  static int logged, failures;
  int error = 0;
  h->decoder =
      p ? (void*)opus_multistream_decoder_create((opus_int32)h->rate, (int)h->channels, (int)p->stream_count,
                                                 (int)p->stereo_stream_count, mapping, &error)
        : (void*)opus_decoder_create((opus_int32)h->rate, (int)h->channels, &error);
  if (error)
    h->decoder = NULL;
  if (h->decoder) {
    if (logged++ < 2)
      LOG("audio: opus decoder %uHz, %u channels%s\n", h->rate, h->channels, p ? " (multistream)" : "");
  } else if (failures++ < 4)
    LOG("audio: opus decoder %uHz x%u could not be created (%d), the game gets silence\n", h->rate,
        h->channels, error);
}

static void destroy_decoder(HwOpus* h) {
  if (h->multistream)
    opus_multistream_decoder_destroy(h->decoder);
  else
    opus_decoder_destroy(h->decoder);
}

static void reset_decoder(HwOpus* h) {
  if (h->multistream)
    opus_multistream_decoder_ctl((OpusMSDecoder*)h->decoder, OPUS_RESET_STATE);
  else
    opus_decoder_ctl((OpusDecoder*)h->decoder, OPUS_RESET_STATE);
}

/* samples per channel, negative when the packet is bad */
static int decode_packet(HwOpus* h, const u8* packet, u32 size, i16* out, u64 out_size) {
  static int failures;
  int room = out ? (int)(out_size / (sizeof(i16) * h->channels)) : 0;
  int samples = h->multistream ? opus_multistream_decode(h->decoder, packet, (opus_int32)size, out, room, 0)
                               : opus_decode(h->decoder, packet, (opus_int32)size, out, room, 0);
  if (samples < 0 && failures++ < 4)
    LOG("audio: opus packet of %u bytes failed to decode (%d)\n", size, samples);
  return samples;
}
#else
static void create_decoder(HwOpus* h, const MultiStreamParameters* p, const u8* mapping) {
  (void)h, (void)p, (void)mapping;
}
static void destroy_decoder(HwOpus* h) {
  (void)h;
}
static void reset_decoder(HwOpus* h) {
  (void)h;
}
static int decode_packet(HwOpus* h, const u8* packet, u32 size, i16* out, u64 out_size) {
  (void)h, (void)packet, (void)size, (void)out, (void)out_size;
  return 0;
}
#endif

/* ============================================================ silence */
/* samples per channel in a packet, from its TOC byte (RFC 6716, section 3.1) */
static u32 packet_samples(const u8* packet, u32 size, u32 rate) {
  static const u32 silk_us[] = { 10000, 20000, 40000, 60000 };
  static const u32 hybrid_us[] = { 10000, 20000 };
  static const u32 celt_us[] = { 2500, 5000, 10000, 20000 };
  if (!size)
    return 0;
  u32 config = packet[0] >> 3, code = packet[0] & 3, frames;
  if (code == 0)
    frames = 1;
  else if (code < 3)
    frames = 2;
  else
    frames = size > 1 ? packet[1] & 0x3F : 0;
  u32 frame_us = config < 12   ? silk_us[config & 3]
                 : config < 16 ? hybrid_us[config & 1]
                               : celt_us[config & 3];
  return (u32)((u64)frames * frame_us * rate / 1000000);
}

static int write_silence(const HwOpus* h, const u8* packet, u32 size, u8* out, u64 out_size) {
  u32 samples = packet_samples(packet, size, h->rate);
  u64 bytes = (u64)samples * h->channels * sizeof(i16);
  if (out)
    memset(out, 0, bytes < out_size ? bytes : out_size);
  return (int)samples;
}

/* ============================================================ IHardwareOpusDecoder */
static u32 big_endian(u32 x) {
  return __builtin_bswap32(x);
}

static void out_decoded(IpcCtx* c, u32 consumed, u32 samples, int with_time) {
  out32(c, consumed);
  out32(c, samples);
  if (with_time)
    out64(c, 0);
}

static int decode_interleaved(HwOpus* h, IpcCtx* c, int with_time, int reset) {
  u64 in_size, out_size;
  const u8* in = input_buffer(c, 0, &in_size);
  u8* out = output_buffer(c, 0, &out_size);
  if (!in || in_size < sizeof(PacketHeader)) {
    out_decoded(c, 0, 0, with_time);
    return 0;
  }
  PacketHeader header;
  memcpy(&header, in, sizeof header);
  u32 size = big_endian(header.size);
  const u8* packet = in + sizeof header;
  if ((u64)size + sizeof header > in_size)
    return CODEC_RESULT_INVALID_PACKET;
  int samples;
  if (h->decoder) {
    if (reset)
      reset_decoder(h);
    samples = decode_packet(h, packet, size, (i16*)out, out_size);
  } else
    samples = write_silence(h, packet, size, out, out_size);
  if (samples < 0)
    return CODEC_RESULT_INVALID_PACKET;
  out_decoded(c, size + sizeof header, (u32)samples, with_time);
  return 0;
}

static int hardware_opus_decoder(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IHardwareOpusDecoder_DecodeInterleavedOld:
    case IHardwareOpusDecoder_DecodeInterleavedForMultiStreamOld:
      return decode_interleaved(o->data, c, 0, 0);
    case IHardwareOpusDecoder_DecodeInterleavedWithPerfOld:
    case IHardwareOpusDecoder_DecodeInterleavedForMultiStreamWithPerfOld:
      return decode_interleaved(o->data, c, 1, 0);
    case IHardwareOpusDecoder_DecodeInterleavedWithPerfAndResetOld:
    case IHardwareOpusDecoder_DecodeInterleavedForMultiStreamWithPerfAndResetOld:
    case IHardwareOpusDecoder_DecodeInterleaved:
    case IHardwareOpusDecoder_DecodeInterleavedForMultiStream:
      return decode_interleaved(o->data, c, 1, in32(c, 0) & 1);
  }
  return 0;
}

static void hardware_opus_decoder_destroy(SvcObj* o) {
  HwOpus* h = o->data;
  if (h->decoder)
    destroy_decoder(h);
}

/* ============================================================ hwopus */
/* multistream is NULL for a plain decoder */
static void open_decoder(IpcCtx* c, u32 rate, u32 channels, const u8* multistream, u64 mapping_offset) {
  SvcObj* o = svcobj_new("IHardwareOpusDecoder", hardware_opus_decoder, sizeof(HwOpus));
  HwOpus* h = o->data;
  o->destroy = hardware_opus_decoder_destroy;
  MultiStreamParameters p;
  if (multistream) {
    memcpy(&p, multistream, sizeof p);
    h->multistream = 1;
    h->rate = p.sample_rate;
    h->channels = p.channel_count ? p.channel_count : 2;
    create_decoder(h, &p, multistream + mapping_offset);
  } else {
    h->rate = rate ? rate : SWR_AUDIO_RATE;
    h->channels = channels ? channels : 2;
    create_decoder(h, NULL, NULL);
  }
  out_obj(c, o);
}

static void open_multistream(IpcCtx* c, u64 mapping_offset) {
  u64 size;
  const u8* parameters = input_buffer(c, 0, &size);
  if (parameters && size < sizeof(MultiStreamParameters))
    parameters = NULL;
  open_decoder(c, 0, 0, parameters, mapping_offset);
}

static int hardware_opus_decoder_manager(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IHardwareOpusDecoderManager_OpenHardwareOpusDecoder:
    case IHardwareOpusDecoderManager_OpenHardwareOpusDecoderEx:
      open_decoder(c, in32(c, 0), in32(c, 4), NULL, 0);
      return 0;
    case IHardwareOpusDecoderManager_OpenHardwareOpusDecoderForMultiStream:
      open_multistream(c, MAPPING_OFFSET);
      return 0;
    case IHardwareOpusDecoderManager_OpenHardwareOpusDecoderForMultiStreamEx:
      open_multistream(c, MAPPING_OFFSET_EX);
      return 0;
    case IHardwareOpusDecoderManager_GetWorkBufferSize:
    case IHardwareOpusDecoderManager_GetWorkBufferSizeForMultiStream:
    case IHardwareOpusDecoderManager_GetWorkBufferSizeEx:
    case IHardwareOpusDecoderManager_GetWorkBufferSizeForMultiStreamEx:
    case IHardwareOpusDecoderManager_GetWorkBufferSizeExEx:
    case IHardwareOpusDecoderManager_GetWorkBufferSizeForMultiStreamExEx:
      out32(c, WORK_BUFFER_SIZE);
      return 0;
  }
  return empty_ok(o, c);
}

static SvcObj* new_hwopus(void) {
  return svcobj_new("hwopus", hardware_opus_decoder_manager, 0);
}

void opus_init(void) {
  static const ServiceEntry list[] = { { "hwopus", new_hwopus } };
  REGISTER_SERVICES(list);
}
