/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* vp9 for nvdec, for the .webm movies that games keep in their RomFS. a job has a frame with its headers
   already parsed, and libvpx wants the original stream. so this remembers the .webm files that the game
   opened, looks for the frame that ends like the one in the job, and decodes that file. adapted from
   DaniSald/Metroid-Dread-Recomp runtime/vp9video.inc (AGPL-3.0) */
#include "vp9.h"
#include "fnv.h"
#include "nvdec.h"
#include "webm.h"

/* ============================================================ files the game opened */
#define RECENT_FILES 64

static const char* g_recent[RECENT_FILES]; /* the last one first */

void vp9_note_file(const char* path) {
  size_t length = path ? strlen(path) : 0;
  if (length < 5 || strcmp(path + length - 5, ".webm") || g_recent[0] == path)
    return;
  video_lock();
  int i = 0;
  while (i < RECENT_FILES - 1 && g_recent[i] && g_recent[i] != path)
    i++;
  memmove(&g_recent[1], &g_recent[0], i * sizeof *g_recent);
  g_recent[0] = path;
  video_unlock();
  if (vp9_trace_on())
    LOG("vp9 note: game opened %s\n", path);
}

/* ============================================================ movies in memory */
#define FILE_MIN 64
#define FILE_MAX (300l << 20)
#define TAIL_SIZE 24

Movie g_movies[MOVIES];
static u64 g_uses;

/* the last bytes are enough to tell the frames of a movie apart */
static u64 tail_hash(const u8* frame, u32 size) {
  u32 tail = size < TAIL_SIZE ? size : TAIL_SIZE;
  return fnv1a(FNV1A_OFFSET_BASIS, frame + size - tail, tail);
}

/* each movie has its own output surfaces. when a frame is too small to be recognized, the surface tells which
   movie it belongs to */
#define BINDINGS 64
static struct {
  u64 surface;
  Movie* movie;
} g_bindings[BINDINGS];

static void bind_surface(u64 surface, Movie* movie) {
  static u32 next;
  int i = 0;
  if (!surface)
    return;
  while (i < BINDINGS && g_bindings[i].surface != surface)
    i++;
  if (i == BINDINGS)
    i = (int)(next++ % BINDINGS);
  g_bindings[i].surface = surface;
  g_bindings[i].movie = movie;
}

static Movie* movie_of_surface(u64 surface) {
  for (int i = 0; surface && i < BINDINGS; i++)
    if (g_bindings[i].surface == surface)
      return g_bindings[i].movie;
  return NULL;
}

static void unbind_movie(const Movie* movie) {
  for (int i = 0; i < BINDINGS; i++)
    if (g_bindings[i].movie == movie) {
      g_bindings[i].surface = 0;
      g_bindings[i].movie = NULL;
    }
}

static void close_decoder(Movie* movie) {
  if (movie->has_decoder)
    vpx_codec_destroy(&movie->decoder);
  movie->has_decoder = 0;
}

/* a free slot, or the one of the movie that played longest ago */
static Movie* take_slot(void) {
  Movie* oldest = g_movies;
  for (Movie* m = g_movies; m < g_movies + MOVIES; m++) {
    if (!m->path)
      return m;
    if (m->last_use < oldest->last_use)
      oldest = m;
  }
  unbind_movie(oldest);
  close_decoder(oldest);
  vp9_free_frames(oldest);
  memset(oldest, 0, sizeof *oldest);
  return oldest;
}

static u8* read_whole_file(const char* path, u64* size) {
  u8* data = NULL;
  FILE* f = fopen(path, "rb");
  if (!f) {
    LOG("video: cannot open %s\n", path);
    return NULL;
  }
  fseek(f, 0, SEEK_END);
  long length = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (length >= FILE_MIN && length <= FILE_MAX)
    data = malloc((size_t)length);
  if (data && fread(data, 1, (size_t)length, f) != (size_t)length) {
    free(data);
    data = NULL;
  }
  fclose(f);
  *size = (u64)length;
  return data;
}

/* a file that can't be read stays there without frames, so it isn't opened again on every job */
static Movie* load_movie(const char* path) {
  u64 start = vp9_trace_on() ? plat_ns() : 0, size;
  Movie* movie = take_slot();
  movie->path = path;
  movie->position = movie->decoded = movie->last_visible = -1;
  movie->last_use = ++g_uses;
  movie->file = read_whole_file(path, &size);
  if (!movie->file)
    return movie;
  WebmIndex index = webm_index(movie->file, size);
  movie->frames = calloc(index.count ? index.count : 1, sizeof *movie->frames);
  movie->frame_count = movie->frames ? index.count : 0;
  for (u32 i = 0; i < movie->frame_count; i++) {
    MovieFrame* f = &movie->frames[i];
    f->offset = index.frames[i].offset;
    f->size = index.frames[i].size;
    f->tail_hash = tail_hash(movie->file + f->offset, f->size);
  }
  free(index.frames);
  LOG("video: VP9 file %s: %u frames indexed (track %u)\n", path, movie->frame_count, index.track);
  if (start)
    LOG("vp9 load: %s %.3f ms for %llu bytes\n", path, (double)(plat_ns() - start) / 1e6,
        (unsigned long long)size);
  return movie;
}

/* ============================================================ libvpx */
/* two threads. eight weren't faster on the movies tried, and some pictures came out different. row
   multithreading (VP9D_SET_ROW_MT) hung */
static int decoder_threads(void) {
  static int threads;
  if (!threads) {
    const char* e = getenv("SWR_VP9_THREADS");
    threads = e ? atoi(e) : 2;
    threads = threads < 1 ? 1 : threads > 16 ? 16 : threads;
  }
  return threads;
}

static int reset_decoder(Movie* movie) {
  u64 start = plat_ns();
  vpx_codec_dec_cfg_t config = { .threads = (unsigned)decoder_threads() };
  movie->decoded = movie->last_visible = -1;
  close_decoder(movie);
  movie->has_decoder = !vpx_codec_dec_init(&movie->decoder, vpx_codec_vp9_dx(), &config, 0);
  if (movie->has_decoder)
    LOG_FIRST(1, "video: VP9 decoder, %d threads\n", decoder_threads());
  else
    LOG_FIRST(3, "video: libvpx VP9 decoder could not be created\n");
  g_vp9_counters.reset += plat_ns() - start;
  return movie->has_decoder;
}

/* reads the start of the uncompressed header (VP9 bitstream specification, 6.2) */
static int is_key_frame(const u8* frame, u32 size) {
  if (!size || *frame >> 6 != 2) /* frame_marker */
    return 0;
  int bit = 5;
  int profile = (*frame >> bit & 1) | (*frame >> (bit - 1) & 1) << 1;
  bit = profile == 3 ? 2 : 3; /* a reserved bit goes first in that profile */
  int show_existing_frame = *frame >> bit & 1, frame_type = *frame >> (bit - 1) & 1;
  return !show_existing_frame && !frame_type;
}

static const vpx_image_t* decode_frame(Movie* movie, u32 frame) {
  const MovieFrame* f = &movie->frames[frame];
  u64 start = plat_ns();
  int error = vpx_codec_decode(&movie->decoder, movie->file + f->offset, f->size, NULL, 0);
  g_vp9_counters.decode += plat_ns() - start;
  g_vp9_counters.frames_decoded++;
  const vpx_image_t *image, *last = NULL;
  vpx_codec_iter_t i = NULL;
  while (!error && (image = vpx_codec_get_frame(&movie->decoder, &i)))
    last = image;
  return last;
}

static int keep_picture(const vpx_image_t* image) {
  u32 width = image->d_w, height = image->d_h;
  if (image->fmt != VPX_IMG_FMT_I420 || !picture_begin(width, height))
    return 0;
  for (u32 y = 0; y < height; y++)
    memcpy(g_picture.luma + (size_t)y * width,
           image->planes[VPX_PLANE_Y] + (size_t)y * image->stride[VPX_PLANE_Y], width);
  for (u32 y = 0; y < (height + 1) / 2; y++) {
    u8* out = g_picture.chroma + (size_t)y * width;
    const u8* u = image->planes[VPX_PLANE_U] + (size_t)y * image->stride[VPX_PLANE_U];
    const u8* v = image->planes[VPX_PLANE_V] + (size_t)y * image->stride[VPX_PLANE_V];
    for (u32 x = 0; x < width; x++)
      out[x] = x & 1 ? v[x / 2] : u[x / 2];
  }
  g_pictures_decoded++;
  return 1;
}

/* decodes one more frame. returns whether there's a picture */
static int advance(Movie* movie, u32 frame) {
  const vpx_image_t* image = decode_frame(movie, frame);
  if (image) {
    u64 start = plat_ns();
    int kept = keep_picture(image);
    u64 copied = plat_ns();
    g_vp9_counters.copy += copied - start;
    movie->last_visible = kept ? (int)frame : -1;
    if (kept) {
      vp9_cache_store(movie, frame, &g_picture);
      g_vp9_counters.store += plat_ns() - copied;
      vp9_trace_picture(movie, frame);
    }
    return 1;
  }
  /* a hidden frame shows the picture before it */
  if (movie->decoder.err == VPX_CODEC_OK && movie->last_visible >= 0)
    vp9_cache_store(movie, frame, &movie->frames[movie->last_visible].cached);
  return 0;
}

static u32 key_frame_before(const Movie* movie, u32 frame) {
  while (frame && !is_key_frame(movie->file + movie->frames[frame].offset, movie->frames[frame].size))
    frame--;
  return frame;
}

/* puts a frame in g_picture. going forward it decodes from where it was, and going back from the last key
   frame. returns 0 when the job shows nothing new */
static int show_frame(Movie* movie, u32 frame) {
  int wanted = (int)frame, visible = 0;
  int back = movie->decoded >= 0 && wanted <= movie->decoded;
  movie->last_use = ++g_uses;
  /* forward, the decoder keeps going even with the frame in the cache. it'd have more to catch up on later */
  if (vp9_cache_enabled() && (back || movie->cached_count == movie->frame_count) &&
      vp9_cache_restore(&movie->frames[frame])) {
    movie->position = wanted;
    return 1;
  }
  if (movie->has_decoder && movie->decoded == wanted)
    return 0;
  u32 next = (u32)movie->decoded + 1;
  if (!movie->has_decoder || movie->decoded < 0 || back) {
    next = key_frame_before(movie, frame);
    if (!reset_decoder(movie))
      return 0;
  }
  for (; next <= frame; next++)
    visible |= advance(movie, next);
  if (!visible && vp9_cache_enabled())
    visible = vp9_cache_restore(&movie->frames[frame]);
  movie->position = movie->decoded = wanted;
  return visible;
}

/* ============================================================ which frame is it */
#define STREAM_MAX (16u << 20)

typedef struct {
  Movie* movie; /* NULL when nothing is known about it */
  u32 frame;
  const u8* stream;
  u32 size;
} Match;

/* the frame with that hash closest to the one that comes next, -1 for none */
static int find_frame(const Movie* movie, u64 hash) {
  int best = -1, best_distance = 0;
  for (u32 i = 0; i < movie->frame_count; i++) {
    int distance = abs((int)i - (movie->position + 1));
    if (movie->frames[i].tail_hash == hash && (best < 0 || distance < best_distance)) {
      best = (int)i;
      best_distance = distance;
    }
  }
  return best;
}

static int match_movie(Match* match, Movie* movie, u64 hash) {
  int frame = movie && movie->path ? find_frame(movie, hash) : -1;
  if (frame < 0)
    return 0;
  match->movie = movie;
  match->frame = (u32)frame;
  return 1;
}

static int is_loaded(const char* path) {
  for (int i = 0; i < MOVIES; i++)
    if (g_movies[i].path == path)
      return 1;
  return 0;
}

/* loads the other files that the game opened, until one has the frame. a frame that isn't in any gets looked
 * for once */
static int match_new_movie(Match* match, u64 hash) {
  static u64 misses[256];
  static u32 miss_count;
  for (int i = 0; i < ARRAY_LEN(misses); i++)
    if (misses[i] == hash)
      return 0;
  for (int i = 0; i < RECENT_FILES && g_recent[i]; i++)
    if (!is_loaded(g_recent[i]) && match_movie(match, load_movie(g_recent[i]), hash))
      return 1;
  misses[miss_count++ % ARRAY_LEN(misses)] = hash;
  return 0;
}

static int match_stream(Match* match, u64 surface, const u8* stream, u32 size) {
  u64 hash = tail_hash(stream, size);
  int found = match_movie(match, movie_of_surface(surface), hash);
  for (int i = 0; i < MOVIES && !found; i++)
    found = match_movie(match, &g_movies[i], hash);
  if (!found && !match_new_movie(match, hash))
    return 0;
  match->stream = stream;
  match->size = size;
  return 1;
}

/* the size of the stream has another place in the setup of each codec. the one that worked last goes first */
static int match_job(Match* match, const Methods* m, const u8* setup, u64 surface) {
  static const u32 size_offsets[2] = { offsetof(NvdecVp9Pic, stream_len),
                                       offsetof(NvdecH264Pic, stream_len) };
  static int last_matched;
  int first = last_matched;
  for (int i = 0; i < 2; i++) {
    int which = first ^ i;
    u32 size;
    memcpy(&size, setup + size_offsets[which], sizeof size);
    if (size < TAIL_SIZE || size > STREAM_MAX)
      continue;
    const u8* stream = iova_pointer(method_address(m, NVDEC_SET_IN_BUF_BASE_OFFSET), size);
    if (stream && match_stream(match, surface, stream, size)) {
      last_matched = which;
      return 1;
    }
  }
  return 0;
}

/* a vp9 frame that isn't in any file is most likely a tiny one: it takes the next frame of the movie on that
 * surface */
static void guess_next_frame(Match* match, u64 surface) {
  Movie* movie = movie_of_surface(surface);
  if (!movie || !movie->path || !movie->frame_count)
    return;
  match->movie = movie;
  match->frame = movie->position + 1 < (int)movie->frame_count ? (u32)movie->position + 1 : 0;
}

/* ============================================================ jobs */
#define SETUP_SIZE 0x200

int vp9_decode(const Methods* m) {
  if (!g_recent[0])
    return 0;
  Vp9Trace trace;
  Match match = { 0 };
  u32 codec = method(m, NVDEC_SET_CONTROL_PARAMS) & NVDEC_SET_CONTROL_PARAMS_CODEC_TYPE_MASK;
  u64 surface = nvdec_output_surface(m);
  vp9_trace_job_start(&trace);
  const u8* setup = iova_pointer(method_address(m, NVDEC_SET_DRV_PIC_SETUP_OFFSET), SETUP_SIZE);
  if (!setup)
    return 0;
  if (!match_job(&match, m, setup, surface)) {
    if (codec != CODEC_VP9)
      return 0; /* h.264 */
    guess_next_frame(&match, surface);
  }
  LOG_FIRST(6, "video: NVDEC job %u codec %u: bitstream %u bytes -> %s frame %d\n", trace.job, codec,
            match.size, match.movie ? match.movie->path : "(no video)", match.movie ? (int)match.frame : -1);
  if (match.movie) {
    bind_surface(surface, match.movie);
    vp9_trace_work_start(&trace, match.movie);
    int visible = show_frame(match.movie, match.frame);
    surface_save(m, match.movie->path, match.frame, visible);
    vp9_trace_work_end(&trace, match.movie, match.frame, match.stream, match.size, visible);
  }
  u32 columns = (g_picture.width + 15) / 16, rows = (g_picture.height + 15) / 16;
  nvdec_write_status(m, g_picture.width ? columns * rows : 1, 0);
  if (trace.job % 120 == 0)
    LOG("video: %u NVDEC VP9 jobs so far, %u pictures decoded\n", trace.job, g_pictures_decoded);
  return 1;
}
