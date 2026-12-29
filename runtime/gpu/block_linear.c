/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the order of the bytes in textures. an image is made of gobs of 64 bytes by 8 lines, and blocks stack a
   power of two of them in height and depth */
#include "gpu.h"

enum {
  GOB_WIDTH = 64,
  GOB_HEIGHT = 8,
  GOB_SIZE = GOB_WIDTH * GOB_HEIGHT
};
enum {
  RUN = 16
}; /* bytes in a row that are together in both orders */

/* inside a gob the bits of x and y take turns: x5 y2 y1 x4 y0 x3 x2 x1 x0 */
static u32 gob_offset(u32 x, u32 y) {
  return (x & 32) << 3 | (y & 6) << 5 | (x & 16) << 1 | (y & 1) << 4 | (x & 15);
}

u64 bl_offset(u32 x_bytes, u32 y, u32 z, u32 width_bytes, u32 height, u32 block_height, u32 block_depth) {
  u32 gobs_wide = (width_bytes + GOB_WIDTH - 1) / GOB_WIDTH,
      gobs_high = (height + GOB_HEIGHT - 1) / GOB_HEIGHT;
  u32 height_mask = (1u << block_height) - 1, depth_mask = (1u << block_depth) - 1;
  u32 blocks_high = (gobs_high + height_mask) >> block_height;
  u32 gob_x = x_bytes / GOB_WIDTH, gob_y = y / GOB_HEIGHT;
  u64 block = ((u64)(z >> block_depth) * blocks_high + (gob_y >> block_height)) * gobs_wide + gob_x;
  u64 gob = (block << (block_height + block_depth)) + ((u64)(z & depth_mask) << block_height) +
            (gob_y & height_mask);
  return gob * GOB_SIZE + gob_offset(x_bytes % GOB_WIDTH, y % GOB_HEIGHT);
}

void deswizzle(u8* dst, u32 dst_pitch, const u8* src, u32 width_bytes, u32 height, u32 block_height) {
  for (u32 y = 0; y < height; y++)
    for (u32 x = 0; x < width_bytes; x += RUN)
      memcpy(dst + (u64)y * dst_pitch + x, src + bl_offset(x, y, 0, width_bytes, height, block_height, 0),
             width_bytes - x < RUN ? width_bytes - x : RUN);
}

void swizzle(u8* dst, const u8* src, u32 src_pitch, u32 width_bytes, u32 height, u32 block_height) {
  for (u32 y = 0; y < height; y++)
    for (u32 x = 0; x < width_bytes; x += RUN)
      memcpy(dst + bl_offset(x, y, 0, width_bytes, height, block_height, 0), src + (u64)y * src_pitch + x,
             width_bytes - x < RUN ? width_bytes - x : RUN);
}

u32 color_format_size(u32 format) {
  switch (format) {
    case M3D_SET_COLOR_TARGET_FORMAT_V_RF32_GF32_BF32_AF32:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RS32_GS32_BS32_AS32:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RU32_GU32_BU32_AU32:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RF32_GF32_BF32_X32:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RS32_GS32_BS32_X32:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RU32_GU32_BU32_X32:
      return 16;
    case M3D_SET_COLOR_TARGET_FORMAT_V_R16_G16_B16_A16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RN16_GN16_BN16_AN16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RS16_GS16_BS16_AS16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RU16_GU16_BU16_AU16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RF16_GF16_BF16_AF16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RF16_GF16_BF16_X16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RF32_GF32:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RS32_GS32:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RU32_GU32:
      return 8;
    case M3D_SET_COLOR_TARGET_FORMAT_V_R5G6B5:
    case M3D_SET_COLOR_TARGET_FORMAT_V_A1R5G5B5:
    case M3D_SET_COLOR_TARGET_FORMAT_V_X1R5G5B5:
    case M3D_SET_COLOR_TARGET_FORMAT_V_Z1R5G5B5:
    case M3D_SET_COLOR_TARGET_FORMAT_V_O1R5G5B5:
    case M3D_SET_COLOR_TARGET_FORMAT_V_G8R8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_GN8RN8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_GS8RS8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_GU8RU8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_R16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RN16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RS16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RU16:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RF16:
      return 2;
    case M3D_SET_COLOR_TARGET_FORMAT_V_R8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RN8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RS8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_RU8:
    case M3D_SET_COLOR_TARGET_FORMAT_V_A8:
      return 1;
  }
  return 4;
}
