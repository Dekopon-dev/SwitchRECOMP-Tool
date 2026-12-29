/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* decoded pictures in NV12, and which output surface of nvdec has each one */
#include "video.h"
#include "nvdec.h"

Picture g_picture;
u32 g_pictures_decoded;

int picture_reserve(Picture* p, u32 width, u32 height) {
  u32 luma = width * height, chroma = width * ((height + 1) / 2);
  if (p->luma_room >= luma && p->chroma_room >= chroma)
    return 1;
  u8 *new_luma = malloc(luma), *new_chroma = malloc(chroma);
  if (!new_luma || !new_chroma) {
    free(new_luma);
    free(new_chroma);
    return 0;
  }
  free(p->luma);
  free(p->chroma);
  p->luma = new_luma;
  p->chroma = new_chroma;
  p->luma_room = luma;
  p->chroma_room = chroma;
  return 1;
}

int picture_copy(Picture* to, const Picture* from) {
  if (to == from)
    return 1;
  if (!picture_reserve(to, from->width, from->height))
    return 0;
  to->width = from->width;
  to->height = from->height;
  memcpy(to->luma, from->luma, (size_t)from->width * from->height);
  memcpy(to->chroma, from->chroma, (size_t)from->width * ((from->height + 1) / 2));
  return 1;
}

void picture_free(Picture* p) {
  free(p->luma);
  free(p->chroma);
  memset(p, 0, sizeof *p);
}

int picture_begin(u32 width, u32 height) {
  if (!width || !height || width > PICTURE_MAX || height > PICTURE_MAX)
    return 0;
  if (!picture_reserve(&g_picture, width, height))
    return 0;
  g_picture.width = width;
  g_picture.height = height;
  return 1;
}

/* ============================================================ surfaces */
#define SURFACES 32

typedef struct {
  u64 luma, display; /* the two addresses vic can ask for */
  u64 last_save; /* 0 for an empty one */
  const void* owner;
  u32 frame;
  Picture picture;
} Surface;

static Surface g_surfaces[SURFACES];

u64 nvdec_output_surface(const Methods* m) {
  u64 picture = method_address(m, NVDEC_SET_PICTURE_LUMA_OFFSET3);
  return picture ? picture : method_address(m, NVDEC_SET_DISPLAY_BUF_LUMA_OFFSET);
}

/* the surface that has this frame of the owner, or the last one it saved */
static Surface* previous_surface(const void* owner, u32 frame) {
  Surface* last = NULL;
  for (Surface* s = g_surfaces; s < g_surfaces + SURFACES; s++) {
    if (!s->last_save || s->owner != owner)
      continue;
    if (s->frame == frame)
      return s;
    if (!last || s->last_save > last->last_save)
      last = s;
  }
  return last;
}

static Surface* surface_for(u64 luma) {
  Surface* oldest = g_surfaces;
  for (Surface* s = g_surfaces; s < g_surfaces + SURFACES; s++) {
    if (s->luma == luma)
      return s;
    if (s->last_save < oldest->last_save)
      oldest = s;
  }
  return oldest;
}

void surface_save(const Methods* nvdec, const void* owner, u32 frame, int shown) {
  static u64 saves;
  u64 luma = nvdec_output_surface(nvdec);
  const Picture* picture = &g_picture;
  if (!luma || !g_picture.width || !g_picture.height)
    return;
  if (!shown) {
    Surface* previous = previous_surface(owner, frame);
    if (!previous)
      return;
    picture = &previous->picture;
  }
  Surface* s = surface_for(luma);
  if (!picture_copy(&s->picture, picture))
    return;
  s->luma = luma;
  s->display = method_address(nvdec, NVDEC_SET_DISPLAY_BUF_LUMA_OFFSET);
  s->owner = owner;
  s->frame = frame;
  s->last_save = ++saves;
}

const Picture* surface_find(u64 luma) {
  if (!luma)
    return NULL;
  for (int i = 0; i < SURFACES; i++) {
    const Surface* s = &g_surfaces[i];
    if (s->last_save && (s->luma == luma || s->display == luma))
      return &s->picture;
  }
  return NULL;
}
