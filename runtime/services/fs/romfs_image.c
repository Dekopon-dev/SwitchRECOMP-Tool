/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* writes RomFS tables. the structures are the ones in libnx (romfs_dev.h) */
#include "romfs_image.h"

#define NO_ENTRY 0xFFFFFFFFu
#define FILE_ALIGN 16

typedef struct {
  u64 header_size;
  u64 dir_hash_table_off, dir_hash_table_size, dir_table_off, dir_table_size;
  u64 file_hash_table_off, file_hash_table_size, file_table_off, file_table_size;
  u64 file_data_off;
} RomfsHeader;

typedef struct {
  u32 parent, sibling, child_dir, child_file, next_hash, name_len;
  char name[];
} RomfsDir;

typedef struct {
  u32 parent, sibling;
  u64 data_off, data_size;
  u32 next_hash, name_len;
  char name[];
} RomfsFile;

/* ============================================================ the tree */
typedef struct {
  char* name;
  int parent;
  int first_dir, last_dir, first_file, last_file, sibling; /* -1 for none */
  u32 offset; /* in its table */
} DirNode;

typedef struct {
  char* name;
  int parent, sibling;
  u32 offset;
  u64 size, data_offset;
} FileNode;

struct RomfsTree {
  DirNode* dirs;
  FileNode* files;
  int ndirs, nfiles, dir_capacity, file_capacity;
};

static void* grow(void* list, int count, int* capacity, size_t item) {
  if (count < *capacity)
    return list;
  *capacity = *capacity ? *capacity * 2 : 256;
  return realloc(list, *capacity * item);
}

int romfs_add_dir(RomfsTree* t, const char* name, int parent) {
  t->dirs = grow(t->dirs, t->ndirs, &t->dir_capacity, sizeof *t->dirs);
  int index = t->ndirs++;
  t->dirs[index] = (DirNode){ strdup(name), parent, -1, -1, -1, -1, -1, 0 };
  if (index == ROMFS_ROOT)
    return index;
  DirNode* p = &t->dirs[parent];
  if (p->last_dir < 0)
    p->first_dir = index;
  else
    t->dirs[p->last_dir].sibling = index;
  p->last_dir = index;
  return index;
}

int romfs_add_file(RomfsTree* t, const char* name, int parent, u64 size) {
  t->files = grow(t->files, t->nfiles, &t->file_capacity, sizeof *t->files);
  int index = t->nfiles++;
  t->files[index] = (FileNode){ .name = strdup(name), .parent = parent, .sibling = -1, .size = size };
  DirNode* p = &t->dirs[parent];
  if (p->last_file < 0)
    p->first_file = index;
  else
    t->files[p->last_file].sibling = index;
  p->last_file = index;
  return index;
}

RomfsTree* romfs_tree_new(void) {
  RomfsTree* t = calloc(1, sizeof *t);
  romfs_add_dir(t, "", ROMFS_ROOT);
  return t;
}

void romfs_tree_free(RomfsTree* t) {
  for (int i = 0; i < t->ndirs; i++)
    free(t->dirs[i].name);
  for (int i = 0; i < t->nfiles; i++)
    free(t->files[i].name);
  free(t->dirs);
  free(t->files);
  free(t);
}

int romfs_dir_count(const RomfsTree* t) {
  return t->ndirs;
}

int romfs_file_count(const RomfsTree* t) {
  return t->nfiles;
}

u64 romfs_file_size(const RomfsTree* t, int file) {
  return t->files[file].size;
}

u64 romfs_file_offset(const RomfsTree* t, int file) {
  return t->files[file].data_offset;
}

u64 romfs_data_size(const RomfsTree* t) {
  if (!t->nfiles)
    return 0;
  const FileNode* last = &t->files[t->nfiles - 1];
  return last->data_offset + last->size;
}

/* ============================================================ the tables */
u32 romfs_bucket_count(u32 entries) {
  if (entries < 3)
    return 3;
  if (entries < 19)
    return entries | 1;
  u32 n = entries;
  while (!(n % 2) || !(n % 3) || !(n % 5) || !(n % 7) || !(n % 11) || !(n % 13) || !(n % 17))
    n++;
  return n;
}

static u32 name_hash(u32 parent, const char* name) {
  u32 h = parent ^ 123456789;
  for (; *name; name++)
    h = (h >> 5 | h << 27) ^ (u8)*name;
  return h;
}

static u64 align_up(u64 x, u64 align) {
  return (x + align - 1) & ~(align - 1);
}

static u32 entry_size(size_t fixed, const char* name) {
  return (u32)(fixed + align_up(strlen(name), 4));
}

/* gives every entry its place and returns the size of both tables */
static void place_entries(RomfsTree* t, u32* dir_table, u32* file_table) {
  *dir_table = *file_table = 0;
  for (int i = 0; i < t->ndirs; i++) {
    t->dirs[i].offset = *dir_table;
    *dir_table += entry_size(sizeof(RomfsDir), t->dirs[i].name);
  }
  u64 data = 0;
  for (int i = 0; i < t->nfiles; i++) {
    t->files[i].offset = *file_table;
    *file_table += entry_size(sizeof(RomfsFile), t->files[i].name);
    data = align_up(data, FILE_ALIGN);
    t->files[i].data_offset = data;
    data += t->files[i].size;
  }
}

static u32 dir_offset(const RomfsTree* t, int dir) {
  return dir < 0 ? NO_ENTRY : t->dirs[dir].offset;
}

static u32 file_offset(const RomfsTree* t, int file) {
  return file < 0 ? NO_ENTRY : t->files[file].offset;
}

/* puts an entry first in its bucket and returns the one that was there */
static u32 link_bucket(u32* table, u32 buckets, u32 hash, u32 offset) {
  u32 before = table[hash % buckets];
  table[hash % buckets] = offset;
  return before;
}

static void write_dirs(const RomfsTree* t, u8* table, u32* hashes, u32 buckets) {
  for (int i = 0; i < t->ndirs; i++) {
    const DirNode* n = &t->dirs[i];
    RomfsDir* e = (RomfsDir*)(table + n->offset);
    e->parent = dir_offset(t, n->parent);
    e->sibling = dir_offset(t, n->sibling);
    e->child_dir = dir_offset(t, n->first_dir);
    e->child_file = file_offset(t, n->first_file);
    e->next_hash = link_bucket(hashes, buckets, name_hash(e->parent, n->name), n->offset);
    e->name_len = (u32)strlen(n->name);
    memcpy(e->name, n->name, e->name_len);
  }
}

static void write_files(const RomfsTree* t, u8* table, u32* hashes, u32 buckets) {
  for (int i = 0; i < t->nfiles; i++) {
    const FileNode* n = &t->files[i];
    RomfsFile* e = (RomfsFile*)(table + n->offset);
    e->parent = dir_offset(t, n->parent);
    e->sibling = file_offset(t, n->sibling);
    e->data_off = n->data_offset;
    e->data_size = n->size;
    e->next_hash = link_bucket(hashes, buckets, name_hash(e->parent, n->name), n->offset);
    e->name_len = (u32)strlen(n->name);
    memcpy(e->name, n->name, e->name_len);
  }
}

u8* romfs_write_tables(RomfsTree* t, const RomfsLayout* layout, u64 extra, u64* data_offset) {
  RomfsHeader h = { .header_size = sizeof h };
  u32 dir_table, file_table;
  place_entries(t, &dir_table, &file_table);
  h.dir_hash_table_off = sizeof h;
  h.dir_hash_table_size = layout->dir_buckets * sizeof(u32);
  h.dir_table_off = h.dir_hash_table_off + h.dir_hash_table_size;
  h.dir_table_size = dir_table;
  h.file_hash_table_off = h.dir_table_off + dir_table;
  h.file_hash_table_size = layout->file_buckets * sizeof(u32);
  h.file_table_off = h.file_hash_table_off + h.file_hash_table_size;
  h.file_table_size = file_table;
  h.file_data_off = align_up(h.file_table_off + file_table, layout->data_align);

  u8* image = calloc(1, h.file_data_off + extra);
  if (!image)
    return NULL;
  u32* dir_hashes = (u32*)(image + h.dir_hash_table_off);
  u32* file_hashes = (u32*)(image + h.file_hash_table_off);
  memcpy(image, &h, sizeof h);
  memset(dir_hashes, 0xFF, h.dir_hash_table_size); /* NO_ENTRY */
  memset(file_hashes, 0xFF, h.file_hash_table_size);
  write_files(t, image + h.file_table_off, file_hashes, layout->file_buckets);
  write_dirs(t, image + h.dir_table_off, dir_hashes, layout->dir_buckets);
  *data_offset = h.file_data_off;
  return image;
}
