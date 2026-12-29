/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the game's RomFS, from GAME_data/romfs.bin or from a folder of files. for a folder the runtime writes the
   tables in memory and reads each file when the game gets to its part of the image */
#include "fs.h"
#include "romfs_image.h"

#define DATA_ALIGN 0x200
#define MAX_PATH_LENGTH 2048
#define OPEN_FILES 48

typedef struct {
  char* path;
  u64 offset, size;
  int logged;
} HostFile;

static FILE* g_image; /* romfs.bin */
static u64 g_size;
static u8* g_tables;
static u64 g_tables_size;
static HostFile* g_files; /* by offset, without the empty ones */
static int g_nfiles;
static size_t g_root_length;
static PMutex g_lock; /* the image's position and the open files */

/* ============================================================ the folder */
typedef struct {
  char* name;
  int is_dir;
  u64 size;
} Entry;

typedef struct {
  RomfsTree* tree;
  char** paths; /* of each file in the tree */
  int capacity;
} FolderScan;

/* folders first and then by name, so the image is always the same */
static int by_name(const void* x, const void* y) {
  const Entry *a = x, *b = y;
  return a->is_dir != b->is_dir ? b->is_dir - a->is_dir : strcmp(a->name, b->name);
}

static Entry* list_folder(const char* path, int* count) {
  PDir d;
  Entry* list = NULL;
  int n = 0, capacity = 0;
  *count = 0;
  if (plat_dir_open(&d, path))
    return NULL;
  while (plat_dir_next(&d)) {
    if (n == capacity) {
      capacity = capacity ? capacity * 2 : 64;
      list = realloc(list, capacity * sizeof *list);
    }
    list[n++] = (Entry){ strdup(d.name), d.is_dir, d.size };
  }
  plat_dir_close(&d);
  if (n)
    qsort(list, n, sizeof *list, by_name);
  *count = n;
  return list;
}

static void add_host_file(FolderScan* scan, const Entry* e, int dir, const char* path) {
  int index = romfs_add_file(scan->tree, e->name, dir, e->size);
  if (index >= scan->capacity) {
    scan->capacity = scan->capacity ? scan->capacity * 2 : 1024;
    scan->paths = realloc(scan->paths, scan->capacity * sizeof *scan->paths);
  }
  scan->paths[index] = strdup(path);
}

static void scan_folder(FolderScan* scan, const char* folder, int dir) {
  int count;
  Entry* list = list_folder(folder, &count);
  for (int i = 0; i < count; i++) {
    char path[MAX_PATH_LENGTH];
    snprintf(path, sizeof path, "%s/%s", folder, list[i].name);
    if (list[i].is_dir)
      scan_folder(scan, path, romfs_add_dir(scan->tree, list[i].name, dir));
    else
      add_host_file(scan, &list[i], dir, path);
    free(list[i].name);
  }
  free(list);
}

/* an empty file has the offset of the one after it. nothing reads it, and in the list it would hide the other
 */
static void list_files(const FolderScan* scan) {
  int count = romfs_file_count(scan->tree);
  g_files = calloc(count ? count : 1, sizeof *g_files);
  for (int i = 0; i < count; i++) {
    u64 size = romfs_file_size(scan->tree, i);
    if (size)
      g_files[g_nfiles++] =
          (HostFile){ scan->paths[i], g_tables_size + romfs_file_offset(scan->tree, i), size, 0 };
    else
      free(scan->paths[i]);
  }
}

static void open_folder(const char* folder) {
  FolderScan scan = { .tree = romfs_tree_new() };
  scan_folder(&scan, folder, ROMFS_ROOT);
  RomfsLayout layout = { romfs_bucket_count((u32)romfs_dir_count(scan.tree)),
                         romfs_bucket_count((u32)romfs_file_count(scan.tree)), DATA_ALIGN };
  g_tables = romfs_write_tables(scan.tree, &layout, 0, &g_tables_size);
  g_size = g_tables_size + romfs_data_size(scan.tree);
  g_root_length = strlen(folder);
  list_files(&scan);
  LOG("RomFS: %d folders, %d files, %.1f MB\n", romfs_dir_count(scan.tree), romfs_file_count(scan.tree),
      (double)g_size / 1048576.0);
  free(scan.paths);
  romfs_tree_free(scan.tree);
}

/* an .nro has its files inside, the other games can't do without them */
static void report_missing(const char* folder) {
  char nro[1200], text[1600];
  LOG("RomFS: none (folder %s)\n", folder);
  snprintf(nro, sizeof nro, "%sexefs/main.nro", g_datadir);
  if (plat_file_size(nro))
    return;
  snprintf(text, sizeof text,
           "The game's romfs is missing (the data: models, textures, sound).\n\n"
           "Extract it with hactool (--romfsdir=romfs) and copy the folder to:\n%s\n\nThe game will close "
           "when it tries to read its data.",
           folder);
  plat_error_box(text);
  LOG("%s\n", text);
}

void romfs_init(void) {
  char path[1200];
  pm_init(&g_lock);
  snprintf(path, sizeof path, "%sromfs.bin", g_datadir);
  g_image = fopen(path, "rb");
  if (g_image) {
    g_size = plat_file_size(path);
    LOG("RomFS: image %s (%.1f MB)\n", path, (double)g_size / 1048576.0);
    return;
  }
  snprintf(path, sizeof path, "%sromfs", g_datadir);
  if (plat_is_dir(path))
    open_folder(path);
  else
    report_missing(path);
}

u64 romfs_size(void) {
  return g_size;
}

/* ============================================================ reading */
/* games go back and forth between a few files, so the last ones stay open */
static FILE* open_cached(const char* path) {
  static struct {
    const char* path; /* one of g_files, compared by address */
    FILE* file;
    u64 last_use;
  } cache[OPEN_FILES];
  static u64 uses;
  int oldest = 0;
  for (int i = 0; i < OPEN_FILES; i++) {
    if (cache[i].path == path) {
      cache[i].last_use = ++uses;
      return cache[i].file;
    }
    if (cache[i].last_use < cache[oldest].last_use)
      oldest = i;
  }
  if (cache[oldest].file)
    fclose(cache[oldest].file);
  cache[oldest].file = fopen(path, "rb");
  cache[oldest].path = path;
  cache[oldest].last_use = ++uses;
  return cache[oldest].file;
}

/* the last file that starts at or before offset, -1 when there's none */
static int file_before(u64 offset) {
  int low = 0, high = g_nfiles - 1, found = -1;
  while (low <= high) {
    int middle = (low + high) / 2;
    if (g_files[middle].offset <= offset) {
      found = middle;
      low = middle + 1;
    } else
      high = middle - 1;
  }
  return found;
}

static void read_host_file(HostFile* f, u64 offset, u8* out, u64 size) {
#ifdef SWR_HAVE_VP9
  vp9_note_file(f->path);
#endif
  if (!f->logged) {
    f->logged = 1;
    LOG("romfs: %s (%.1f KB)\n", f->path + g_root_length, (double)f->size / 1024.0);
  }
  FILE* file = open_cached(f->path);
  if (!file || plat_pread(file, out, size, offset) < (int)size)
    memset(out, 0, size);
}

/* reads from one file, or clears the padding up to the next one. returns how much it did */
static u64 read_some(u64 offset, u8* out, u64 size) {
  int i = file_before(offset);
  u64 end; /* of the file or of the padding */
  if (i < 0) {
    memset(out, 0, size);
    return size;
  }
  HostFile* f = &g_files[i];
  if (offset < f->offset + f->size) {
    end = f->offset + f->size;
    size = end - offset < size ? end - offset : size;
    read_host_file(f, offset - f->offset, out, size);
    return size;
  }
  end = i + 1 < g_nfiles ? g_files[i + 1].offset : g_size;
  if (end > offset && end - offset < size)
    size = end - offset;
  memset(out, 0, size);
  return size;
}

int romfs_read(u64 offset, void* out, u64 size) {
  u8* p = out;
  if (g_image) {
    pm_lock(&g_lock);
    int r = plat_pread(g_image, p, size, offset);
    pm_unlock(&g_lock);
    return r < 0 ? -1 : 0;
  }
  if (offset < g_tables_size) {
    u64 n = g_tables_size - offset < size ? g_tables_size - offset : size;
    memcpy(p, g_tables + offset, n);
    p += n;
    offset += n;
    size -= n;
  }
  pm_lock(&g_lock);
  while (size) {
    u64 n = read_some(offset, p, size);
    p += n;
    offset += n;
    size -= n;
  }
  pm_unlock(&g_lock);
  return 0;
}

/* ============================================================ IStorage */
static int read_storage(IpcCtx* c) {
  u64 offset = in64(c, 0), size = in64(c, 8), room;
  void* out = output_buffer(c, 0, &room);
  if (offset > g_size)
    return FS_RESULT_INVALID_ARGUMENT;
  if (size > room)
    size = room;
  if (size > g_size - offset)
    size = g_size - offset;
  if (out)
    romfs_read(offset, out, size);
  return 0;
}

static int romfs_storage(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case fssrv_IStorage_Read:
      return read_storage(c);
    case fssrv_IStorage_GetSize:
      out64(c, g_size);
      return 0;
    case fssrv_IStorage_Write:
    case fssrv_IStorage_Flush:
    case fssrv_IStorage_SetSize:
      return FS_RESULT_UNSUPPORTED_OPERATION;
    case fssrv_IStorage_OperateRange:
      out_range_info(c);
      return 0;
  }
  return stub_ok(o, c);
}

SvcObj* romfs_storage_new(void) {
  if (!g_size)
    WARN("fs: the game requests the RomFS but there is none (put the romfs folder in %s)\n", g_datadir);
  return svcobj_new("IStorage(romfs)", romfs_storage, 0);
}
