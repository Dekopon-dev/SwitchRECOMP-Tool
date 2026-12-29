/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* h.264 for nvdec. the engine gets the headers of the stream already parsed, so this writes them again as an
   SPS and a PPS (ITU-T H.264, 7.3.2) and gives those and the slices to OpenH264 */
#include "video.h"
#include "nvdec.h"
#ifdef SWR_NO_H264
void h264_decode(const Methods* m) {
  (void)m;
  LOG_FIRST(1, "video: this build has no H.264 decoder (the game's videos stay black)\n");
}
#else
#include "wels/codec_api.h"

#define STREAM_MAX (16u << 20)

/* ============================================================ writing the headers */
typedef struct {
  u8 data[1024];
  u32 size;
  u32 pending; /* bits of the byte that isn't full */
  int count;
} BitWriter;

static void put_bit(BitWriter* w, u32 bit) {
  w->pending = w->pending << 1 | (bit & 1);
  if (++w->count < 8)
    return;
  if (w->size < sizeof w->data)
    w->data[w->size++] = (u8)w->pending;
  w->pending = 0;
  w->count = 0;
}

static void put_bits(BitWriter* w, u32 value, int count) {
  while (count-- > 0)
    put_bit(w, value >> count);
}

/* ue(v) and se(v) of the standard, exp-golomb codes */
static void put_ue(BitWriter* w, u32 value) {
  int zeros = value + 1 ? 31 - __builtin_clz(value + 1) : 0;
  put_bits(w, 0, zeros);
  put_bits(w, value + 1, zeros + 1);
}

static void put_se(BitWriter* w, i32 value) {
  put_ue(w, value > 0 ? (u32)(2 * value - 1) : (u32)(-2 * value));
}

static void put_trailing_bits(BitWriter* w) {
  put_bit(w, 1);
  while (w->count)
    put_bit(w, 0);
}

/* the order in which a scaling list is written */
static const u8 g_zigzag_4x4[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
static const u8 g_zigzag_8x8[64] = { 0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                     12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                     35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                     58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

static void put_scaling_list(BitWriter* w, const u8* raster, const u8* zigzag, int count) {
  int last = 8;
  put_bit(w, 1); /* pic_scaling_list_present_flag */
  for (int i = 0; i < count; i++) {
    put_se(w, (i8)(raster[zigzag[i]] - last)); /* the difference goes modulo 256 */
    last = raster[zigzag[i]];
  }
}

enum {
  PROFILE_IDC_HIGH = 100,
  LEVEL_IDC_5_1 = 51,
  REF_FRAMES_MAX = 16
};

/* always high profile, the picture may use the 8x8 transform and scaling lists */
static void write_sps(BitWriter* w, const NvdecH264Pic* pic) {
  u32 width = pic->PicWidthInMbs, height = pic->FrameHeightInMbs;
  if (!pic->frame_mbs_only_flag)
    height /= 2;
  put_bits(w, PROFILE_IDC_HIGH, 8);
  put_bits(w, 0, 8); /* constraint flags */
  put_bits(w, LEVEL_IDC_5_1, 8);
  put_ue(w, 0); /* seq_parameter_set_id */
  put_ue(w, pic->chroma_format_idc ? pic->chroma_format_idc : 1);
  put_ue(w, 0); /* bit_depth_luma_minus8 */
  put_ue(w, 0); /* bit_depth_chroma_minus8 */
  put_bit(w, pic->qpprime_y_zero_transform_bypass_flag);
  put_bit(w, 0); /* seq_scaling_matrix_present_flag */
  put_ue(w, pic->log2_max_frame_num_minus4);
  put_ue(w, pic->pic_order_cnt_type);
  if (pic->pic_order_cnt_type == 0)
    put_ue(w, pic->log2_max_pic_order_cnt_lsb_minus4);
  else if (pic->pic_order_cnt_type == 1) {
    put_bit(w, pic->delta_pic_order_always_zero_flag);
    put_se(w, 0); /* offset_for_non_ref_pic */
    put_se(w, 0); /* offset_for_top_to_bottom_field */
    put_ue(w, 0); /* num_ref_frames_in_pic_order_cnt_cycle */
  }
  put_ue(w, REF_FRAMES_MAX);
  put_bit(w, 0); /* gaps_in_frame_num_value_allowed_flag */
  put_ue(w, width ? width - 1 : 0);
  put_ue(w, height ? height - 1 : 0);
  put_bit(w, pic->frame_mbs_only_flag);
  if (!pic->frame_mbs_only_flag)
    put_bit(w, pic->MbaffFrameFlag);
  put_bit(w, pic->direct_8x8_inference_flag);
  put_bit(w, 0); /* frame_cropping_flag */
  put_bit(w, 0); /* vui_parameters_present_flag */
  put_trailing_bits(w);
}

static void write_pps(BitWriter* w, const NvdecH264Pic* pic) {
  put_ue(w, 0); /* pic_parameter_set_id */
  put_ue(w, 0); /* seq_parameter_set_id */
  put_bit(w, pic->entropy_coding_mode_flag);
  put_bit(w, pic->pic_order_present_flag);
  put_ue(w, 0); /* num_slice_groups_minus1 */
  put_ue(w, pic->num_ref_idx_l0_active_minus1);
  put_ue(w, pic->num_ref_idx_l1_active_minus1);
  put_bit(w, pic->weighted_pred_flag);
  put_bits(w, pic->weighted_bipred_idc, 2);
  put_se(w, pic->pic_init_qp_minus26);
  put_se(w, 0); /* pic_init_qs_minus26 */
  put_se(w, pic->chroma_qp_index_offset);
  put_bit(w, pic->deblocking_filter_control_present_flag);
  put_bit(w, pic->constrained_intra_pred_flag);
  put_bit(w, pic->redundant_pic_cnt_present_flag);
  put_bit(w, pic->transform_8x8_mode_flag);
  put_bit(w, 1); /* pic_scaling_matrix_present_flag */
  for (int i = 0; i < 6; i++)
    put_scaling_list(w, pic->WeightScale[i], g_zigzag_4x4, 16);
  if (pic->transform_8x8_mode_flag)
    for (int i = 0; i < 2; i++)
      put_scaling_list(w, pic->WeightScale8x8[i], g_zigzag_8x8, 64);
  put_se(w, pic->second_chroma_qp_index_offset);
  put_trailing_bits(w);
}

/* ============================================================ the stream for OpenH264 */
enum { /* nal_unit_type, with nal_ref_idc 3 above it */
  HEADER_SPS = 3 << 5 | 7,
  HEADER_PPS = 3 << 5 | 8,
};

typedef struct {
  u8* data;
  u32 size, capacity;
} Buffer;

static void reserve(Buffer* b, u32 extra) {
  if (b->size + extra <= b->capacity)
    return;
  b->capacity = b->size + extra;
  b->data = realloc(b->data, b->capacity);
}

static void append(Buffer* b, const void* data, u32 size) {
  reserve(b, size);
  memcpy(b->data + b->size, data, size);
  b->size += size;
}

static const u8 g_start_code[4] = { 0, 0, 0, 1 };

/* two zeros and a byte up to 3 would read as a start code, so a 3 goes in the middle */
static void append_header(Buffer* b, u8 type, const BitWriter* w) {
  static const u8 emulation_prevention = 3;
  int zeros = 0;
  append(b, g_start_code, 4);
  append(b, &type, 1);
  for (u32 i = 0; i < w->size; i++) {
    if (zeros == 2 && w->data[i] <= 3) {
      append(b, &emulation_prevention, 1);
      zeros = 0;
    }
    append(b, &w->data[i], 1);
    zeros = w->data[i] ? 0 : zeros + 1;
  }
}

static u32 read_be32(const u8* p) {
  return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static int has_start_code(const u8* p) {
  return !p[0] && !p[1] && (p[2] == 1 || (!p[2] && p[3] == 1));
}

/* mp4 files have the size of each unit in front of it in place of a start code */
static int has_lengths(const u8* p, u32 size) {
  u64 offset = 0;
  while (offset + 4 <= size) {
    u32 length = read_be32(p + offset);
    if (!length || offset + 4 + length > size || (p[offset + 4] & 0x80)) /* forbidden_zero_bit */
      return 0;
    offset += 4 + length;
  }
  return offset == size;
}

static void append_slices(Buffer* b, const u8* p, u32 size) {
  if (has_start_code(p))
    append(b, p, size);
  else if (has_lengths(p, size))
    for (u32 offset = 0; offset < size;) {
      u32 length = read_be32(p + offset);
      append(b, g_start_code, 4);
      append(b, p + offset + 4, length);
      offset += 4 + length;
    }
  else {
    append(b, g_start_code + 1, 3);
    append(b, p, size);
  }
}

/* the headers only go in when they change, OpenH264 starts over with each SPS */
static void append_headers(Buffer* b, const NvdecH264Pic* pic) {
  static Buffer last, now;
  BitWriter sps = { 0 }, pps = { 0 };
  write_sps(&sps, pic);
  write_pps(&pps, pic);
  now.size = 0;
  append_header(&now, HEADER_SPS, &sps);
  append_header(&now, HEADER_PPS, &pps);
  if (now.size == last.size && !memcmp(now.data, last.data, now.size))
    return;
  append(b, now.data, now.size);
  last.size = 0;
  append(&last, now.data, now.size);
}

/* ============================================================ decoding */
static ISVCDecoder* open_decoder(void) {
  static ISVCDecoder* decoder;
  static int failed;
  if (decoder || failed)
    return failed ? NULL : decoder;
  failed = 1;
  if (WelsCreateDecoder(&decoder) || !decoder) {
    LOG("video: OpenH264 decoder could not be created\n");
    return NULL;
  }
  SDecodingParam p = { .sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC,
                       .eEcActiveIdc = ERROR_CON_SLICE_COPY };
  if ((*decoder)->Initialize(decoder, &p)) {
    LOG("video: OpenH264 decoder initialize failed\n");
    return NULL;
  }
  failed = 0;
  LOG("video: H.264 decoder ready (OpenH264, NVDEC jobs are decoded on the CPU)\n");
  return decoder;
}

static void keep_picture(unsigned char** planes, const SSysMEMBuffer* info) {
  u32 width = (u32)info->iWidth, height = (u32)info->iHeight;
  if (!picture_begin(width, height))
    return;
  for (u32 y = 0; y < height; y++)
    memcpy(g_picture.luma + (size_t)y * width, planes[0] + (size_t)y * info->iStride[0], width);
  for (u32 y = 0; y < height / 2; y++) {
    u8* out = g_picture.chroma + (size_t)y * width;
    const u8* u = planes[1] + (size_t)y * info->iStride[1];
    const u8* v = planes[2] + (size_t)y * info->iStride[1];
    for (u32 x = 0; x < width / 2; x++) {
      out[2 * x] = u[x];
      out[2 * x + 1] = v[x];
    }
  }
  g_pictures_decoded++;
}

static void log_job(const NvdecH264Pic* pic, u32 state, int has_picture) {
  static int logged;
  static u32 jobs;
  if (++jobs % 120 == 0)
    LOG("video: %u NVDEC jobs so far, %u pictures decoded\n", jobs, g_pictures_decoded);
  if (logged < 3 || (state && logged < 8)) {
    logged++;
    LOG("video: NVDEC H.264 job: %ux%u MBs, %u bytes, decoder state %x, picture %s (%ux%u)\n",
        pic->PicWidthInMbs, pic->FrameHeightInMbs, pic->stream_len, state, has_picture ? "out" : "pending",
        g_picture.width, g_picture.height);
  }
}

void h264_decode(const Methods* m) {
  static Buffer stream;
  u64 pic_address = method_address(m, NVDEC_SET_DRV_PIC_SETUP_OFFSET);
  u64 slices_address = method_address(m, NVDEC_SET_IN_BUF_BASE_OFFSET);
  ISVCDecoder* decoder = open_decoder();
  if (!decoder)
    return;
  const NvdecH264Pic* pic = (const NvdecH264Pic*)iova_pointer(pic_address, 0x300);
  if (!pic) {
    LOG_FIRST(4, "video: NVDEC picture setup at iova %llx not mapped\n", (unsigned long long)pic_address);
    return;
  }
  if (!pic->stream_len || pic->stream_len > STREAM_MAX)
    return;
  const u8* slices = iova_pointer(slices_address, pic->stream_len);
  if (!slices) {
    LOG_FIRST(4, "video: NVDEC bitstream at iova %llx (%u bytes) not mapped\n",
              (unsigned long long)slices_address, pic->stream_len);
    return;
  }
  stream.size = 0;
  append_headers(&stream, pic);
  append_slices(&stream, slices, pic->stream_len);

  unsigned char* planes[3] = { 0 };
  SBufferInfo info = { 0 };
  DECODING_STATE state =
      (*decoder)->DecodeFrameNoDelay(decoder, stream.data, (int)stream.size, planes, &info);
  int has_picture = info.iBufferStatus == 1;
  if (has_picture && planes[0])
    keep_picture(planes, &info.UsrData.sSystemBuffer);
  nvdec_write_status(m, pic->PicWidthInMbs * pic->FrameHeightInMbs, state != 0);
  log_job(pic, (u32)state, has_picture);
}
#endif
