/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* SWR_TRACE_VP9 logs the slow jobs, SWR_VP9_JOB_CSV writes a line per job to a file and SWR_VP9_PIC_HASH a
   hash per decoded picture, to compare two settings of the decoder */
#include "vp9.h"
#include "fnv.h"

#define SLOW_NS 5000000ull
#define SLOW_LOGS 400
#define DELAY_MAX_MS 600000

int vp9_trace_on(void) {
  return getenv("SWR_TRACE_VP9") != NULL;
}

/* SWR_TRACE_VP9_DELAY_MS counts from the first job */
void vp9_trace_job_start(Vp9Trace* t) {
  static u64 first, delay;
  static u32 jobs;
  t->job = ++jobs;
  t->on = vp9_trace_on();
  t->start = t->on ? plat_ns() : 0;
  if (!t->on)
    return;
  if (!first) {
    const char* e = getenv("SWR_TRACE_VP9_DELAY_MS");
    int ms = e ? atoi(e) : 0;
    first = t->start;
    if (ms > 0 && ms <= DELAY_MAX_MS)
      delay = (u64)ms * 1000000;
  }
  if (t->start - first < delay)
    t->on = 0;
}

void vp9_trace_work_start(Vp9Trace* t, const Movie* movie) {
  Vp9Counters* c = &g_vp9_counters;
  c->reset = c->decode = c->copy = c->store = 0;
  t->before = *c;
  t->previous = movie->decoded;
  t->pictures = g_pictures_decoded;
  t->work_start = t->on ? plat_ns() : 0;
}

static void write_csv(const Vp9Trace* t, const Movie* movie, u32 frame, const u8* stream, u32 size,
                      int visible) {
  static int checked;
  static FILE* csv;
  if (!checked) {
    const char* name = getenv("SWR_VP9_JOB_CSV");
    checked = 1;
    csv = name && *name ? fopen(name, "w") : NULL;
    if (csv)
      fprintf(
          csv,
          "ns,job,path,previous,requested,bitstream_bytes,packet_bytes,full_match,visible,fed,elapsed_ms\n");
  }
  if (!csv)
    return;
  const MovieFrame* f = &movie->frames[frame];
  int full_match = stream && size == f->size && !memcmp(stream, movie->file + f->offset, size);
  u64 now = plat_ns();
  fprintf(csv, "%llu,%u,%s,%d,%u,%u,%u,%d,%d,%llu,%.6f\n", (unsigned long long)now, t->job, movie->path,
          t->previous, frame, size, f->size, full_match, visible,
          (unsigned long long)(g_vp9_counters.frames_decoded - t->before.frames_decoded),
          (double)(now - t->work_start) / 1e6);
  if (t->job % 60 == 0)
    fflush(csv);
}

void vp9_trace_work_end(const Vp9Trace* t, const Movie* movie, u32 frame, const u8* stream, u32 size,
                        int visible) {
  static u32 slow, fast;
  const Vp9Counters* c = &g_vp9_counters;
  write_csv(t, movie, frame, stream, size, visible);
  if (!t->on)
    return;
  u64 now = plat_ns(), work = now - t->work_start, job = now - t->start;
  if (job > SLOW_NS ? slow++ >= SLOW_LOGS : fast++ >= 4)
    return;
  LOG("vp9 work: %s previous=%d requested=%u decoded=%u fed=%llu cache_hit=%d cache_MB=%.1f elapsed=%.3f ms "
      "total_job=%.3f ms (decoder setup %.2f, decode %.2f, copy %.2f, cache store %.2f)\n",
      movie->path, t->previous, frame, g_pictures_decoded - t->pictures,
      (unsigned long long)(c->frames_decoded - t->before.frames_decoded),
      c->cache_hits != t->before.cache_hits, (double)c->cache_bytes / 1048576.0, (double)work / 1e6,
      (double)job / 1e6, (double)c->reset / 1e6, (double)c->decode / 1e6, (double)c->copy / 1e6,
      (double)c->store / 1e6);
}

void vp9_trace_picture(const Movie* movie, u32 frame) {
  static int checked;
  static FILE* out;
  if (!checked) {
    const char* name = getenv("SWR_VP9_PIC_HASH");
    checked = 1;
    out = name && *name ? fopen(name, "w") : NULL;
  }
  if (!out)
    return;
  u32 pixels = g_picture.width * g_picture.height;
  u64 hash = fnv1a(FNV1A_OFFSET_BASIS, g_picture.luma, pixels);
  hash = fnv1a(hash, g_picture.chroma, pixels / 2);
  fprintf(out, "%s,%u,%016llx\n", movie->path, frame, (unsigned long long)hash);
  fflush(out);
}
