/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* IFileSystem over a folder of the pc: saves, the SD card. names with .. or a drive letter don't get out of
 * it */
#include "fs.h"

#define GUEST_PATH_MAX 0x301 /* FS_MAX_PATH of libnx, with the 0 at the end */
#define HOST_PATH_MAX 1100
#define FREE_SPACE (4ull << 30)
#define TOTAL_SPACE (8ull << 30)

enum {
  ENTRY_DIR,
  ENTRY_FILE
}; /* FsDirEntryType */
enum {
  OPEN_READ = 1 << 0,
  OPEN_WRITE = 1 << 1,
  OPEN_APPEND = 1 << 2
}; /* FsOpenMode */
enum {
  READ_DIRS = 1 << 0,
  READ_FILES = 1 << 1
}; /* FsDirOpenMode */
enum {
  WRITE_FLUSH = 1 << 0
}; /* FsWriteOption */

/* ============================================================ folders of the pc */
static void make_folders(const char* path) {
  char partial[HOST_PATH_MAX];
  snprintf(partial, sizeof partial, "%s", path);
  for (char* p = partial + 1; *p; p++)
    if (*p == '/') {
      *p = 0;
      plat_mkdir(partial);
      *p = '/';
    }
  plat_mkdir(partial);
}

static void copy_file(const char* from, const char* to) {
  static char buffer[1 << 16];
  FILE* in = fopen(from, "rb");
  FILE* out = in ? fopen(to, "wb") : NULL;
  size_t n;
  while (out && (n = fread(buffer, 1, sizeof buffer, in)) > 0)
    fwrite(buffer, 1, n, out);
  if (in)
    fclose(in);
  if (out)
    fclose(out);
}

void copy_tree(const char* from, const char* to) {
  PDir d;
  if (plat_dir_open(&d, from))
    return;
  make_folders(to);
  while (plat_dir_next(&d)) {
    char source[1600], target[1600];
    snprintf(source, sizeof source, "%s/%s", from, d.name);
    snprintf(target, sizeof target, "%s/%s", to, d.name);
    if (d.is_dir)
      copy_tree(source, target);
    else
      copy_file(source, target);
  }
  plat_dir_close(&d);
}

static void remove_folder(const char* path) {
#if defined(_WIN32)
  RemoveDirectoryA(path);
#else
  rmdir(path);
#endif
}

static void empty_folder(const char* path) {
  PDir d;
  if (plat_dir_open(&d, path))
    return;
  while (plat_dir_next(&d)) {
    char entry[1600];
    snprintf(entry, sizeof entry, "%s/%s", path, d.name);
    if (d.is_dir) {
      empty_folder(entry);
      remove_folder(entry);
    } else
      remove(entry);
  }
  plat_dir_close(&d);
}

static int file_exists(const char* path) {
  FILE* f = fopen(path, "rb");
  if (f)
    fclose(f);
  return f != NULL;
}

/* ============================================================ IFile */
typedef struct {
  FILE* f;
  char path[HOST_PATH_MAX];
} HostFile;

static u64 file_size(HostFile* h) {
  fflush(h->f);
  fseek(h->f, 0, SEEK_END);
  return (u64)ftell(h->f);
}

static void grow_file(HostFile* h, u64 bytes) {
  static const u8 zeros[4096];
  while (bytes) {
    u64 n = bytes < sizeof zeros ? bytes : sizeof zeros;
    fwrite(zeros, 1, n, h->f);
    bytes -= n;
  }
  fflush(h->f);
}

/* writes the file again with less in it. this way it also works on a file that was opened just to read */
static void shrink_file(HostFile* h, u64 size) {
  u8* data = malloc(size ? size : 1);
  fseek(h->f, 0, SEEK_SET);
  size_t kept = fread(data, 1, size, h->f);
  FILE* shorter = fopen(h->path, "wb+");
  if (shorter) {
    fclose(h->f);
    h->f = shorter;
    fwrite(data, 1, kept, h->f);
    fflush(h->f);
  }
  free(data);
}

static void set_file_size(HostFile* h, u64 size) {
  u64 now = file_size(h);
  if (size > now)
    grow_file(h, size - now);
  else if (size < now)
    shrink_file(h, size);
}

static void read_file(HostFile* h, IpcCtx* c, u64 offset, u64 size) {
  u64 room;
  void* out = output_buffer(c, 0, &room);
  fseek(h->f, (long)offset, SEEK_SET);
  out64(c, out ? fread(out, 1, size < room ? size : room, h->f) : 0);
}

static void write_file(HostFile* h, IpcCtx* c, u32 options, u64 offset, u64 size) {
  u64 have;
  const void* in = input_buffer(c, 0, &have);
  fseek(h->f, (long)offset, SEEK_SET);
  if (in)
    fwrite(in, 1, size < have ? size : have, h->f);
  if (options & WRITE_FLUSH)
    fflush(h->f);
}

static int host_file(SvcObj* o, IpcCtx* c) {
  HostFile* h = o->data;
  switch (c->cmd) {
    case IFile_Read:
      read_file(h, c, in64(c, 8), in64(c, 16));
      return 0;
    case IFile_Write:
      write_file(h, c, in32(c, 0), in64(c, 8), in64(c, 16));
      return 0;
    case IFile_Flush:
      fflush(h->f);
      return 0;
    case IFile_SetSize:
      set_file_size(h, in64(c, 0));
      return 0;
    case IFile_GetSize:
      out64(c, file_size(h));
      return 0;
    case IFile_OperateRange:
      out_range_info(c);
      return 0;
  }
  return stub_ok(o, c);
}

static void host_file_destroy(SvcObj* o) {
  HostFile* h = o->data;
  if (h->f)
    fclose(h->f);
}

/* ============================================================ IDirectory */
typedef struct {
  char name[GUEST_PATH_MAX];
  u8 padding[3];
  i8 type;
  u8 padding2[3];
  i64 file_size;
} DirectoryEntry; /* FsDirectoryEntry of libnx */
_Static_assert(sizeof(DirectoryEntry) == 0x310, "DirectoryEntry");

typedef struct {
  PDir d;
  int is_open;
  u32 filter;
  char path[HOST_PATH_MAX];
} HostDir;

static int next_entry(PDir* d, u32 filter) {
  while (plat_dir_next(d))
    if (filter & (d->is_dir ? READ_DIRS : READ_FILES))
      return 1;
  return 0;
}

static u64 read_entries(HostDir* h, IpcCtx* c) {
  u64 size, count = 0;
  DirectoryEntry* out = output_buffer(c, 0, &size);
  for (u64 max = out ? size / sizeof *out : 0; count < max && h->is_open; count++) {
    if (!next_entry(&h->d, h->filter)) {
      plat_dir_close(&h->d);
      h->is_open = 0;
      break;
    }
    DirectoryEntry* e = &out[count];
    memset(e, 0, sizeof *e);
    strncpy(e->name, h->d.name, sizeof e->name - 1);
    e->type = h->d.is_dir ? ENTRY_DIR : ENTRY_FILE;
    e->file_size = h->d.is_dir ? 0 : (i64)h->d.size;
  }
  return count;
}

static u64 count_entries(const HostDir* h) {
  PDir d;
  u64 count = 0;
  if (plat_dir_open(&d, h->path))
    return 0;
  while (next_entry(&d, h->filter))
    count++;
  plat_dir_close(&d);
  return count;
}

static int host_dir(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IDirectory_Read:
      out64(c, read_entries(o->data, c));
      return 0;
    case IDirectory_GetEntryCount:
      out64(c, count_entries(o->data));
      return 0;
  }
  return stub_ok(o, c);
}

static void host_dir_destroy(SvcObj* o) {
  HostDir* h = o->data;
  if (h->is_open)
    plat_dir_close(&h->d);
}

/* ============================================================ paths */
typedef struct {
  char root[1024];
} HostFs;

static void read_guest_path(IpcCtx* c, int index, char* out) {
  u64 address, size;
  int n = 0;
  if (!buf_xs(c, index, &address, &size) || !address)
    buf_in(c, index, &address, &size);
  if (address) {
    const char* p = (const char*)GP(address);
    while (n < GUEST_PATH_MAX - 1 && p[n]) {
      out[n] = p[n];
      n++;
    }
  }
  out[n] = 0;
}

static int is_separator(char c) {
  return c == '/' || c == '\\';
}

/* horizon rejects paths that climb out of the mount and so does this. a game bug like
   DeleteDirectoryRecursively("/../..") would delete files outside the save folder */
static int path_escapes(const char* path) {
  while (*path) {
    while (is_separator(*path))
      path++;
    const char* name = path;
    while (*path && !is_separator(*path))
      path++;
    size_t length = (size_t)(path - name);
    if ((length == 2 && !memcmp(name, "..", 2)) || memchr(name, ':', length))
      return 1;
  }
  return 0;
}

static void to_host_path(const HostFs* fs, const char* path, char* out) {
  while (*path == '/')
    path++;
  snprintf(out, HOST_PATH_MAX, "%s/%s", fs->root, path);
  size_t length = strlen(out);
  while (length > 0 && out[length - 1] == '/')
    out[--length] = 0;
  for (char* p = out; *p; p++)
    if (*p == '\\')
      *p = '/';
}

/* ============================================================ IFileSystem */
/* a game that waits for a file it can't find shows up here */
static int not_found(const char* what, const char* path) {
  static int logged;
  if (logged < 40) {
    logged++;
    LOG("fs: %s %s -> not found\n", what, path);
  }
  return FS_RESULT_PATH_NOT_FOUND;
}

static int create_file(const char* path, u64 size) {
  if (file_exists(path))
    return FS_RESULT_PATH_ALREADY_EXISTS;
  FILE* f = fopen(path, "wb");
  if (!f)
    return FS_RESULT_PATH_NOT_FOUND;
  if (size) {
    fseek(f, (long)size - 1, SEEK_SET);
    fputc(0, f);
  }
  fclose(f);
  return 0;
}

static int create_directory(const char* path) {
  if (plat_is_dir(path))
    return FS_RESULT_PATH_ALREADY_EXISTS;
  return plat_mkdir(path) ? FS_RESULT_PATH_NOT_FOUND : 0;
}

static int get_entry_type(IpcCtx* c, const char* guest, const char* path) {
  if (plat_is_dir(path) || !strcmp(guest, "/") || !guest[0])
    out32(c, ENTRY_DIR);
  else if (file_exists(path))
    out32(c, ENTRY_FILE);
  else
    return not_found("GetEntryType", guest);
  return 0;
}

static int open_file(IpcCtx* c, const char* guest, const char* path, u32 mode) {
  FILE* f = fopen(path, mode & OPEN_WRITE ? "rb+" : "rb");
  if (!f)
    return not_found("OpenFile", guest);
  SvcObj* o = svcobj_new("IFile", host_file, sizeof(HostFile));
  HostFile* h = o->data;
  o->destroy = host_file_destroy;
  h->f = f;
  strcpy(h->path, path);
  out_obj(c, o);
  return 0;
}

static int open_directory(IpcCtx* c, const char* guest, const char* path, u32 filter) {
  if (!plat_is_dir(path))
    return not_found("OpenDirectory", guest);
  SvcObj* o = svcobj_new("IDirectory", host_dir, sizeof(HostDir));
  HostDir* h = o->data;
  o->destroy = host_dir_destroy;
  h->filter = filter ? filter : READ_DIRS | READ_FILES;
  strcpy(h->path, path);
  h->is_open = !plat_dir_open(&h->d, path);
  out_obj(c, o);
  return 0;
}

static int rename_entry(const HostFs* fs, IpcCtx* c, const char* path) {
  char guest[GUEST_PATH_MAX], target[HOST_PATH_MAX];
  read_guest_path(c, 1, guest);
  if (path_escapes(guest))
    return FS_RESULT_PATH_NOT_FOUND;
  to_host_path(fs, guest, target);
  return rename(path, target) ? FS_RESULT_PATH_NOT_FOUND : 0;
}

/* the commands with a path. -1 when it isn't one of them */
static int path_command(const HostFs* fs, IpcCtx* c) {
  char guest[GUEST_PATH_MAX], path[HOST_PATH_MAX];
  if (c->cmd > IFileSystem_QueryEntry || c->cmd == IFileSystem_Commit)
    return -1;
  read_guest_path(c, 0, guest);
  if (path_escapes(guest))
    return FS_RESULT_PATH_NOT_FOUND;
  to_host_path(fs, guest, path);
  switch (c->cmd) {
    case IFileSystem_CreateFile:
      return create_file(path, in64(c, 8));
    case IFileSystem_DeleteFile:
      return remove(path) ? FS_RESULT_PATH_NOT_FOUND : 0;
    case IFileSystem_CreateDirectory:
      return create_directory(path);
    case IFileSystem_DeleteDirectory:
    case IFileSystem_DeleteDirectoryRecursively:
      empty_folder(path);
      remove_folder(path);
      return 0;
    case IFileSystem_CleanDirectoryRecursively:
      empty_folder(path);
      return 0;
    case IFileSystem_RenameFile:
    case IFileSystem_RenameDirectory:
      return rename_entry(fs, c, path);
    case IFileSystem_GetEntryType:
      return get_entry_type(c, guest, path);
    case IFileSystem_OpenFile:
      return open_file(c, guest, path, in32(c, 0));
    case IFileSystem_OpenDirectory:
      return open_directory(c, guest, path, in32(c, 0));
    case IFileSystem_GetFreeSpaceSize:
      out64(c, FREE_SPACE);
      return 0;
    case IFileSystem_GetTotalSpaceSize:
      out64(c, TOTAL_SPACE);
      return 0;
    case IFileSystem_GetFileTimeStampRaw: {
      static const u8 no_time_stamp[0x20];
      outbytes(c, no_time_stamp, sizeof no_time_stamp);
      return 0;
    }
    case IFileSystem_QueryEntry:
      return 0;
  }
  return -1;
}

static int host_file_system(SvcObj* o, IpcCtx* c) {
  int result = path_command(o->data, c);
  if (result >= 0)
    return result;
  if (c->cmd == IFileSystem_Commit)
    return 0;
  if (c->cmd == IFileSystem_GetFileSystemAttribute) {
    out64(c, 0);
    return 0;
  }
  return stub_ok(o, c);
}

SvcObj* host_fs_new(const char* root) {
  SvcObj* o = svcobj_new("IFileSystem", host_file_system, sizeof(HostFs));
  HostFs* fs = o->data;
  snprintf(fs->root, sizeof fs->root, "%s", root);
  size_t length = strlen(fs->root);
  while (length && is_separator(fs->root[length - 1]))
    fs->root[--length] = 0;
  make_folders(fs->root);
  return o;
}
