/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* nvdec: picks the decoder for a job. h.264 goes to OpenH264 and the vp9 of .webm movies to libvpx */
#include "video.h"
#include "nvdec.h"

#define CYCLE_COUNT 100000 /* any time will do */

/* players check it, and a status with only zeros reads as a frame that failed */
void nvdec_write_status(const Methods* m, u32 blocks, int failed) {
  u64 address = method_address(m, NVDEC_SET_NVDEC_STATUS_OFFSET);
  NvdecStatus status = { failed ? 0 : blocks, failed ? blocks : 0, CYCLE_COUNT, failed };
  u8* out = address ? iova_pointer(address, sizeof status) : NULL;
  if (out)
    memcpy(out, &status, sizeof status);
}

static const char* codec_name(u32 codec) {
  switch (codec) {
    case CODEC_VP9:
      return "VP9";
    case CODEC_VP8:
      return "VP8";
    case CODEC_HEVC:
      return "H.265";
  }
  return "non-H.264";
}

/* the job ends well and without a picture, so the game goes on after the movie */
static void skip_job(const Methods* m, u32 codec) {
  u32 width = 0, height = 0;
  const NvdecVp9Pic* pic =
      (const NvdecVp9Pic*)iova_pointer(method_address(m, NVDEC_SET_DRV_PIC_SETUP_OFFSET), 0x80);
  if (pic && codec == CODEC_VP9) {
    width = pic->width;
    height = pic->height;
  }
  nvdec_write_status(m, width && height ? ((width + 15) / 16) * ((height + 15) / 16) : 1, 0);
  LOG_FIRST(1, "video: the game plays an unsupported %s movie (%ux%u), it stays black\n", codec_name(codec),
            width, height);
}

void nvdec_execute(const Methods* m) {
  u32 codec = method(m, NVDEC_SET_APPLICATION_ID);
#ifdef SWR_HAVE_VP9
  if (vp9_decode(m))
    return;
#endif
  if (codec && codec != CODEC_H264)
    skip_job(m, codec);
  else
    h264_decode(m);
}
