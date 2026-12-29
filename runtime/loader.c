/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* puts the game's NSO and NRO files in guest memory. they have to be the ones that were recompiled, so the
   build id gets checked */
#include "executables.h"
#include "guest_mem.h"
#include "rt.h"

u64 g_code_lo, g_code_hi;

/* ============================================================ files */
static u8* read_file(const char* path, u64* size) {
  FILE* f = fopen(path, "rb");
  if (!f)
    return NULL;
  *size = plat_file_size(path);
  u8* data = malloc(*size ? *size : 1);
  if (data && fread(data, 1, *size, f) != *size) {
    free(data);
    data = NULL;
  }
  fclose(f);
  return data;
}

/* in exefs/ or straight in the data folder. path gets the last place it looked at */
static u8* read_module(const SwrModInfo* module, char* path, int path_size, u64* size) {
  static const char* const folders[] = { "exefs/", "" };
  u8* data = NULL;
  for (int i = 0; i < ARRAY_LEN(folders) && !data; i++) {
    snprintf(path, path_size, "%s%s%s", g_datadir, folders[i], module->name);
    data = read_file(path, size);
    if (!data && module->is_nro) {
      snprintf(path, path_size, "%s%s%s.nro", g_datadir, folders[i], module->name);
      data = read_file(path, size);
    }
  }
  return data;
}

/* ============================================================ lz4,
 * https://github.com/lz4/lz4/blob/dev/doc/lz4_Block_format.md */
#define LZ4_LONG_LENGTH 15
#define LZ4_MIN_MATCH 4

/* a length of 15 goes on in the next bytes, up to the first one that isn't 255 */
static u32 lz4_length(const u8* src, u32* at, u32 length) {
  u8 more = 255;
  if (length != LZ4_LONG_LENGTH)
    return length;
  while (more == 255) {
    more = src[(*at)++];
    length += more;
  }
  return length;
}

static int lz4_decompress(const u8* src, u32 src_size, u8* dst, u32 dst_size) {
  u32 in = 0, out = 0;
  while (in < src_size) {
    u8 token = src[in++];
    u32 literals = lz4_length(src, &in, token >> 4);
    if (out + literals > dst_size || in + literals > src_size)
      return -1;
    memcpy(dst + out, src + in, literals);
    in += literals;
    out += literals;
    if (in >= src_size) /* the last sequence has only literals */
      break;
    u32 offset = src[in] | src[in + 1] << 8;
    in += 2;
    u32 match = lz4_length(src, &in, token & 15) + LZ4_MIN_MATCH;
    if (offset > out || out + match > dst_size)
      return -1;
    for (u32 end = out + match; out < end; out++) /* it can overlap itself, so no memcpy */
      dst[out] = dst[out - offset];
  }
  return (int)out;
}

/* ============================================================ modules */
enum {
  LOADED,
  LOAD_FAILED = -1,
  OTHER_BUILD = -2
};

static int check_build(const SwrModInfo* module, const u8* build_id) {
  if (!memcmp(build_id, module->build_id, sizeof module->build_id))
    return LOADED;
  WARN("WARNING: module %s is not the one that was recompiled (different build id).\n", module->name);
  return OTHER_BUILD;
}

static int copy_nso(const SwrModInfo* module, const u8* file) {
  const NsoHeader* header = (const NsoHeader*)file;
  int result = check_build(module, header->module_id);
  for (int i = 0; i < SEGMENT_COUNT && result == LOADED; i++) {
    const u8* src = file + header->segments[i].file_offset;
    u8* dst = GP(module->base) + header->segments[i].dst_offset;
    u32 size = header->segments[i].size;
    if (!(header->flags & NSO_FLAG_COMPRESSED(i))) {
      memcpy(dst, src, size);
    } else if (lz4_decompress(src, header->compressed_sizes[i], dst, size) != (int)size) {
      WARN("LZ4 failed in %s\n", module->name);
      result = LOAD_FAILED;
    }
  }
  return result;
}

static int copy_nro(const SwrModInfo* module, const u8* file, u64 file_size) {
  const NroHeader* header = (const NroHeader*)file;
  u64 size = header->size < file_size ? header->size : file_size;
  int result = check_build(module, header->build_id);
  if (result == LOADED)
    memcpy(GP(module->base), file, size < module->size ? size : module->size);
  return result;
}

static int copy_module(const SwrModInfo* module, const u8* file, u64 size, const char* path) {
  if (!memcmp(file, NSO_MAGIC, 4))
    return copy_nso(module, file);
  if (size > offsetof(NroHeader, rest) && !memcmp(((const NroHeader*)file)->magic, NRO_MAGIC, 4))
    return copy_nro(module, file, size);
  WARN("%s: unknown format\n", path);
  return LOAD_FAILED;
}

static void protect_segments(const SwrModInfo* module) {
  mem_set_state(module->base + module->text_off, module->text_size, MS_CODE, PERM_RX);
  mem_set_state(module->base + module->ro_off, module->ro_size, MS_CODE, PERM_R);
  mem_set_state(module->base + module->data_off, module->size - module->data_off, MS_CODEDATA, PERM_RW);
}

static int load_module(const SwrModInfo* module) {
  char path[1200];
  u64 size = 0;
  u8* file = read_module(module, path, sizeof path, &size);
  if (!file) {
    WARN("Cannot find module %s in %sexefs/\n", module->name, g_datadir);
    return LOAD_FAILED;
  }
  int result = LOAD_FAILED;
  if (mem_map(module->base, module->size, MS_CODE, PERM_RW))
    WARN("could not map %s at %llx\n", module->name, (unsigned long long)module->base);
  else
    result = copy_module(module, file, size, path);
  free(file);
  if (result != LOADED)
    return result;
  protect_segments(module);
  LOG("module %-8s at %010llx (%.1f MB)\n", module->name, (unsigned long long)module->base,
      (double)module->size / (1 << 20));
  return LOADED;
}

int loader_load(void) {
  for (u32 i = 0; i < g_mod->nmods; i++)
    if (g_mod->mods[i].is_nro != MODULE_NRO_IN_ROMFS && load_module(&g_mod->mods[i]))
      return -1;
  return 0;
}
