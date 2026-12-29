/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* reads just enough of a .webm to find its vp9 frames: the tree of EBML elements down to the blocks (RFC 8794
   and 9559), and the superframes inside a block (VP9 bitstream specification, annex B). adapted from
   DaniSald/Metroid-Dread-Recomp runtime/vp9video.inc (AGPL-3.0) */
#include "webm.h"
#include <stdlib.h>

enum { /* element ids of matroska */
  ID_SEGMENT = 0x18538067,
  ID_CLUSTER = 0x1F43B675,
  ID_SIMPLE_BLOCK = 0xA3,
  ID_BLOCK_GROUP = 0xA0,
  ID_BLOCK = 0xA1,
  ID_TRACKS = 0x1654AE6B,
  ID_TRACK_ENTRY = 0xAE,
  ID_TRACK_NUMBER = 0xD7,
  ID_CODEC_ID = 0x86,
};
#define VP9_CODEC_ID "V_VP9"
#define DEPTH_MAX 8
#define UNKNOWN_SIZE (~0ull)

typedef struct {
  const u8* file;
  WebmIndex index;
  u32 capacity;
  u64 video_track;
  u64 entry_number; /* of the TrackEntry being read */
  int entry_is_vp9;
} Reader;

/* ============================================================ frames */
static void add_frame(Reader* r, const u8* data, u32 size) {
  if (!size)
    return;
  if (r->index.count == r->capacity) {
    u32 capacity = r->capacity ? r->capacity * 2 : 1024;
    WebmFrame* frames = realloc(r->index.frames, capacity * sizeof *frames);
    if (!frames)
      return;
    r->index.frames = frames;
    r->capacity = capacity;
  }
  r->index.frames[r->index.count++] = (WebmFrame){ (u32)(data - r->file), size };
}

/* a superframe has hidden frames in front of the one that shows, and at the end an index with their sizes.
   the index starts and ends with the same byte. 0 when the packet isn't one */
static int add_superframe(Reader* r, const u8* packet, u32 size) {
  u8 marker = packet[size - 1];
  u32 count = (marker & 7) + 1, bytes = (marker >> 3 & 3) + 1, index_size = 2 + bytes * count;
  if ((marker & 0xE0) != 0xC0 || size < index_size || packet[size - index_size] != marker)
    return 0;
  const u8* entry = packet + size - index_size + 1;
  u32 offset = 0;
  for (; count; count--, entry += bytes) {
    u32 frame_size = 0;
    memcpy(&frame_size, entry, bytes);
    if (!frame_size || offset + frame_size > size - index_size)
      break;
    add_frame(r, packet + offset, frame_size);
    offset += frame_size;
  }
  return 1;
}

/* ============================================================ elements */
/* a number whose first byte says, with its leading zeros, how many there are. returns its length, 0 when it's
 * cut */
static int read_number(const u8* p, const u8* end, int max_length, int keep_marker, u64* value) {
  if (p >= end || !*p)
    return 0;
  int length = __builtin_clz(*p) - 23;
  if (length > max_length || length > end - p)
    return 0;
  u64 mask = keep_marker ? 0xFF : 0xFFu >> length;
  *value = *p & mask;
  for (int i = 1; i < length; i++)
    *value = *value << 8 | p[i];
  return length;
}

static int read_size(const u8* p, const u8* end, u64* size) {
  int length = read_number(p, end, 8, 0, size);
  if (length && *size == (1ull << 7 * length) - 1)
    *size = UNKNOWN_SIZE;
  return length;
}

static u64 read_be(const u8* p, const u8* end) {
  u64 value = 0;
  while (p < end)
    value = value << 8 | *p++;
  return value;
}

/* track number, 2 bytes with the time, flags and the packet */
static void read_block(Reader* r, const u8* p, const u8* end) {
  enum {
    LACING = 0x06
  };
  u64 track;
  int length = read_number(p, end, 8, 0, &track);
  if (!length || end - p < length + 3)
    return;
  p += length;
  if ((r->video_track && track != r->video_track) || (p[2] & LACING)) /* only sound uses lacing */
    return;
  p += 3;
  u32 size = (u32)(end - p);
  if (size && !add_superframe(r, p, size))
    add_frame(r, p, size);
}

static void read_elements(Reader* r, const u8* p, const u8* end, int depth) {
  while (p < end && depth <= DEPTH_MAX) {
    u64 id, size;
    int length = read_number(p, end, 4, 1, &id);
    if (!length)
      return;
    p += length;
    length = read_size(p, end, &size);
    if (!length)
      return;
    p += length;
    const u8* next = size > (u64)(end - p) ? end : p + size;
    switch (id) {
      case ID_SEGMENT:
      case ID_CLUSTER:
      case ID_BLOCK_GROUP:
      case ID_TRACKS:
        read_elements(r, p, next, depth + 1);
        break;
      case ID_TRACK_ENTRY:
        r->entry_number = 0;
        r->entry_is_vp9 = 0;
        read_elements(r, p, next, depth + 1);
        if (r->entry_is_vp9 && !r->video_track)
          r->video_track = r->entry_number;
        break;
      case ID_TRACK_NUMBER:
        r->entry_number = read_be(p, next);
        break;
      case ID_CODEC_ID:
        if (next - p >= (int)strlen(VP9_CODEC_ID) && !memcmp(p, VP9_CODEC_ID, strlen(VP9_CODEC_ID)))
          r->entry_is_vp9 = 1;
        break;
      case ID_SIMPLE_BLOCK:
      case ID_BLOCK:
        read_block(r, p, next);
        break;
    }
    p = next;
  }
}

WebmIndex webm_index(const u8* file, u64 size) {
  Reader r = { .file = file };
  read_elements(&r, file, file + size, 0);
  r.index.track = (u32)r.video_track;
  return r.index;
}
