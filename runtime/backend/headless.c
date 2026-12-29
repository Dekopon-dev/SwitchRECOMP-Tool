/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* no window and no gpu. the images that the cpu makes are kept to save them. for tests on machines without a
 * screen */
#include "common.h"
#include "fnv.h"

static struct {
  PMutex lock;
  u32* pixels;
  int width, height;
  int save_every, saved;
} g_image;

void backend_ini(const char* key, const char* value) {
  if (!strcmp(key, "shot_every"))
    g_image.save_every = atoi(value);
  else
    unattended_option(key, value);
}

int video_has_gl(void) {
  return 0;
}

void video_init(const char* title) {
  (void)title;
  pm_init(&g_image.lock);
  unattended_start();
}

static void save_ppm(const char* path) {
  FILE* f = g_image.pixels ? fopen(path, "wb") : NULL;
  if (!f)
    return;
  fprintf(f, "P6\n%d %d\n255\n", g_image.width, g_image.height);
  for (int i = 0; i < g_image.width * g_image.height; i++)
    fwrite(&g_image.pixels[i], 1, 3, f); /* r, g and b without the alpha */
  fclose(f);
}

void video_present_rgba(const u32* pixels, int width, int height, int stride) {
  pm_lock(&g_image.lock);
  if (g_image.width != width || g_image.height != height) {
    free(g_image.pixels);
    g_image.pixels = malloc((size_t)width * height * sizeof *pixels);
    g_image.width = width;
    g_image.height = height;
  }
  for (int y = 0; y < height; y++)
    memcpy(g_image.pixels + (size_t)y * width, pixels + (size_t)y * stride, (size_t)width * sizeof *pixels);
  if (g_image.save_every && unattended_screenshot() && g_frames % g_image.save_every == 0) {
    char path[1100];
    snprintf(path, sizeof path, "%s_%04d.ppm", unattended_screenshot(), g_image.saved++);
    save_ppm(path);
  }
  pm_unlock(&g_image.lock);
}

void video_poll(void) {
  g_pad.buttons = unattended_buttons();
}

static u64 image_hash(void) {
  u64 hash = FNV1A_SHORT_BASIS;
  for (int i = 0; g_image.pixels && i < g_image.width * g_image.height; i++)
    hash = (hash ^ g_image.pixels[i]) * FNV1A_PRIME;
  return hash;
}

void frontend_frame(void) {
  if (!unattended_is_over())
    return;
  pm_lock(&g_image.lock);
  if (unattended_screenshot()) {
    char path[1100];
    snprintf(path, sizeof path, "%s.ppm", unattended_screenshot());
    save_ppm(path);
  }
  fprintf(stderr, "\nframes=%d hash=%016llx %dx%d\n", g_frames, (unsigned long long)image_hash(),
          g_image.width, g_image.height);
  pm_unlock(&g_image.lock);
  hints_save();
  fflush(NULL);
  _exit(0);
}

#if defined(_WIN32)
void win_fatal_box(const char* text) {
  MessageBoxA(NULL, text, "SwitchRecomp", MB_OK | MB_ICONERROR);
}
#endif
