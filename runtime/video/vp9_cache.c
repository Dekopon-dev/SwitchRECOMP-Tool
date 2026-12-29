/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* decoded pictures of the movies, for the games that show the same frames again and again. a cached one
   doesn't move the decoder, which needs the frames in order */
#include "vp9.h"

#define CACHE_LIMIT (256ull << 20)

Vp9Counters g_vp9_counters;
static u64 g_uses;

int vp9_cache_enabled(void) {
  return !getenv("SWR_NO_VP9_FRAME_CACHE") && (getenv("SWR_VP9_FRAME_CACHE") || g_profile_vp9_frame_cache);
}

static u32 picture_bytes(u32 width, u32 height) {
  return width * height + width * ((height + 1) / 2);
}

static void drop(Movie* movie, MovieFrame* f) {
  if (!f->cached.luma)
    return;
  movie->cached_count--;
  g_vp9_counters.cache_bytes -= picture_bytes(f->cached.width, f->cached.height);
  picture_free(&f->cached);
  f->last_use = 0;
}

/* the last picture that each movie showed stays */
static int drop_oldest(void) {
  MovieFrame* oldest = NULL;
  Movie* owner = NULL;
  for (Movie* m = g_movies; m < g_movies + MOVIES; m++)
    for (u32 i = 0; i < m->frame_count; i++) {
      MovieFrame* f = &m->frames[i];
      if (!f->cached.luma || (int)i == m->last_visible)
        continue;
      if (!oldest || f->last_use < oldest->last_use) {
        oldest = f;
        owner = m;
      }
    }
  if (oldest)
    drop(owner, oldest);
  return oldest != NULL;
}

void vp9_cache_store(Movie* movie, u32 frame, const Picture* picture) {
  MovieFrame* f = &movie->frames[frame];
  if (!vp9_cache_enabled() || !picture->luma || !picture->width || !picture->height)
    return;
  if (!f->cached.luma) {
    u32 bytes = picture_bytes(picture->width, picture->height);
    while (g_vp9_counters.cache_bytes + bytes > CACHE_LIMIT)
      if (!drop_oldest())
        return;
    if (!picture_copy(&f->cached, picture))
      return;
    g_vp9_counters.cache_bytes += bytes;
    movie->cached_count++;
  }
  f->last_use = ++g_uses;
}

int vp9_cache_restore(MovieFrame* f) {
  if (!f->cached.luma || !picture_copy(&g_picture, &f->cached))
    return 0;
  f->last_use = ++g_uses;
  g_vp9_counters.cache_hits++;
  return 1;
}

/* ============================================================ freeing on another thread */
/* a movie can hold 256 MB in small blocks and freeing them takes a while. SWR_ASYNC_VIDEO_FREE=1 leaves it to
   a thread, one movie at a time. its pictures count for the limit until they're really gone */
static struct {
  PMutex lock;
  PCond wake;
  int started; /* -1 when there's no thread */
  int busy;
  int has_work;
  Movie movie;
} g_retired;

static void retire_thread(void* unused) {
  (void)unused;
  for (;;) {
    pm_lock(&g_retired.lock);
    while (!g_retired.has_work)
      pc_wait(&g_retired.wake, &g_retired.lock, -1);
    Movie movie = g_retired.movie;
    g_retired.has_work = 0;
    pm_unlock(&g_retired.lock);
    for (u32 i = 0; i < movie.frame_count; i++) {
      Picture* p = &movie.frames[i].cached;
      u32 bytes = picture_bytes(p->width, p->height);
      if (!p->luma)
        continue;
      picture_free(p);
      video_lock();
      g_vp9_counters.cache_bytes -= bytes;
      video_unlock();
    }
    free(movie.frames);
    free(movie.file);
    pm_lock(&g_retired.lock);
    g_retired.busy = 0;
    pm_unlock(&g_retired.lock);
  }
}

static int retire(const Movie* movie) {
  if (getenv("SWR_NO_ASYNC_VIDEO_FREE") || !getenv("SWR_ASYNC_VIDEO_FREE") || !movie->cached_count)
    return 0;
  if (!g_retired.started) {
    pm_init(&g_retired.lock);
    pc_init(&g_retired.wake);
    g_retired.started = plat_thread(retire_thread, NULL, 256 * 1024) ? -1 : 1;
  }
  if (g_retired.started < 0)
    return 0;
  pm_lock(&g_retired.lock);
  int taken = !g_retired.busy;
  if (taken) {
    g_retired.movie = *movie;
    g_retired.busy = g_retired.has_work = 1;
    pc_signal(&g_retired.wake);
  }
  pm_unlock(&g_retired.lock);
  return taken;
}

void vp9_free_frames(Movie* movie) {
  if (retire(movie))
    return;
  for (u32 i = 0; i < movie->frame_count; i++)
    drop(movie, &movie->frames[i]);
  free(movie->frames);
  free(movie->file);
}
