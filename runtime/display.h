/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* from the game's buffer queue to the screen. names and values from libnx (display/types.h, nvidia/types.h)
 */
#ifndef SWR_DISPLAY_H
#define SWR_DISPLAY_H
#include "cpu.h"

enum { /* android's pixel formats, the ones nintendo's compositor takes */
  PIXEL_FORMAT_RGBA_8888 = 1,
  PIXEL_FORMAT_RGBX_8888 = 2,
  PIXEL_FORMAT_RGB_888 = 3,
  PIXEL_FORMAT_RGB_565 = 4,
  PIXEL_FORMAT_BGRA_8888 = 5,
  PIXEL_FORMAT_RGBA_5551 = 6,
  PIXEL_FORMAT_RGBA_4444 = 7,
};

enum {
  NV_LAYOUT_PITCH = 1,
  NV_LAYOUT_TILED = 2,
  NV_LAYOUT_BLOCK_LINEAR = 3
};

enum {
  TRANSFORM_FLIP_H = 1,
  TRANSFORM_FLIP_V = 2,
  TRANSFORM_ROT_90 = 4
};

typedef struct {
  u32 nvmap_id, offset;
  u32 width, height, pitch;
  u32 layout, block_height_log2;
  u32 pixel_format;
} DisplayBuffer;

/* a frame in guest memory as RGBA8 */
void convert_to_rgba8(u64 address, u32 width, u32 height, u32 pitch, u32 layout, u32 block_height_log2,
                      u32 pixel_format, u32* out);
/* shows it and waits for the frame limiter */
void vi_show_buffer(const DisplayBuffer* b);

/* what the game asked for in its last QueueBuffer, the presentation reads it: left, top, right, bottom */
extern volatile i32 g_vi_crop[4];
extern volatile u32 g_vi_transform;
#endif
