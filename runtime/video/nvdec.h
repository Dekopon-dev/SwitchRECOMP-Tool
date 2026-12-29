/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the methods of nvdec and the structures it reads, with the names from NVIDIA's open-gpu-doc (clc5b0.h and
   nvdec_drv.h) */
#ifndef SWR_NVDEC_H
#define SWR_NVDEC_H
#include "cpu.h"

enum { /* byte offsets, without the NVC5B0_ in front */
  NVDEC_SET_APPLICATION_ID = 0x200,
  NVDEC_EXECUTE = 0x300,
  NVDEC_SET_CONTROL_PARAMS = 0x400,
  NVDEC_SET_DRV_PIC_SETUP_OFFSET = 0x404,
  NVDEC_SET_IN_BUF_BASE_OFFSET = 0x408,
  NVDEC_SET_NVDEC_STATUS_OFFSET = 0x424,
  NVDEC_SET_DISPLAY_BUF_LUMA_OFFSET = 0x428,
  NVDEC_SET_PICTURE_LUMA_OFFSET3 = 0x43C,
};

enum { /* SET_APPLICATION_ID, and SET_CONTROL_PARAMS_CODEC_TYPE in its low bits */
  CODEC_H264 = 3,
  CODEC_VP8 = 5,
  CODEC_HEVC = 7,
  CODEC_VP9 = 9,
};
#define NVDEC_SET_CONTROL_PARAMS_CODEC_TYPE_MASK 0xF

typedef struct { /* nvdec_h264_pic_s, up to the lossless flags */
  u32 encryption_params[13];
  u8 eos[16];
  u8 explicitEOSPresentFlag, hint_dump_en, reserved0[2];
  u32 stream_len, slice_count, mbhist_buffer_size, gptimer_timeout_value;
  u32 log2_max_pic_order_cnt_lsb_minus4, delta_pic_order_always_zero_flag, frame_mbs_only_flag;
  u32 PicWidthInMbs, FrameHeightInMbs;
  u32 surface_format;
  u32 entropy_coding_mode_flag, pic_order_present_flag;
  u32 num_ref_idx_l0_active_minus1, num_ref_idx_l1_active_minus1;
  u32 deblocking_filter_control_present_flag, redundant_pic_cnt_present_flag, transform_8x8_mode_flag;
  u32 pitch_luma, pitch_chroma;
  u32 luma_top_offset, luma_bot_offset, luma_frame_offset;
  u32 chroma_top_offset, chroma_bot_offset, chroma_frame_offset;
  u32 HistBufferSize;
  u32 MbaffFrameFlag : 1, direct_8x8_inference_flag : 1, weighted_pred_flag : 1,
      constrained_intra_pred_flag : 1;
  u32 ref_pic_flag : 1, field_pic_flag : 1, bottom_field_flag : 1, second_field : 1;
  u32 log2_max_frame_num_minus4 : 4, chroma_format_idc : 2, pic_order_cnt_type : 2;
  i32 pic_init_qp_minus26 : 6, chroma_qp_index_offset : 5, second_chroma_qp_index_offset : 5;
  u32 weighted_bipred_idc : 2, CurrPicIdx : 7, CurrColIdx : 5, frame_num : 16, frame_surfaces : 1;
  u32 output_memory_layout : 1;
  i32 CurrFieldOrderCnt[2];
  u32 dpb[16][4];
  u8 WeightScale[6][16]; /* in raster order */
  u8 WeightScale8x8[2][64];
  u8 num_inter_view_refs_lX[2], reserved1[14], inter_view_refidx_lX[2][16];
  u32 lossless_ipred8x8_filter_enable : 1, qpprime_y_zero_transform_bypass_flag : 1, reserved2 : 30;
} NvdecH264Pic;
_Static_assert(offsetof(NvdecH264Pic, stream_len) == 0x48, "NvdecH264Pic");
_Static_assert(offsetof(NvdecH264Pic, WeightScale) == 0x1C0, "NvdecH264Pic");
_Static_assert(sizeof(NvdecH264Pic) == 0x2D4, "NvdecH264Pic");

typedef struct { /* the start of nvdec_vp9_pic_s */
  u32 wrapped_session_key[4], wrapped_content_key[4], initialization_vector[4];
  u32 stream_len;
  u32 enable_encryption, encryption, gptimer_timeout_value, surface_format, Vp9BsdCtrlOffset;
  struct {
    u16 width, height, stride[2];
  } ref[3]; /* last, golden, alt */
  u16 width, height, framestride[2];
} NvdecVp9Pic;
_Static_assert(offsetof(NvdecVp9Pic, stream_len) == 0x30, "NvdecVp9Pic");
_Static_assert(offsetof(NvdecVp9Pic, width) == 0x60, "NvdecVp9Pic");

typedef struct { /* the start of nvdec_status_s */
  u32 mbs_correctly_decoded, mbs_in_error, cycle_count, error_status;
} NvdecStatus;
#endif
