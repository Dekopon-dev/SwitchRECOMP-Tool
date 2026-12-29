/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the compute engine. SEND_PCAS launches a program with a descriptor in memory, the QMD */
#include "gpu.h"
#include "gpu_gl.h"

enum {
  QMD_WORDS = 64
};

volatile u64 g_compute_launches;

/* ============================================================ files for the diagnostics, captures/compute */
#define SAVED_MAX 32
#define PROGRAM_SIZE 0x10000
#define CONSTANT_BUFFER_MAX 0x10000
#define CONSTANT_BUFFERS 8

static void save_file(int program, const char* name, const void* data, size_t size) {
  char path[160];
  snprintf(path, sizeof path, "captures/compute/c%02d_%s.bin", program, name);
  FILE* f = fopen(path, "wb");
  if (!f)
    return;
  fwrite(data, 1, size, f);
  fclose(f);
}

static void save_memory(int program, const char* name, u64 gva, u32 size) {
  u8* data = malloc(size);
  gmem_read(gva, data, size);
  save_file(program, name, data, size);
  free(data);
}

static void save_constant_buffer(int program, const u32* qmd, int i) {
  char name[8];
  u64 gva = (u64)QMD_FIELD(QMD_CONSTANT_BUFFER_ADDR_UPPER(i), qmd) << 32 |
            QMD_FIELD(QMD_CONSTANT_BUFFER_ADDR_LOWER(i), qmd);
  u32 size = QMD_FIELD(QMD_CONSTANT_BUFFER_SIZE(i), qmd);
  if (!size || size > CONSTANT_BUFFER_MAX)
    size = CONSTANT_BUFFER_MAX;
  snprintf(name, sizeof name, "cb%d", i);
  save_memory(program, name, gva, size);
}

/* each program once, up to 32 of them */
static void save_program(const u32* qmd, u64 code) {
  static u64 saved[SAVED_MAX];
  static int count;
  u32 buffers = 0;
  for (int i = 0; i < count; i++)
    if (saved[i] == code)
      return;
  if (count == SAVED_MAX)
    return;
  saved[count++] = code;
  plat_mkdir("captures");
  plat_mkdir("captures/compute");
  save_file(count, "qmd", qmd, QMD_WORDS * sizeof *qmd);
  save_memory(count, "cs", code, PROGRAM_SIZE);
  for (int i = 0; i < CONSTANT_BUFFERS; i++)
    if (QMD_FIELD(QMD_CONSTANT_BUFFER_VALID(i), qmd)) {
      save_constant_buffer(count, qmd, i);
      buffers |= 1u << i;
    }
  LOG("compute %d: grid %ux%ux%u, block %ux%ux%u, shared %u bytes, cbufs %02x (saved in captures/compute)\n",
      count, QMD_FIELD(QMD_CTA_RASTER_WIDTH, qmd), QMD_FIELD(QMD_CTA_RASTER_HEIGHT, qmd),
      QMD_FIELD(QMD_CTA_RASTER_DEPTH, qmd), QMD_FIELD(QMD_CTA_THREAD_DIMENSION0, qmd),
      QMD_FIELD(QMD_CTA_THREAD_DIMENSION1, qmd), QMD_FIELD(QMD_CTA_THREAD_DIMENSION2, qmd),
      QMD_FIELD(QMD_SHARED_MEMORY_SIZE, qmd), buffers);
}

/* ============================================================ methods */
static void launch(GpuChannel* ch) {
  const u32* r = ch->rcomp;
  u64 region = (u64)r[MCP_SET_PROGRAM_REGION_A] << 32 | r[MCP_SET_PROGRAM_REGION_B];
  u32 qmd[QMD_WORDS];
  g_compute_launches++;
  if (g_gl)
    gpu_gl_note_compute();
  gmem_read((u64)r[MCP_SEND_PCAS_A] << 8, qmd, sizeof qmd); /* QMD_ADDRESS_SHIFTED8 */
  if (g_gl)
    gpu_gl_dispatch(ch, qmd, region);
  if (g_opt_diag)
    save_program(qmd, region + QMD_FIELD(QMD_PROGRAM_OFFSET, qmd));
}

void compute_method(GpuChannel* ch, u32 method, u32 value, int is_last) {
  (void)is_last;
  method %= ARRAY_LEN(ch->rcomp);
  ch->rcomp[method] = value;
  switch (method) {
    case MCP_LAUNCH_DMA:
      inline_upload_start(ch, ch->rcomp);
      break;
    case MCP_LOAD_INLINE_DATA:
      inline_upload_data(ch, value);
      break;
    case MCP_SEND_SIGNALING_PCAS_B:
      launch(ch);
      break;
    case MCP_SET_REPORT_SEMAPHORE_D:
      report_semaphore(ch->rcomp, value);
      break;
  }
}
