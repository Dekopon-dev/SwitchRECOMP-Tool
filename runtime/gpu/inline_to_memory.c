/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* uploads whose data comes in the commands. the 3D and compute engines can do them too, with the same
   registers in the same place as this engine, so all of it uses the names of the 3D one */
#include "gpu.h"

#define UPLOAD_MAX (256ull << 20) /* bytes. a bigger one is garbage */
#define RUN 16 /* bytes in a row in a block linear image */

void inline_upload_start(GpuChannel* ch, const u32* regs) {
  InlineUpload* up = &ch->upload;
  u32 length = regs[M3D_LINE_LENGTH_IN], lines = regs[M3D_LINE_COUNT], block = regs[M3D_SET_DST_BLOCK_SIZE];
  u64 size = (u64)length * (lines ? lines : 1);
  *up = (InlineUpload){
    .data = up->data,
    .capacity = up->capacity,
    .size = size > UPLOAD_MAX ? 0 : (u32)size,
    .address = (u64)regs[M3D_OFFSET_OUT_UPPER] << 32 | regs[M3D_OFFSET_OUT],
    .is_pitch = FIELD(M3D_LAUNCH_DMA_DST_MEMORY_LAYOUT, regs[M3D_LAUNCH_DMA]) ==
                M3D_LAUNCH_DMA_DST_MEMORY_LAYOUT_PITCH,
    .pitch = regs[M3D_PITCH_OUT],
    .line_length = length,
    .line_count = lines,
    .block_height = FIELD(M3D_SET_DST_BLOCK_SIZE_HEIGHT, block),
    .block_depth = FIELD(M3D_SET_DST_BLOCK_SIZE_DEPTH, block),
    .width = regs[M3D_SET_DST_WIDTH],
    .height = regs[M3D_SET_DST_HEIGHT],
    .layer = regs[M3D_SET_DST_LAYER],
    .x = regs[M3D_SET_DST_ORIGIN_BYTES_X],
    .y = regs[M3D_SET_DST_ORIGIN_SAMPLES_Y],
  };
  if (up->capacity >= up->size)
    return;
  u8* data = realloc(up->data, up->size);
  if (!data) {
    up->size = 0;
    return;
  }
  up->data = data;
  up->capacity = up->size;
}

static void write_lines(const InlineUpload* up) {
  if (up->line_count <= 1 || !up->pitch || up->pitch == up->line_length) {
    gmem_write(up->address, up->data, up->size);
    return;
  }
  for (u32 y = 0; y < up->line_count; y++)
    gmem_write(up->address + (u64)y * up->pitch, up->data + (u64)y * up->line_length, up->line_length);
  gpu_mem_written(up->address, (u64)up->pitch * up->line_count);
}

static void write_image(const InlineUpload* up) {
  u32 lines = up->line_count ? up->line_count : 1;
  u32 width = up->width ? up->width : up->line_length, height = up->height ? up->height : lines;
  u64 end = 0;
  for (u32 y = 0; y < lines; y++)
    for (u32 x = 0, n; x < up->line_length; x += n) {
      u32 image_x = up->x + x;
      u64 offset = bl_offset(image_x, up->y + y, up->layer, width, height, up->block_height, up->block_depth);
      n = RUN - image_x % RUN;
      if (n > up->line_length - x)
        n = up->line_length - x;
      gmem_write(up->address + offset, up->data + (u64)y * up->line_length + x, n);
      if (offset + n > end)
        end = offset + n;
    }
  gpu_mem_written(up->address, end);
}

void inline_upload_data(GpuChannel* ch, u32 value) {
  InlineUpload* up = &ch->upload;
  u32 left = up->size - up->received;
  if (!left)
    return;
  u32 n = left < sizeof value ? left : sizeof value;
  memcpy(up->data + up->received, &value, n);
  up->received += n;
  if (up->received < up->size)
    return;
  if (up->is_pitch || (up->line_count <= 1 && !up->width)) /* one line without an image is a plain copy */
    write_lines(up);
  else
    write_image(up);
}

void kepler_i2m_method(GpuChannel* ch, u32 method, u32 value) {
  method %= ARRAY_LEN(ch->ri2m);
  ch->ri2m[method] = value;
  if (method == M3D_LAUNCH_DMA)
    inline_upload_start(ch, ch->ri2m);
  else if (method == M3D_LOAD_INLINE_DATA)
    inline_upload_data(ch, value);
}
