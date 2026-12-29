/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the copy engine: moves lines between plain memory (pitch) and images (block linear) */
#include "gpu.h"
#include "gpu_gl.h"

#define SURFACE_MAX (256ull << 20) /* bytes, a bigger one is garbage */
#define RUN 16 /* bytes in a row in a block linear image */

volatile u64 g_dma_copies;

/* one side of a copy. widths and x in bytes */
typedef struct {
  u64 address;
  int is_pitch;
  u32 pitch;
  u32 x, y, layer, width, height, block_height, block_depth;
  u8* host; /* the whole image, when it's contiguous */
  u64 host_size;
} Side;

typedef struct {
  Side src, dst;
  u32 line_length, line_count; /* bytes and lines */
  int is_fill; /* the pixels are all SET_REMAP_CONST_A */
} Copy;

/* ============================================================ images */
static u64 image_size(const Side* s, u32 depth) {
  u32 lines = 8u << s->block_height;
  return ((s->width + 63) & ~63ull) * ((u64)(s->height + lines - 1) / lines * lines) * depth;
}

/* copying with a host pointer saves a translation and a write record every 16 bytes. SWR_DMA_SLOW turns it
 * off */
static int map_image(Side* s) {
  static int is_off = -1;
  u32 block_depth = 1u << s->block_depth;
  u64 size = image_size(s, (s->layer / block_depth + 1) * block_depth);
  if (is_off < 0)
    is_off = getenv("SWR_DMA_SLOW") != NULL;
  if (is_off || !size || size > SURFACE_MAX)
    return 0;
  s->host = gmem_ptr(s->address, size);
  s->host_size = size;
  return s->host != NULL;
}

static void note_image_written(const Side* s) {
  u64 address = (u64)(s->host - g_mem);
  for (u64 offset = 0; g_ww_touch && offset < s->host_size; offset += WRITE_TRACK_BLOCK)
    g_ww_touch(address + offset);
  gpu_mem_written(s->address, s->host_size);
}

static u64 image_offset(const Side* s, u32 x, u32 y) {
  return bl_offset(s->x + x, s->y + y, s->layer, s->width, s->height, s->block_height, s->block_depth);
}

static void read_run(const Side* s, u32 x, u32 y, void* data, u32 size) {
  u64 offset = image_offset(s, x, y);
  if (s->host && offset + size <= s->host_size)
    memcpy(data, s->host + offset, size);
  else
    gmem_read(s->address + offset, data, size);
}

static void write_run(const Side* s, u32 x, u32 y, const void* data, u32 size) {
  u64 offset = image_offset(s, x, y);
  if (s->host && offset + size <= s->host_size)
    memcpy(s->host + offset, data, size);
  else
    gmem_write(s->address + offset, data, size);
}

/* ============================================================ lines */
/* how many bytes from x on are together in the image */
static u32 run_length(const Side* s, u32 x, u32 end) {
  u32 length = RUN - (s->x + x) % RUN;
  return length < end - x ? length : end - x;
}

static void read_line(const Side* s, u32 y, u8* line, u32 length) {
  if (s->is_pitch) {
    gmem_read(s->address + (u64)y * s->pitch, line, length);
    return;
  }
  for (u32 x = 0, n; x < length; x += n) {
    n = run_length(s, x, length);
    read_run(s, x, y, line + x, n);
  }
}

static void write_line(const Side* s, u32 y, const u8* line, u32 length) {
  if (s->is_pitch) {
    gmem_write(s->address + (u64)y * s->pitch, line, length);
    return;
  }
  for (u32 x = 0, n; x < length; x += n) {
    n = run_length(s, x, length);
    write_run(s, x, y, line + x, n);
  }
}

static void fill(const Copy* c, u32 value) {
  u8* line = malloc(c->line_length + sizeof value);
  for (u32 x = 0; x < c->line_length; x += sizeof value)
    memcpy(line + x, &value, sizeof value);
  for (u32 y = 0; y < c->line_count; y++)
    write_line(&c->dst, y, line, c->line_length);
  free(line);
}

static void copy_lines(const Copy* c) {
  u8* line = malloc(c->line_length);
  for (u32 y = 0; y < c->line_count; y++) {
    read_line(&c->src, y, line, c->line_length);
    write_line(&c->dst, y, line, c->line_length);
  }
  free(line);
}

/* run by run, because the images can be the same one */
static void copy_image(const Copy* c) {
  u8 data[RUN];
  for (u32 y = 0; y < c->line_count; y++)
    for (u32 x = 0, n; x < c->line_length; x += n) {
      n = run_length(&c->src, x, run_length(&c->dst, x, c->line_length) + x);
      read_run(&c->src, x, y, data, n);
      write_run(&c->dst, x, y, data, n);
    }
}

static void run_copy(Copy* c, u32 fill_value) {
  int is_image_to_image = !c->src.is_pitch && !c->dst.is_pitch;
  if (c->is_fill) {
    fill(c, fill_value);
    return;
  }
  if (!c->dst.is_pitch && map_image(&c->dst) && is_image_to_image && !map_image(&c->src))
    c->dst.host = NULL;
  if (is_image_to_image)
    copy_image(c);
  else
    copy_lines(c);
  if (c->dst.host)
    note_image_written(&c->dst);
}

/* ============================================================ LAUNCH_DMA */
/* the layers of a 3D image are slices, and in an array each one is an image */
static void set_layer(Side* s, u32 layer, u32 depth, u32 block_depth) {
  if (s->is_pitch)
    return;
  if (depth > 1) {
    s->layer = layer;
    s->block_depth = block_depth;
  } else {
    s->address += image_size(s, 1) * layer;
  }
}

/* with a remap the lengths are in pixels */
static u32 pixel_size(const u32* r, u32 launch) {
  u32 remap = r[MDMA_SET_REMAP_COMPONENTS];
  if (!FIELD(MDMA_LAUNCH_DMA_REMAP_ENABLE, launch))
    return 1;
  return (FIELD(MDMA_SET_REMAP_COMPONENTS_COMPONENT_SIZE, remap) + 1) *
         (FIELD(MDMA_SET_REMAP_COMPONENTS_NUM_SRC_COMPONENTS, remap) + 1);
}

static Side src_side(const u32* r, u32 launch, u32 pixel) {
  u32 block = r[MDMA_SET_SRC_BLOCK_SIZE], origin = r[MDMA_SET_SRC_ORIGIN];
  Side s = {
    .address = (u64)r[MDMA_OFFSET_IN_UPPER] << 32 | r[MDMA_OFFSET_IN_LOWER],
    .is_pitch = FIELD(MDMA_LAUNCH_DMA_SRC_MEMORY_LAYOUT, launch) == MDMA_LAUNCH_DMA_SRC_MEMORY_LAYOUT_PITCH,
    .pitch = r[MDMA_PITCH_IN],
    .x = FIELD(MDMA_SET_SRC_ORIGIN_X, origin) * pixel,
    .y = FIELD(MDMA_SET_SRC_ORIGIN_Y, origin),
    .width = r[MDMA_SET_SRC_WIDTH] * pixel,
    .height = r[MDMA_SET_SRC_HEIGHT],
    .block_height = FIELD(MDMA_SET_SRC_BLOCK_SIZE_HEIGHT, block),
  };
  set_layer(&s, r[MDMA_SET_SRC_LAYER], r[MDMA_SET_SRC_DEPTH], FIELD(MDMA_SET_SRC_BLOCK_SIZE_DEPTH, block));
  return s;
}

static Side dst_side(const u32* r, u32 launch, u32 pixel) {
  u32 block = r[MDMA_SET_DST_BLOCK_SIZE], origin = r[MDMA_SET_DST_ORIGIN];
  Side s = {
    .address = (u64)r[MDMA_OFFSET_OUT_UPPER] << 32 | r[MDMA_OFFSET_OUT_LOWER],
    .is_pitch = FIELD(MDMA_LAUNCH_DMA_DST_MEMORY_LAYOUT, launch) == MDMA_LAUNCH_DMA_DST_MEMORY_LAYOUT_PITCH,
    .pitch = r[MDMA_PITCH_OUT],
    .x = FIELD(MDMA_SET_DST_ORIGIN_X, origin) * pixel,
    .y = FIELD(MDMA_SET_DST_ORIGIN_Y, origin),
    .width = r[MDMA_SET_DST_WIDTH] * pixel,
    .height = r[MDMA_SET_DST_HEIGHT],
    .block_height = FIELD(MDMA_SET_DST_BLOCK_SIZE_HEIGHT, block),
  };
  set_layer(&s, r[MDMA_SET_DST_LAYER], r[MDMA_SET_DST_DEPTH], FIELD(MDMA_SET_DST_BLOCK_SIZE_DEPTH, block));
  return s;
}

static Copy copy_from_registers(const u32* r, u32 launch) {
  u32 pixel = pixel_size(r, launch);
  Copy c = {
    .src = src_side(r, launch, pixel),
    .dst = dst_side(r, launch, pixel),
    .line_length = r[MDMA_LINE_LENGTH_IN] * pixel,
    .line_count = FIELD(MDMA_LAUNCH_DMA_MULTI_LINE_ENABLE, launch) ? r[MDMA_LINE_COUNT] : 1,
  };
  c.is_fill = FIELD(MDMA_LAUNCH_DMA_REMAP_ENABLE, launch) && c.dst.is_pitch &&
              FIELD(MDMA_SET_REMAP_COMPONENTS_DST_X, r[MDMA_SET_REMAP_COMPONENTS]) ==
                  MDMA_SET_REMAP_COMPONENTS_DST_X_CONST_A;
  return c;
}

static void log_copy(const Copy* c, const u32* r, u32 launch) {
  const char *from = c->src.is_pitch ? "lin" : "bl", *to = c->dst.is_pitch ? "lin" : "bl";
  int has_remap = FIELD(MDMA_LAUNCH_DMA_REMAP_ENABLE, launch);
  LOG_FIRST(6,
            "dma: %s->%s src=%llx dst=%llx pitch %u/%u len=%u lines=%u multi=%d remap=%d(%x) dst[bh=%u w=%u "
            "h=%u d=%u "
            "l=%u o=%x] src[bh=%u w=%u h=%u o=%x] launch=%x\n",
            from, to, (unsigned long long)c->src.address, (unsigned long long)c->dst.address, c->src.pitch,
            c->dst.pitch, c->line_length, c->line_count, FIELD(MDMA_LAUNCH_DMA_MULTI_LINE_ENABLE, launch),
            has_remap, r[MDMA_SET_REMAP_COMPONENTS], c->dst.block_height, r[MDMA_SET_DST_WIDTH],
            c->dst.height, r[MDMA_SET_DST_DEPTH], r[MDMA_SET_DST_LAYER], r[MDMA_SET_DST_ORIGIN],
            c->src.block_height, r[MDMA_SET_SRC_WIDTH], c->src.height, r[MDMA_SET_SRC_ORIGIN], launch);
  if (g_gl) {
    char line[256];
    snprintf(line, sizeof line, "DMA %s %llx -> %s %llx len=%u lines=%u remap=%d\n", from,
             (unsigned long long)c->src.address, to, (unsigned long long)c->dst.address, c->line_length,
             c->line_count, has_remap);
    gpu_gl_trace(line);
  }
}

/* of the four words, the second one stays as it was */
static void release_semaphore(const u32* r, u32 type) {
  u64 address = (u64)r[MDMA_SET_SEMAPHORE_A] << 32 | r[MDMA_SET_SEMAPHORE_B];
  if (type != MDMA_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD_SEMAPHORE &&
      type != MDMA_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_FOUR_WORD_SEMAPHORE)
    return;
  semaphore_release(address, r[MDMA_SET_SEMAPHORE_PAYLOAD], 1);
  if (type == MDMA_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD_SEMAPHORE)
    return;
  u64 ticks = gpu_ticks();
  if (!gpu_gl_hold_write(address + 8, &ticks, sizeof ticks))
    gmem_w64(address + 8, ticks);
}

static void launch_dma(const u32* r, u32 launch) {
  Copy copy = copy_from_registers(r, launch);
  u64 dst = copy.dst.address;
  g_dma_copies++;
  log_copy(&copy, r, launch);
  if (g_gl) {
    gpu_gl_rt_flush(copy.src.address);
    gpu_gl_rt_flush(dst);
  }
  run_copy(&copy, r[MDMA_SET_REMAP_CONST_A]);
  if (g_gl)
    gpu_gl_rt_reload(dst);
  release_semaphore(r, FIELD(MDMA_LAUNCH_DMA_SEMAPHORE_TYPE, launch));
}

void dma_method(GpuChannel* ch, u32 method, u32 value) {
  method %= ARRAY_LEN(ch->rdma);
  ch->rdma[method] = value;
  if (method == MDMA_LAUNCH_DMA)
    launch_dma(ch->rdma, value);
}
