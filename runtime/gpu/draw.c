/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* gives the work of the 3D engine to the OpenGL renderer. without one there are only clears, done by the cpu
 */
#include "gpu.h"
#include "gpu_gl.h"

/* ============================================================ clears without a renderer */
static u32 pack_rgba8(const float* color, int is_bgra) {
  static const u8 order[2][4] = { { 0, 1, 2, 3 }, { 2, 1, 0, 3 } };
  u32 pixel = 0;
  for (int i = 0; i < 4; i++) {
    float v = color[order[is_bgra][i]];
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    pixel |= (u32)(v * 255.f + 0.5f) << (i * 8);
  }
  return pixel;
}

/* a color for the formats of 4 bytes, and zeros for the others */
static void clear_target(const u32* r, u32 target) {
  u64 address = (u64)r[M3D_SET_COLOR_TARGET_A(target)] << 32 | r[M3D_SET_COLOR_TARGET_B(target)];
  u32 width = r[M3D_SET_COLOR_TARGET_WIDTH(target)], height = r[M3D_SET_COLOR_TARGET_HEIGHT(target)];
  u32 format = r[M3D_SET_COLOR_TARGET_FORMAT(target)], memory = r[M3D_SET_COLOR_TARGET_MEMORY(target)];
  u32 size = color_format_size(format);
  if (!address || !width || !height)
    return;
  int is_pitch =
      FIELD(M3D_SET_COLOR_TARGET_MEMORY_LAYOUT, memory) == M3D_SET_COLOR_TARGET_MEMORY_LAYOUT_PITCH;
  u32 line_size = is_pitch ? width : width * size; /* with a pitch, the width is in bytes */
  float color[4];
  memcpy(color, &r[M3D_SET_COLOR_CLEAR_VALUE(0)], sizeof color);
  u32 pixel = pack_rgba8(color, format == M3D_SET_COLOR_TARGET_FORMAT_V_A8R8G8B8 ||
                                    format == M3D_SET_COLOR_TARGET_FORMAT_V_A8RL8GL8BL8);
  u8* line = calloc(1, line_size + sizeof pixel);
  for (u32 x = 0; size == sizeof pixel && x < line_size; x += sizeof pixel)
    memcpy(line + x, &pixel, sizeof pixel);
  for (u32 y = 0; y < height; y++) {
    if (is_pitch) {
      gmem_write(address + (u64)y * width, line, line_size / size * size);
      continue;
    }
    for (u32 x = 0; x < line_size; x += 16)
      gmem_write(address + bl_offset(x, y, 0, line_size, height,
                                     FIELD(M3D_SET_COLOR_TARGET_MEMORY_BLOCK_HEIGHT, memory), 0),
                 line + x, line_size - x < 16 ? line_size - x : 16);
  }
  free(line);
}

void r3d_clear(GpuChannel* ch, u32 value) {
  if (g_gl)
    r3d_clear_gl(ch, value);
  else if (FIELD(M3D_CLEAR_SURFACE_R_ENABLE, value) || FIELD(M3D_CLEAR_SURFACE_G_ENABLE, value) ||
           FIELD(M3D_CLEAR_SURFACE_B_ENABLE, value) || FIELD(M3D_CLEAR_SURFACE_A_ENABLE, value))
    clear_target(ch->r3d, FIELD(M3D_CLEAR_SURFACE_MRT_SELECT, value));
}

/* ============================================================ the rest */
void r3d_draw(GpuChannel* ch, int indexed, u32 topology, u32 first, u32 count, u32 base_vertex,
              u32 base_instance, u32 instances) {
  if (g_gl)
    r3d_draw_gl(ch, indexed, topology, first, count, base_vertex, base_instance, instances);
  else
    g_draws++;
}

void r3d_const_upload(GpuChannel* ch, u32 value) {
  u32* r = ch->r3d;
  u64 buffer = (u64)r[M3D_SET_CONSTANT_BUFFER_SELECTOR_B] << 32 | r[M3D_SET_CONSTANT_BUFFER_SELECTOR_C];
  gmem_w32(buffer + r[M3D_LOAD_CONSTANT_BUFFER_OFFSET], value);
  r[M3D_LOAD_CONSTANT_BUFFER_OFFSET] += sizeof value;
}

void r3d_cb_bind(GpuChannel* ch, int stage, u32 value) {
  if (g_gl)
    r3d_cb_bind_gl(ch, stage, value);
}

int r3d_blit(Surf2D* src, Surf2D* dst, int dx, int dy, int dw, int dh, double sx, double sy, double sdx,
             double sdy) {
  return g_gl && r3d_blit_gl(src, dst, dx, dy, dw, dh, sx, sy, sdx, sdy);
}
