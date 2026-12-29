/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* vic, the video compositor. games only use it to copy the picture from nvdec to a surface that the gpu can
   draw, as NV12 or RGB. the names are from NVIDIA's clb0b6.h and vic_drv.h */
#include "video.h"

enum { /* byte offsets, without the NVB0B6_VIDEO_COMPOSITOR_ in front */
  VIC_SET_SURFACE0_LUMA_OFFSET = 0x400,
  VIC_SET_CONFIG_STRUCT_OFFSET = 0x708,
  VIC_SET_OUTPUT_SURFACE_LUMA_OFFSET = 0x720,
  VIC_SET_OUTPUT_SURFACE_CHROMA_U_OFFSET = 0x724,
};

enum { /* PIXELFORMAT */
  T_A8B8G8R8 = 31,
  T_A8R8G8B8 = 32,
  T_Y8___V8U8_N420 = 68,
};

typedef struct { /* the start of VicConfigStruct */
  u32 pipe_config[4], output_config[4];
  struct {
    u32 OutPixelFormat : 7, OutChromaLocHoriz : 2, OutChromaLocVert : 2;
    u32 OutBlkKind : 4; /* 0 for pitch linear */
    u32 OutBlkHeight : 4; /* log2 of the gobs */
    u32 reserved0 : 13;
    u32 OutSurfaceWidth : 14, OutSurfaceHeight : 14, reserved1 : 4; /* both minus 1 */
  } surface;
} VicConfig;
_Static_assert(sizeof(VicConfig) == 0x28, "VicConfig");

typedef struct {
  u32 format, width, height;
  int is_block_linear;
  u32 block_height; /* log2 of the gobs */
} Output;

#define GOB_WIDTH 16 /* of the runs of bytes that stay together in a gob */
#define GOB_HEIGHT 8

static Output read_output(const Methods* m, const Picture* picture) {
  const VicConfig* config =
      (const VicConfig*)iova_pointer(method_address(m, VIC_SET_CONFIG_STRUCT_OFFSET), sizeof *config);
  Output out = { T_Y8___V8U8_N420, picture->width, picture->height, 0, 0 };
  u64 raw = 0;
  if (config) {
    out = (Output){ config->surface.OutPixelFormat, config->surface.OutSurfaceWidth + 1,
                    config->surface.OutSurfaceHeight + 1, config->surface.OutBlkKind != 0,
                    config->surface.OutBlkHeight };
    memcpy(&raw, &config->surface, sizeof raw);
  }
  const char* forced = getenv("SWR_VIC_FMT");
  if (forced)
    out.format = (u32)strtoul(forced, 0, 0);
  LOG_FIRST(3, "video: VIC config %016llx: format %x, %s (block height %u), surface %ux%u, picture %ux%u\n",
            (unsigned long long)raw, out.format, out.is_block_linear ? "block linear" : "pitch linear",
            1u << out.block_height, out.width, out.height, picture->width, picture->height);
  return out;
}

/* ============================================================ planes of the output */
typedef struct {
  u8* data;
  u64 size;
  u32 pitch, height;
  int is_block_linear;
  u32 block_height;
} Plane;

static u64 plane_size(const Output* out, u32 pitch, u32 height) {
  u32 rows = out->is_block_linear ? GOB_HEIGHT << out->block_height : 1;
  return (u64)pitch * ((height + rows - 1) / rows * rows);
}

static Plane map_plane(const Output* out, u64 address, u32 pitch, u32 height) {
  u64 size = plane_size(out, pitch, height);
  return (Plane){ iova_pointer(address, size), size, pitch, height, out->is_block_linear, out->block_height };
}

static void write_bytes(const Plane* p, u64 offset, const u8* data, u32 size) {
  if (offset + size <= p->size)
    memcpy(p->data + offset, data, size);
}

static void write_row(const Plane* p, u32 y, const u8* row, u32 size) {
  if (!p->is_block_linear) {
    write_bytes(p, (u64)y * p->pitch, row, size);
    return;
  }
  for (u32 x = 0; x < size; x += GOB_WIDTH) {
    u32 count = size - x < GOB_WIDTH ? size - x : GOB_WIDTH;
    write_bytes(p, bl_offset(x, y, 0, p->pitch, p->height, p->block_height, 0), row + x, count);
  }
}

/* ============================================================ rgb */
static u8 clamp_byte(int v) {
  return v < 0 ? 0 : v > 255 ? 255 : (u8)v;
}

/* BT.601 with limited range, in 1/256 */
static void convert_row(const Picture* picture, u32 y, u32 width, int bgr, u8* out) {
  const u8* luma = picture->luma + (size_t)y * picture->width;
  const u8* chroma = picture->chroma + (size_t)(y / 2) * picture->width;
  int red = bgr ? 2 : 0, blue = 2 - red;
  for (u32 x = 0; x < width; x++, out += 4) {
    int l = (luma[x] - 16) * 298, u = chroma[x & ~1u] - 128, v = chroma[x | 1] - 128;
    out[red] = clamp_byte((l + 409 * v + 128) >> 8);
    out[1] = clamp_byte((l - 100 * u - 208 * v + 128) >> 8);
    out[blue] = clamp_byte((l + 516 * u + 128) >> 8);
    out[3] = 255;
  }
}

static void write_rgb(const Output* out, const Picture* picture, u64 address, u32 width, u32 height) {
  static u8* row;
  static u32 row_size;
  Plane plane = map_plane(out, address, out->width * 4, out->height);
  if (!plane.data) { /* a buffer that ends at the last row of the picture */
    plane.size = (u64)plane.pitch * height;
    plane.data = iova_pointer(address, plane.size);
  }
  if (!plane.data) {
    LOG_FIRST(4, "video: VIC output at iova %llx not mapped\n", (unsigned long long)address);
    return;
  }
  if (row_size < plane.pitch) {
    row = realloc(row, plane.pitch);
    row_size = plane.pitch;
  }
  for (u32 y = 0; y < height; y++) {
    convert_row(picture, y, width, out->format == T_A8R8G8B8, row);
    write_row(&plane, y, row, width * 4);
  }
  LOG_FIRST(2, "video: VIC wrote a %ux%u RGBA picture at iova %llx\n", width, height,
            (unsigned long long)address);
}

/* ============================================================ nv12 */
#define PITCH_ALIGN 256

static void write_nv12(const Output* out, const Picture* picture, u64 luma_address, u64 chroma_address,
                       u32 width, u32 height) {
  u32 pitch = out->is_block_linear ? out->width : (out->width + PITCH_ALIGN - 1) & ~(PITCH_ALIGN - 1u);
  Plane luma = map_plane(out, luma_address, pitch, out->height);
  Plane chroma = { 0 };
  if (chroma_address)
    chroma = map_plane(out, chroma_address, pitch, (out->height + 1) / 2);
  if (!luma.data) {
    LOG_FIRST(4, "video: VIC output luma at iova %llx not mapped\n", (unsigned long long)luma_address);
    return;
  }
  for (u32 y = 0; y < height; y++)
    write_row(&luma, y, picture->luma + (size_t)y * picture->width, width);
  for (u32 y = 0; y < height / 2 && chroma.data; y++)
    write_row(&chroma, y, picture->chroma + (size_t)y * picture->width, width);
  LOG_FIRST(2, "video: VIC wrote a %ux%u NV12 picture (luma iova %llx, chroma %llx, pitch %u)\n", width,
            height, (unsigned long long)luma_address, (unsigned long long)chroma_address, pitch);
}

void vic_execute(const Methods* m) {
  static u32 jobs;
  if (!g_pictures_decoded)
    return;
  const Picture* picture = surface_find(method_address(m, VIC_SET_SURFACE0_LUMA_OFFSET));
  if (!picture)
    picture = &g_picture;
  if (++jobs % 120 == 0)
    LOG("video: %u VIC jobs so far\n", jobs);
  Output out = read_output(m, picture);
  u64 luma = method_address(m, VIC_SET_OUTPUT_SURFACE_LUMA_OFFSET);
  u32 width = picture->width < out.width ? picture->width : out.width;
  u32 height = picture->height < out.height ? picture->height : out.height;
  if (out.format == T_A8B8G8R8 || out.format == T_A8R8G8B8)
    write_rgb(&out, picture, luma, width, height);
  else
    write_nv12(&out, picture, luma, method_address(m, VIC_SET_OUTPUT_SURFACE_CHROMA_U_OFFSET), width, height);
}
