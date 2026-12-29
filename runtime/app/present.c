/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* a finished frame: to the renderer that's running, and then the wait of fps_limit */
#include "app.h"
#include "display.h"
#include "gpu_gl.h"
#include "snxvk_glue.h"

/* ============================================================ without a renderer */
static u32 bytes_per_pixel(u32 format) {
  return format == PIXEL_FORMAT_RGB_565 || format == PIXEL_FORMAT_RGBA_5551 ||
                 format == PIXEL_FORMAT_RGBA_4444
             ? 2
             : 4;
}

/* a channel of 4, 5 or 6 bits to 8, with its top bits again below */
static u32 widen(u32 value, int shift, int bits) {
  value = value >> shift & ((1u << bits) - 1);
  return value << (8 - bits) | value >> (2 * bits - 8);
}

static u32 rgba8(u32 pixel, u32 format) {
  switch (format) {
    case PIXEL_FORMAT_BGRA_8888:
      return (pixel & 0xFF00FF00u) | (pixel >> 16 & 0xFF) | (pixel & 0xFF) << 16;
    case PIXEL_FORMAT_RGB_565:
      return 0xFF000000u | widen(pixel, 11, 5) | widen(pixel, 5, 6) << 8 | widen(pixel, 0, 5) << 16;
    case PIXEL_FORMAT_RGBA_5551:
      return 0xFF000000u | widen(pixel, 11, 5) | widen(pixel, 6, 5) << 8 | widen(pixel, 1, 5) << 16;
    case PIXEL_FORMAT_RGBA_4444:
      return 0xFF000000u | widen(pixel, 12, 4) | widen(pixel, 8, 4) << 8 | widen(pixel, 4, 4) << 16;
  }
  return pixel;
}

void convert_to_rgba8(u64 address, u32 width, u32 height, u32 pitch, u32 layout, u32 block_height_log2,
                      u32 format, u32* out) {
  u32 bytes = bytes_per_pixel(format), row = width * bytes;
  size_t pixels = (size_t)width * height;
  u8* linear = malloc(pixels * bytes);
  if (layout == NV_LAYOUT_BLOCK_LINEAR || layout == NV_LAYOUT_TILED)
    deswizzle(linear, row, GP(address), row, height, block_height_log2);
  else
    for (u32 y = 0; y < height; y++)
      memcpy(linear + (size_t)y * row, GP(address + (u64)y * pitch), row);
  for (size_t i = 0; i < pixels; i++)
    out[i] = rgba8(bytes == 4 ? ((u32*)linear)[i] : ((u16*)linear)[i], format);
  free(linear);
}

static PMutex g_frame_lock;

void present_init(void) {
  pm_init(&g_frame_lock);
}

static void show_on_cpu(u64 address, const DisplayBuffer* b) {
  static u32* frame;
  static u32 width, height;
  pm_lock(&g_frame_lock);
  if (width != b->width || height != b->height) {
    width = b->width;
    height = b->height;
    free(frame);
    frame = malloc((size_t)width * height * 4);
  }
  convert_to_rgba8(address, width, height, b->pitch, b->layout, b->block_height_log2, b->pixel_format, frame);
  video_present_rgba(frame, (int)width, (int)height, (int)width);
  pm_unlock(&g_frame_lock);
}

/* ============================================================ fps_limit */
#define NS_PER_SECOND 1000000000ull
#define DEFAULT_FRAME_NS 16666667ull
#define POLL_NS 500000

static u64 frame_time(void) {
  return g_opt_fps >= 60 && g_opt_fps <= 240 ? NS_PER_SECOND / (u64)g_opt_fps : DEFAULT_FRAME_NS;
}

/* when the frame counts as shown: right on time, or now when it was late by more than a frame */
static u64 frame_mark(u64 last, u64 now, u64 period) {
  return last && now - last < 2 * period ? last + period : now;
}

static u64 g_last_frame; /* in real time */

/* a smooth recording counts guest time. with real time, a game that does a step per frame would run fast in
 * the video */
static void wait_guest_time(u64 period) {
  static u64 last;
  u64 start = plat_ns();
  while (last && guest_ns() < last + period && plat_ns() - start < NS_PER_SECOND)
    plat_sleep_ns(POLL_NS);
  last = frame_mark(last, guest_ns(), period);
  g_last_frame = plat_ns();
}

static void wait_real_time(u64 period) {
  u64 now = plat_ns();
  if (g_last_frame && now < g_last_frame + period)
    plat_sleep_ns((i64)(g_last_frame + period - now));
  g_last_frame = frame_mark(g_last_frame, plat_ns(), period);
}

static void limit_frame_rate(void) {
  if (g_slow_clock)
    wait_guest_time(frame_time());
  else if (g_opt_fps || g_recording) /* a recording without a limit would be sped up too */
    wait_real_time(frame_time());
}

/* ============================================================ */
void vi_show_buffer(const DisplayBuffer* b) {
  u64 address = nvmap_addr_by_id(b->nvmap_id);
  if (!address) {
    WARN("vi: buffer without memory (nvmap %u)\n", b->nvmap_id);
    return;
  }
  address += b->offset;
  if (g_snxvk_on)
    snxvk_present(address, b->width, b->height, b->pitch, b->layout, b->block_height_log2, b->pixel_format);
  else if (g_gl)
    gpu_gl_present_buffer(address, b->width, b->height, b->pitch, b->layout, b->block_height_log2,
                          b->pixel_format);
  else
    show_on_cpu(address, b);
  if (!g_frames && getenv("SWR_VT")) /* the slow clock without a recording, for tests */
    slow_clock_set(1);
  g_frames++;
  clock_frame();
  limit_frame_rate();
}
