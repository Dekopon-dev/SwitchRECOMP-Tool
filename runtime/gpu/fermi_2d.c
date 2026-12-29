/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the 2D engine, which copies a rectangle of an image to another one and can change its size */
#include "gpu.h"
#include "gpu_gl.h"

static Surf2D dst_surface(const u32* r) {
  return (Surf2D){
    .format = r[M2D_SET_DST_FORMAT],
    .linear = r[M2D_SET_DST_MEMORY_LAYOUT],
    .bh = FIELD(M2D_SET_DST_BLOCK_SIZE_HEIGHT, r[M2D_SET_DST_BLOCK_SIZE]),
    .pitch = r[M2D_SET_DST_PITCH],
    .width = r[M2D_SET_DST_WIDTH],
    .height = r[M2D_SET_DST_HEIGHT],
    .addr = (u64)r[M2D_SET_DST_OFFSET_UPPER] << 32 | r[M2D_SET_DST_OFFSET_LOWER],
  };
}

static Surf2D src_surface(const u32* r) {
  return (Surf2D){
    .format = r[M2D_SET_SRC_FORMAT],
    .linear = r[M2D_SET_SRC_MEMORY_LAYOUT],
    .bh = FIELD(M2D_SET_SRC_BLOCK_SIZE_HEIGHT, r[M2D_SET_SRC_BLOCK_SIZE]),
    .pitch = r[M2D_SET_SRC_PITCH],
    .width = r[M2D_SET_SRC_WIDTH],
    .height = r[M2D_SET_SRC_HEIGHT],
    .addr = (u64)r[M2D_SET_SRC_OFFSET_UPPER] << 32 | r[M2D_SET_SRC_OFFSET_LOWER],
  };
}

/* 32 bits for each side of the point */
static double fixed_point(u32 integer, u32 fraction) {
  return (double)(i64)((u64)integer << 32 | fraction) / 4294967296.0;
}

static u64 pixel_address(const Surf2D* s, u32 x_bytes, u32 y, u32 pixel_size) {
  if (s->linear)
    return s->addr + (u64)y * s->pitch + x_bytes;
  return s->addr + bl_offset(x_bytes, y, 0, s->width * pixel_size, s->height, s->bh, 0);
}

/* pixel by pixel, for what the renderer doesn't take */
static void copy_pixels(const Surf2D* src, const Surf2D* dst, i32 x0, i32 y0, i32 width, i32 height,
                        double src_x, double src_y, double step_x, double step_y) {
  u32 size = color_format_size(src->format);
  u8 pixel[16];
  for (i32 y = 0; y < height; y++)
    for (i32 x = 0; x < width; x++) {
      u32 sx = (u32)(src_x + step_x * x), sy = (u32)(src_y + step_y * y);
      gmem_read(pixel_address(src, sx * size, sy, size), pixel, size);
      gmem_write(pixel_address(dst, (u32)(x0 + x) * size, (u32)(y0 + y), size), pixel, size);
    }
}

static void run_blit(const u32* r) {
  Surf2D src = src_surface(r), dst = dst_surface(r);
  i32 x = (i32)r[M2D_SET_PIXELS_FROM_MEMORY_DST_X0], y = (i32)r[M2D_SET_PIXELS_FROM_MEMORY_DST_Y0];
  i32 width = (i32)r[M2D_SET_PIXELS_FROM_MEMORY_DST_WIDTH],
      height = (i32)r[M2D_SET_PIXELS_FROM_MEMORY_DST_HEIGHT];
  double step_x =
      fixed_point(r[M2D_SET_PIXELS_FROM_MEMORY_DU_DX_INT], r[M2D_SET_PIXELS_FROM_MEMORY_DU_DX_FRAC]);
  double step_y =
      fixed_point(r[M2D_SET_PIXELS_FROM_MEMORY_DV_DY_INT], r[M2D_SET_PIXELS_FROM_MEMORY_DV_DY_FRAC]);
  double src_x =
      fixed_point(r[M2D_SET_PIXELS_FROM_MEMORY_SRC_X0_INT], r[M2D_SET_PIXELS_FROM_MEMORY_SRC_X0_FRAC]);
  double src_y = fixed_point(r[M2D_PIXELS_FROM_MEMORY_SRC_Y0_INT], r[M2D_SET_PIXELS_FROM_MEMORY_SRC_Y0_FRAC]);
  u32 mode = r[M2D_SET_PIXELS_FROM_MEMORY_SAMPLE_MODE];
  if (FIELD(M2D_SET_PIXELS_FROM_MEMORY_SAMPLE_MODE_ORIGIN, mode) ==
      M2D_SET_PIXELS_FROM_MEMORY_SAMPLE_MODE_ORIGIN_CENTER) { /* the coordinates are of the centers of the
                                                                 pixels */
    src_x = src_x - step_x * 0.5 < 0 ? 0 : src_x - step_x * 0.5;
    src_y = src_y - step_y * 0.5 < 0 ? 0 : src_y - step_y * 0.5;
  }
  if (r3d_blit(&src, &dst, x, y, width, height, src_x, src_y, step_x, step_y))
    return;
  if (g_gl) {
    gpu_gl_rt_flush(src.addr);
    gpu_gl_rt_flush(dst.addr);
  }
  copy_pixels(&src, &dst, x, y, width, height, src_x, src_y, step_x, step_y);
  if (g_gl)
    gpu_gl_rt_reload(dst.addr);
}

void fermi2d_method(GpuChannel* ch, u32 method, u32 value) {
  method %= ARRAY_LEN(ch->r2d);
  ch->r2d[method] = value;
  if (method == M2D_PIXELS_FROM_MEMORY_SRC_Y0_INT) /* the last one that the driver writes starts it */
    run_blit(ch->r2d);
}
