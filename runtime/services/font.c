/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* pl:u, the system fonts. nintendo's don't come with the runtime: each one is GAME_data/fonts/<name>.bfttf or
   .ttf if the user has it, and a font of the pc for the ones that are missing */
#include "services.h"

#define FONT_COUNT 6
#define SHARED_MEMORY_SIZE 0x1100000
#define FONT_LOADED 1
#define FONT_ALIGN 16

/* a BFTTF is a magic, the size and the TTF, all big endian words xored with a key. the shared memory keeps
   that header in front of each font with the TTF in the clear. the names come from Strato's
   shared_font_core.h */
#define SHARED_FONT_RESULT 0x7F9A0218 /* the magic after the xor */
#define SHARED_FONT_MAGIC 0x36F81A1E /* before it */
#define SHARED_FONT_KEY (SHARED_FONT_RESULT ^ SHARED_FONT_MAGIC)

typedef struct {
  u32 magic, size;
} FontHeader;

typedef struct {
  u8* data;
  u64 size;
} FontFile;

static const char* const g_names[FONT_COUNT] = {
  "FontStandard", "FontChineseSimplified", "FontExtendedChineseSimplified", "FontChineseTraditional",
  "FontKorean",   "FontNintendoExtended"
};
static struct {
  u32 offset, size; /* in the shared memory */
} g_fonts[FONT_COUNT];

static u32 swap32(u32 x) {
  return __builtin_bswap32(x);
}

/* ============================================================ files */
/* with room for a last incomplete word */
static FontFile read_font(const char* path) {
  FontFile font = { 0 };
  FILE* f = fopen(path, "rb");
  if (!f)
    return font;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size > 0 && (font.data = calloc(1, (size_t)size + 4))) {
    font.size = (u64)size;
    if (fread(font.data, 1, (size_t)size, f) != (size_t)size) {
      free(font.data);
      font = (FontFile){ 0 };
    }
  }
  fclose(f);
  return font;
}

static FontFile read_user_font(const char* name, const char* extension) {
  char path[1200];
  snprintf(path, sizeof path, "%sfonts/%s.%s", g_datadir, name, extension);
  FontFile font = read_font(path);
  if (font.data)
    LOG("pl: %s <- %s\n", name, path);
  return font;
}

static FontFile read_pc_font(void) {
#if defined(_WIN32)
  static const char* const names[] = { "arial.ttf", "segoeui.ttf", "tahoma.ttf" };
  const char* windows = getenv("WINDIR");
  char folder[512];
  snprintf(folder, sizeof folder, "%s\\Fonts\\", windows ? windows : "C:\\Windows");
#else
  static const char* const names[] = { "truetype/dejavu/DejaVuSans.ttf", "TTF/DejaVuSans.ttf",
                                       "truetype/freefont/FreeSans.ttf" };
  const char* folder = "/usr/share/fonts/";
#endif
  for (int i = 0; i < ARRAY_LEN(names); i++) {
    char path[600];
    snprintf(path, sizeof path, "%s%s", folder, names[i]);
    FontFile font = read_font(path);
    if (font.data) {
      LOG("pl: system font -> %s\n", path);
      return font;
    }
  }
  return (FontFile){ 0 };
}

/* ============================================================ the shared memory */
typedef struct {
  u8* memory;
  u64 used;
} FontWriter;

static u64 word_align(u64 bytes) {
  return (bytes + 3) & ~3ull;
}

/* returns the size of the TTF inside */
static u32 decrypt_bfttf(u8* out, const FontFile* font) {
  if (font->size < sizeof(FontHeader))
    return 0;
  const u32* words = (const u32*)font->data;
  u32 key = words[0] ^ SHARED_FONT_RESULT;
  u64 body = font->size - sizeof(FontHeader);
  for (u64 at = 0; at < body; at += 4) {
    u32 word;
    memcpy(&word, font->data + sizeof(FontHeader) + at, sizeof word);
    word = swap32(word ^ key);
    memcpy(out + at, &word, sizeof word);
  }
  u32 size = swap32(words[1] ^ key);
  return size < body ? size : (u32)body;
}

static int add_font(FontWriter* w, int index, const FontFile* font, int is_bfttf) {
  u64 body = word_align(font->size);
  if (w->used + sizeof(FontHeader) + body > SHARED_MEMORY_SIZE) {
    WARN("pl: font %s does not fit\n", g_names[index]);
    return 0;
  }
  FontHeader header = { swap32(SHARED_FONT_MAGIC), swap32((u32)body ^ SHARED_FONT_KEY) };
  u8* ttf = w->memory + w->used + sizeof header;
  memcpy(w->memory + w->used, &header, sizeof header);
  g_fonts[index].offset = (u32)(w->used + sizeof header);
  if (is_bfttf)
    g_fonts[index].size = decrypt_bfttf(ttf, font);
  else {
    memcpy(ttf, font->data, font->size);
    g_fonts[index].size = (u32)font->size;
  }
  w->used = (w->used + sizeof header + body + FONT_ALIGN - 1) & ~(u64)(FONT_ALIGN - 1);
  return 1;
}

/* 1 when the user has a file for it */
static int add_user_font(FontWriter* w, int index) {
  FontFile font = read_user_font(g_names[index], "bfttf");
  int is_bfttf = font.data != NULL;
  if (!is_bfttf)
    font = read_user_font(g_names[index], "ttf");
  if (!font.data)
    return 0;
  add_font(w, index, &font, is_bfttf);
  free(font.data);
  return 1;
}

/* every missing font points at the same copy of the pc's */
static void write_fonts(u8* memory) {
  FontWriter w = { memory, 0 };
  FontFile pc = { 0 };
  int pc_index = -1;
  for (int i = 0; i < FONT_COUNT; i++) {
    if (add_user_font(&w, i))
      continue;
    if (pc_index >= 0) {
      g_fonts[i] = g_fonts[pc_index];
      continue;
    }
    if (!pc.data)
      pc = read_pc_font();
    if (!pc.data) {
      WARN("pl: no TTF font found; system text will not be shown\n");
      return;
    }
    if (add_font(&w, i, &pc, 0))
      pc_index = i;
  }
  free(pc.data);
}

static KShmem* shared_memory(void) {
  static KShmem* shm;
  if (!shm) {
    shm = kshmem_new(SHARED_MEMORY_SIZE, "font");
    kobj_ref(&shm->o);
    write_fonts(kshmem_ptr(shm));
  }
  return shm;
}

/* ============================================================ ISharedFontManager */
static void list_fonts(IpcCtx* c) {
  u64 type_size, offset_size, font_size;
  u32* types = output_buffer(c, 0, &type_size);
  u32* offsets = output_buffer(c, 1, &offset_size);
  u32* sizes = output_buffer(c, 2, &font_size);
  for (u32 i = 0; i < FONT_COUNT; i++) {
    u64 end = (i + 1) * sizeof(u32);
    if (types && end <= type_size)
      types[i] = i;
    if (offsets && end <= offset_size)
      offsets[i] = g_fonts[i].offset;
    if (sizes && end <= font_size)
      sizes[i] = g_fonts[i].size;
  }
  out8(c, 1); /* all loaded */
  outpad(c, 4);
  out32(c, FONT_COUNT);
}

static int font_manager(SvcObj* o, IpcCtx* c) {
  KShmem* shm = shared_memory();
  u32 type = in32(c, 0);
  if (type >= FONT_COUNT)
    type = 0;
  switch (c->cmd) {
    case ISharedFontManager_RequestLoad:
      return 0;
    case ISharedFontManager_GetLoadState:
      out32(c, FONT_LOADED);
      return 0;
    case ISharedFontManager_GetSize:
      out32(c, g_fonts[type].size);
      return 0;
    case ISharedFontManager_GetSharedMemoryAddressOffset:
      out32(c, g_fonts[type].offset);
      return 0;
    case ISharedFontManager_GetSharedMemoryNativeHandle:
      out_copy_h(c, h_new(&shm->o));
      return 0;
    case ISharedFontManager_GetSharedFontInOrderOfPriority:
    case ISharedFontManager_GetSharedFontInOrderOfPriorityForSystem:
      list_fonts(c);
      return 0;
  }
  return stub_ok(o, c);
}

static SvcObj* new_font_manager(void) {
  return svcobj_new("pl:u", font_manager, 0);
}

void font_init(void) {
  static const ServiceEntry list[] = { { "pl:u", new_font_manager }, { "pl:s", new_font_manager } };
  REGISTER_SERVICES(list);
}
