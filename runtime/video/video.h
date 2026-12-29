/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the video engines. nvdec decodes a frame of a movie and vic copies it to the surface that the game draws */
#ifndef SWR_VIDEO_H
#define SWR_VIDEO_H
#include "rt.h"

/* ============================================================ methods of an engine */
#define METHODS_SIZE 0x1000

typedef struct {
  u32 value[METHODS_SIZE / 4]; /* the last one the game wrote */
} Methods;

static inline u32 method(const Methods* m, u32 offset) {
  return m->value[offset / 4];
}

/* the methods with an address hold it in units of 256 bytes */
static inline u64 method_address(const Methods* m, u32 offset) {
  return (u64)method(m, offset) << 8;
}

void nvdec_execute(const Methods* m);
void vic_execute(const Methods* m);

/* one job at a time. the lock also covers the list of movies that vp9_note_file fills */
void video_lock(void);
void video_unlock(void);

/* ============================================================ iova.c: the addresses that the engines use */
u32 iova_map(u32 nvmap_handle); /* 0 when there's no memory behind the handle */
u8* iova_pointer(u64 iova, u64 size); /* NULL when it isn't mapped */

/* ============================================================ picture.c */
typedef struct {
  u8* luma;
  u8* chroma; /* U and V in turns, half the rows */
  u32 width, height;
  u32 luma_room, chroma_room;
} Picture;

#define PICTURE_MAX 4096 /* pixels, of either side */

extern Picture g_picture; /* the last one decoded */
extern u32 g_pictures_decoded;

int picture_reserve(Picture* p, u32 width, u32 height);
int picture_copy(Picture* to, const Picture* from);
void picture_free(Picture* p);
/* sets the size of g_picture and makes room for it. 0 when it can't hold one like that */
int picture_begin(u32 width, u32 height);

/* the games with vp9 movies play several at once, so each output surface remembers its picture. shown is 0
   when the job gave nothing new: the picture is then the one that the owner had for that frame, or its last
   one */
void surface_save(const Methods* nvdec, const void* owner, u32 frame, int shown);
const Picture* surface_find(u64 luma_address);

/* ============================================================ the decoders */
void h264_decode(const Methods* m);
/* 0 when the job isn't a frame of a movie that the game opened */
int vp9_decode(const Methods* m);
u64 nvdec_output_surface(const Methods* m);
void nvdec_write_status(const Methods* m, u32 blocks, int failed);
#endif
