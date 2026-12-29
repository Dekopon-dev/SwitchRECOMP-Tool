/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* what plays between the producer and the device: one continuous timeline, interpolated across the producer's
   packets. frames that don't fit stay with the producer, so nothing gets lost */
#ifndef SWR_OUTPUT_QUEUE_H
#define SWR_OUTPUT_QUEUE_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define QUEUE_RESERVE_FRAMES 4800 /* 100 ms. with less than this playback slows down */
#define QUEUE_PRIME_FRAMES 2400 /* 50 ms before the first sound */
#define QUEUE_FADE_FRAMES 240
#define QUEUE_MIN_RATE .02
#define QUEUE_RATE_SMOOTHING .0005

typedef struct {
  float* pcm;
  unsigned capacity, head, count; /* frames */
  unsigned waited; /* frames of silence while priming */
  int primed;
  double phase, rate; /* between previous and the first frame */
  float previous[2];
  float fade; /* 0 when it ran dry, 1 while it plays */
} OutputQueue;

static int output_queue_init(OutputQueue* q, unsigned capacity) {
  memset(q, 0, sizeof *q);
  q->pcm = calloc((size_t)capacity * 2, sizeof(float));
  q->capacity = q->pcm ? capacity : 0;
  q->rate = 1;
  return q->pcm != NULL;
}

static void output_queue_free(OutputQueue* q) {
  free(q->pcm);
  memset(q, 0, sizeof *q);
}

/* returns how many frames fit */
static unsigned output_queue_push(OutputQueue* q, const float* pcm, unsigned frames) {
  unsigned room = q->capacity - q->count;
  if (frames > room)
    frames = room;
  for (unsigned i = 0; i < frames; i++) {
    float* at = &q->pcm[(q->head + q->count + i) % q->capacity * 2];
    for (unsigned ch = 0; ch < 2; ch++)
      at[ch] = isfinite(pcm[i * 2 + ch]) ? pcm[i * 2 + ch] : 0;
  }
  q->count += frames;
  return frames;
}

static void output_queue_pop(OutputQueue* q) {
  q->previous[0] = q->pcm[q->head * 2];
  q->previous[1] = q->pcm[q->head * 2 + 1];
  q->head = (q->head + 1) % q->capacity;
  q->count--;
}

/* a producer at half the real speed ends up played at about half speed. it never goes faster than normal to
   catch up */
static double output_queue_target_rate(const OutputQueue* q) {
  double rate = (double)q->count / QUEUE_RESERVE_FRAMES;
  return rate > 1 ? 1 : rate < QUEUE_MIN_RATE ? QUEUE_MIN_RATE : rate;
}

static int output_queue_prime(OutputQueue* q, double rate) {
  q->waited++;
  if (!q->count || (q->count < QUEUE_PRIME_FRAMES && q->waited < QUEUE_PRIME_FRAMES))
    return 0;
  output_queue_pop(q);
  q->primed = 1;
  q->fade = 1;
  q->rate = rate;
  return 1;
}

/* the last frame, on its way to silence when the producer stalls and back when it returns. the timeline stays
   where it was */
static void output_queue_hold(OutputQueue* q, float* out) {
  const float step = 1.f / QUEUE_FADE_FRAMES;
  if (q->count) {
    q->fade += step;
    if (q->fade > 1)
      q->fade = 1;
  }
  out[0] = q->previous[0] * q->fade;
  out[1] = q->previous[1] * q->fade;
  if (!q->count) {
    q->fade -= step;
    if (q->fade < 0)
      q->fade = 0;
  }
}

static void output_queue_advance(OutputQueue* q, float* out, double target) {
  const float* next = &q->pcm[q->head * 2];
  for (unsigned ch = 0; ch < 2; ch++)
    out[ch] = q->previous[ch] + (next[ch] - q->previous[ch]) * (float)q->phase;
  q->rate += (target - q->rate) * QUEUE_RATE_SMOOTHING;
  q->phase += q->rate;
  if (q->phase >= 1) {
    q->phase -= 1;
    output_queue_pop(q);
  }
}

static void output_queue_render(OutputQueue* q, float* out, unsigned frames, int slow_down) {
  double target = slow_down ? output_queue_target_rate(q) : 1;
  if (!slow_down)
    q->rate = 1;
  for (; frames; frames--, out += 2) {
    if (!q->primed && !output_queue_prime(q, target))
      out[0] = out[1] = 0;
    else if (!q->count || q->fade < 1)
      output_queue_hold(q, out);
    else
      output_queue_advance(q, out, target);
  }
}
#endif
