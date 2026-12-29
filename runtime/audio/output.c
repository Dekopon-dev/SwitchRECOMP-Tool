/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* sound output: a queue, a worker that plays it on the pc's clock, and the device (waveOut on windows, SDL2
   on linux). the worker keeps bursts of rendering or a slow game from changing what gets heard */
#include "audio.h"
#include "limiter.h"
#include "output_queue.h"
#include "rec.h"
#if defined(_WIN32)
#include <mmsystem.h>
#else
#include <dlfcn.h>
#endif

#define FRAME_BYTES (2 * sizeof(i16))
#define QUEUE_FRAMES SWR_AUDIO_RATE /* 1 s */
#define MS_NS 1000000
#define DEVICE_RETRY_NS (5 * MS_NS)
#define MAX_LATE_NS (20 * MS_NS)
#define WORKER_STACK (256 * 1024)

int g_opt_audio_slowdown = 1;
static PMutex g_device_lock, g_queue_lock;
static int g_device_ready, g_stop, g_worker_running;
static OutputQueue g_queue;

static int is_stopping(void) {
  return __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) || g_quit;
}

/* ============================================================ device */
/* device_buffer waits for room and gives a packet to fill, NULL when the output is stopping */
#if defined(_WIN32)
#define DEVICE_PACKETS 16
static HWAVEOUT g_device;
static WAVEHDR g_headers[DEVICE_PACKETS];
static i16 g_packets[DEVICE_PACKETS][SWR_AUDIO_FRAMES * 2];
static unsigned g_next_packet;

static void device_close(void) {
  if (!g_device)
    return;
  waveOutReset(g_device);
  for (int i = 0; i < DEVICE_PACKETS; i++)
    waveOutUnprepareHeader(g_device, &g_headers[i], sizeof g_headers[i]);
  waveOutClose(g_device);
  g_device = NULL;
}

static int device_open(void) {
  WAVEFORMATEX format = {
    .wFormatTag = WAVE_FORMAT_PCM,
    .nChannels = 2,
    .nSamplesPerSec = SWR_AUDIO_RATE,
    .wBitsPerSample = 16,
    .nBlockAlign = FRAME_BYTES,
    .nAvgBytesPerSec = SWR_AUDIO_RATE * FRAME_BYTES,
  };
  MMRESULT r = waveOutOpen(&g_device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
  if (r != MMSYSERR_NOERROR) {
    WARN("audio: waveOutOpen failed (%u), keeping audio timing without output\n", (unsigned)r);
    return 0;
  }
  for (int i = 0; i < DEVICE_PACKETS; i++) {
    g_headers[i] = (WAVEHDR){ .lpData = (LPSTR)g_packets[i], .dwBufferLength = sizeof g_packets[i] };
    if (waveOutPrepareHeader(g_device, &g_headers[i], sizeof g_headers[i]) != MMSYSERR_NOERROR) {
      device_close();
      return 0;
    }
  }
  LOG("audio: Windows waveOut, 48000 Hz stereo PCM16 enabled\n");
  return 1;
}

static i16* device_buffer(void) {
  const WAVEHDR* h = &g_headers[g_next_packet];
  while ((h->dwFlags & WHDR_INQUEUE) && !(h->dwFlags & WHDR_DONE) && !is_stopping())
    plat_sleep_ns(MS_NS);
  return is_stopping() ? NULL : g_packets[g_next_packet];
}

static void device_play(i16* packet, unsigned frames) {
  (void)packet;
  WAVEHDR* h = &g_headers[g_next_packet];
  h->dwBufferLength = frames * FRAME_BYTES;
  int warned = 0;
  MMRESULT r;
  while ((r = waveOutWrite(g_device, h, sizeof *h)) != MMSYSERR_NOERROR) {
    if (is_stopping())
      return;
    if (!warned++)
      WARN("audio: device write error %u, retaining packet until the device accepts it\n", (unsigned)r);
    plat_sleep_ns(DEVICE_RETRY_NS);
  }
  g_next_packet = (g_next_packet + 1) % DEVICE_PACKETS;
}
#else
/* SDL2 is optional and gets loaded at run time, so its names are here instead of coming from its headers */
#define SDL_INIT_AUDIO 0x10u
#define AUDIO_S16LSB 0x8010
#define SDL_BUFFER_FRAMES 1024
#define MAX_DEVICE_QUEUE (SWR_AUDIO_RATE / 20 * FRAME_BYTES) /* 50 ms */

typedef struct {
  int freq;
  u16 format;
  u8 channels, silence;
  u16 samples, padding;
  u32 size;
  void (*callback)(void*, u8*, int);
  void* userdata;
} SDL_AudioSpec;

static u32 g_device;
static struct {
  int (*InitSubSystem)(u32 flags);
  u32 (*OpenAudioDevice)(const char* device, int is_capture, const SDL_AudioSpec* want, SDL_AudioSpec* got,
                         int allowed_changes);
  void (*PauseAudioDevice)(u32 device, int pause_on);
  int (*QueueAudio)(u32 device, const void* data, u32 bytes);
  u32 (*GetQueuedAudioSize)(u32 device);
  void (*CloseAudioDevice)(u32 device);
  const char* (*GetError)(void);
} sdl;

static int load_sdl(void) {
  void* lib = dlopen("libSDL2-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
  if (!lib)
    lib = dlopen("libSDL2.so", RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    WARN("audio: SDL2 not available\n");
    return 0;
  }
#define LOAD(name) ((*(void**)& sdl.name = dlsym(lib, "SDL_" #name)) != NULL)
  return LOAD(InitSubSystem) && LOAD(OpenAudioDevice) && LOAD(PauseAudioDevice) && LOAD(QueueAudio) &&
         LOAD(GetQueuedAudioSize) && LOAD(CloseAudioDevice) && LOAD(GetError);
#undef LOAD
}

static void device_close(void) {
  if (g_device)
    sdl.CloseAudioDevice(g_device);
  g_device = 0;
}

static int device_open(void) {
  if (!load_sdl())
    return 0;
  SDL_AudioSpec want = {
    .freq = SWR_AUDIO_RATE, .format = AUDIO_S16LSB, .channels = 2, .samples = SDL_BUFFER_FRAMES
  };
  if (!sdl.InitSubSystem(SDL_INIT_AUDIO))
    g_device = sdl.OpenAudioDevice(NULL, 0, &want, NULL, 0);
  if (!g_device) {
    WARN("audio: SDL2 output failed: %s\n", sdl.GetError());
    return 0;
  }
  sdl.PauseAudioDevice(g_device, 0);
  LOG("audio: SDL2, 48000 Hz stereo PCM16 enabled\n");
  return 1;
}

static i16* device_buffer(void) {
  static i16 packet[SWR_AUDIO_FRAMES * 2]; /* g_device_lock is held until SDL has its copy */
  while (sdl.GetQueuedAudioSize(g_device) > MAX_DEVICE_QUEUE && !is_stopping())
    plat_sleep_ns(MS_NS);
  return is_stopping() ? NULL : packet;
}

static void device_play(i16* packet, unsigned frames) {
  while (sdl.QueueAudio(g_device, packet, frames * FRAME_BYTES) != 0 && !is_stopping())
    plat_sleep_ns(DEVICE_RETRY_NS);
}
#endif

/* ============================================================ playback */
static void to_pcm16(i16* out, const float* in, unsigned samples, float gain) {
  for (unsigned i = 0; i < samples; i++) {
    float x = in[i] * gain;
    x = !isfinite(x) ? 0 : x > 1 ? 1 : x < -1 ? -1 : x;
    out[i] = (i16)lrintf(x * INT16_MAX);
  }
}

static void play(const float* samples, unsigned frames) {
  static float gain = 1;
  pm_lock(&g_device_lock);
  i16* packet = g_device_ready ? device_buffer() : NULL;
  if (packet) {
    gain = limiter_gain(samples, frames, gain);
    to_pcm16(packet, samples, frames * 2, gain);
    device_play(packet, frames);
  }
  pm_unlock(&g_device_lock);
}

static void output_worker(void* unused) {
  (void)unused;
  u64 next = plat_ns();
  while (!is_stopping()) {
    u64 now = plat_ns();
    if (now < next) {
      u64 left = next - now;
      plat_sleep_ns((i64)(left > MS_NS ? MS_NS : left));
      continue;
    }
    float pcm[SWR_AUDIO_FRAMES * 2];
    pm_lock(&g_queue_lock);
    output_queue_render(&g_queue, pcm, SWR_AUDIO_FRAMES, g_opt_audio_slowdown);
    pm_unlock(&g_queue_lock);
    play(pcm, SWR_AUDIO_FRAMES);
    next += SWR_AUDIO_BLOCK_NS;
    /* after a stall it starts counting from now instead of playing everything late */
    now = plat_ns();
    if (now > next + MAX_LATE_NS)
      next = now;
  }
  __atomic_store_n(&g_worker_running, 0, __ATOMIC_RELEASE);
}

static void shutdown_output(void) {
  __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
  while (__atomic_load_n(&g_worker_running, __ATOMIC_ACQUIRE))
    plat_sleep_ns(MS_NS);
  pm_lock(&g_device_lock);
  device_close();
  pm_unlock(&g_device_lock);
  pm_lock(&g_queue_lock);
  output_queue_free(&g_queue);
  pm_unlock(&g_queue_lock);
}

static void start_worker(void) {
  __atomic_store_n(&g_worker_running, 1, __ATOMIC_RELEASE);
  if (!plat_thread(output_worker, NULL, WORKER_STACK)) {
    LOG("audio: lossless output queue, adaptive smooth slowdown enabled (F1)\n");
    return;
  }
  __atomic_store_n(&g_worker_running, 0, __ATOMIC_RELEASE);
  WARN("audio: output worker could not start, using synchronous playback\n");
}

void swr_audio_init(void) {
  pm_init(&g_device_lock);
  pm_init(&g_queue_lock);
  g_device_ready = device_open();
  if (g_device_ready && output_queue_init(&g_queue, QUEUE_FRAMES))
    start_worker();
  atexit(shutdown_output);
}

/* waits until everything is in the queue. sample_end is the game's time at the end of the packet */
void swr_audio_submit_at(const float* samples, unsigned frames, u64 sample_end) {
  if (!frames || frames > SWR_AUDIO_FRAMES || is_stopping())
    return;
#if defined(SWR_RECORD_AUDIO)
  /* a recording gets the samples as they are, on the game's timeline. only the speakers get the slowed down
     sound */
  rec_audio(samples, frames, sample_end);
#else
  (void)sample_end;
#endif
  if (!g_device_ready)
    return;
  if (!__atomic_load_n(&g_worker_running, __ATOMIC_ACQUIRE)) {
    play(samples, frames);
    return;
  }
  while (frames && !is_stopping()) {
    pm_lock(&g_queue_lock);
    unsigned taken = is_stopping() ? 0 : output_queue_push(&g_queue, samples, frames);
    pm_unlock(&g_queue_lock);
    samples += taken * 2;
    frames -= taken;
    if (frames)
      plat_sleep_ns(MS_NS);
  }
}
