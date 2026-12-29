/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the movies that vp9.c has loaded, for its cache and its trace */
#ifndef SWR_VP9_H
#define SWR_VP9_H
#include "video.h"
#include "vpx/vpx_decoder.h"
#include "vpx/vp8dx.h"

typedef struct {
  u32 offset, size; /* in the file */
  u64 tail_hash;
  Picture cached; /* no luma when it isn't there */
  u64 last_use; /* of the cached picture */
} MovieFrame;

typedef struct {
  const char* path; /* NULL for a free one */
  u8* file;
  MovieFrame* frames;
  u32 frame_count, cached_count;
  int position; /* the last frame a job asked for, -1 before the first. same for the next two */
  int decoded; /* the last one that went through the decoder */
  int last_visible; /* the last one that gave a picture */
  int has_decoder;
  vpx_codec_ctx_t decoder;
  u64 last_use;
} Movie;

#define MOVIES 8 /* metroid dread plays up to 3 together and goes back to older ones */
extern Movie g_movies[MOVIES];

/* ============================================================ vp9_cache.c */
int vp9_cache_enabled(void);
void vp9_cache_store(Movie* movie, u32 frame, const Picture* picture);
int vp9_cache_restore(MovieFrame* frame); /* into g_picture */
void vp9_free_frames(Movie* movie); /* and the file */

/* ============================================================ vp9_trace.c: SWR_TRACE_VP9 and its files */
typedef struct {
  u64 reset, decode, copy, store; /* ns, of one job */
  u64 frames_decoded, cache_hits; /* since the start */
  u64 cache_bytes;
} Vp9Counters;
extern Vp9Counters g_vp9_counters;

typedef struct {
  int on;
  u32 job;
  u64 start, work_start;
  int previous;
  u32 pictures;
  Vp9Counters before;
} Vp9Trace;

int vp9_trace_on(void);
void vp9_trace_job_start(Vp9Trace* t);
void vp9_trace_work_start(Vp9Trace* t, const Movie* movie);
void vp9_trace_work_end(const Vp9Trace* t, const Movie* movie, u32 frame, const u8* stream, u32 size,
                        int visible);
void vp9_trace_picture(const Movie* movie, u32 frame);
#endif
