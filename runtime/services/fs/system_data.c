/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* system archives, the data a console's firmware shares with games. they aren't on a pc: the word filter's
   ones get a small copy with no real words in it and the rest are an empty RomFS. nn::ngc::ProfanityFilter
   aborts without version.dat (mario strikers: battle league at boot) */
#include "fs.h"
#include "romfs_image.h"

/* ============================================================ the contents */
#define DATA_ID_NG_WORD 0x0100000000000806
#define DATA_ID_NG_WORD2 0x0100000000000823
#define LANGUAGE_FILES 16

typedef struct {
  const void* data;
  u32 size;
} Content;

/* a pattern that no name matches, in the UTF-16BE of the real lists */
static const u8 g_word_list[] = {
  0xFE, 0xFF, 0,   '^', 0,   'v', 0,   'e', 0,   'r', 0,   'y', 0,   'b', 0,
  'a',  0,    'd', 0,   'w', 0,   'o', 0,   'r', 0,   'd', 0,   '$', 0,   '\n'
};
/* a gzip of 256 zeros, a search automaton without words */
static const u8 g_automaton[] = { 0x1F, 0x8B, 0x08, 0x08, 0x00, 0x00, 0x00, 0x00, 0x02, 0xFF,
                                  0x61, 0x63, 0x72, 0x61, 0x77, 0x00, 0x63, 0x60, 0x18, 0xD9,
                                  0x00, 0x00, 0x58, 0x85, 0x96, 0x0D, 0x00, 0x01, 0x00, 0x00 };
static const u8 g_ng_word_version[] = { 0, 0, 0, 0x20 }; /* big endian */
static const u8 g_ng_word2_version[] = { 0, 0, 0, 0x1A };

#define MAX_FILES 64

typedef struct {
  RomfsTree* tree;
  Content contents[MAX_FILES];
} Archive;

static void add(Archive* a, const char* name, const void* data, u32 size) {
  int index = romfs_add_file(a->tree, name, ROMFS_ROOT, size);
  a->contents[index] = (Content){ data, size };
}

static void add_ng_word(Archive* a) {
  char name[24];
  for (int i = 0; i < LANGUAGE_FILES; i++) {
    snprintf(name, sizeof name, "%d.txt", i);
    add(a, name, g_word_list, sizeof g_word_list);
  }
  add(a, "common.txt", g_word_list, sizeof g_word_list);
  add(a, "version.dat", g_ng_word_version, sizeof g_ng_word_version);
}

/* ac_<language>_<kind>_nx, the common ones, and the ones with no language in the name */
static void add_ng_word2(Archive* a) {
  static const char* const kinds[] = { "b1", "b2", "not_b" };
  char name[32], language[12];
  for (int i = 0; i < LANGUAGE_FILES + 2; i++) {
    if (i < LANGUAGE_FILES)
      snprintf(language, sizeof language, "%d_", i);
    else
      strcpy(language, i == LANGUAGE_FILES ? "common_" : "");
    for (int k = 0; k < ARRAY_LEN(kinds); k++) {
      snprintf(name, sizeof name, "ac_%s%s_nx", language, kinds[k]);
      add(a, name, g_automaton, sizeof g_automaton);
    }
  }
  add(a, "version.dat", g_ng_word2_version, sizeof g_ng_word2_version);
}

/* ============================================================ the image */
#define EMPTY_IMAGE_SIZE 0x200
#define FILE_ALIGN 16

static u8* build_image(Archive* a, u64* size) {
  u32 files = (u32)romfs_file_count(a->tree);
  RomfsLayout layout = { 1, files ? files : 1, files ? FILE_ALIGN : EMPTY_IMAGE_SIZE };
  /* the size of the data is known before its place: every file is aligned */
  u64 data_size = 0, data_offset;
  for (u32 i = 0; i < files; i++)
    data_size += (a->contents[i].size + FILE_ALIGN - 1) & ~(FILE_ALIGN - 1);
  u8* image = romfs_write_tables(a->tree, &layout, data_size, &data_offset);
  if (!image)
    return NULL;
  for (u32 i = 0; i < files; i++)
    memcpy(image + data_offset + romfs_file_offset(a->tree, (int)i), a->contents[i].data,
           a->contents[i].size);
  *size = data_offset + data_size;
  return image;
}

/* ============================================================ IStorage */
typedef struct {
  u8* image;
  u64 size;
} MemoryStorage;

/* past the end everything is 0 */
static void read_storage(const MemoryStorage* s, IpcCtx* c) {
  u64 offset = in64(c, 0), size = in64(c, 8), room;
  u8* out = output_buffer(c, 0, &room);
  if (!out)
    return;
  if (size > room)
    size = room;
  u64 left = offset < s->size ? s->size - offset : 0, n = size < left ? size : left;
  if (n)
    memcpy(out, s->image + offset, n);
  memset(out + n, 0, size - n);
}

static int memory_storage(SvcObj* o, IpcCtx* c) {
  const MemoryStorage* s = o->data;
  switch (c->cmd) {
    case fssrv_IStorage_Read:
      read_storage(s, c);
      return 0;
    case fssrv_IStorage_GetSize:
      out64(c, s->size);
      return 0;
    case fssrv_IStorage_OperateRange:
      out_range_info(c);
      return 0;
  }
  return FS_RESULT_UNSUPPORTED_OPERATION;
}

static void memory_storage_destroy(SvcObj* o) {
  free(((MemoryStorage*)o->data)->image);
}

SvcObj* system_data_storage_new(u64 data_id) {
  Archive archive = { .tree = romfs_tree_new() };
  if (data_id == DATA_ID_NG_WORD)
    add_ng_word(&archive);
  else if (data_id == DATA_ID_NG_WORD2)
    add_ng_word2(&archive);
  LOG("fs: system data %016llx (%s)\n", (unsigned long long)data_id,
      romfs_file_count(archive.tree) ? "synthetic copy" : "not available on PC: provided empty");

  SvcObj* o = svcobj_new("IStorage(system)", memory_storage, sizeof(MemoryStorage));
  MemoryStorage* s = o->data;
  o->destroy = memory_storage_destroy;
  s->image = build_image(&archive, &s->size);
  romfs_tree_free(archive.tree);
  return o;
}
