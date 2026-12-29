/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the settings. every key of the .ini is a row of a table here: where its value goes, its default and the
   help that is written above it. the file is written again on each start, so new keys show up in it */
#include "app.h"
#include "ini_line.h"
#include <sys/stat.h>

#define AUTO (-1)

int g_opt_docked = 0, g_opt_lang = 1;
int g_opt_res = 1, g_opt_resdyn = 0, g_opt_drs = 0, g_opt_shadows = 1;
float g_opt_resf = 1.0f, g_opt_resmin = 0.6f;
int g_opt_fps = 1, g_opt_vsync = 0;
int g_opt_drv_excl = AUTO, g_opt_shader_thread = 1, g_opt_shader_proc = AUTO, g_opt_cmp_low = 1;
int g_opt_null_trap;
u32 g_loop_limit = 16384;
int g_opt_diag = 0, g_opt_prof = 0;
int g_opt_rec_smooth = 1, g_opt_rec_fps = 60;

#define RESOLUTION_MIN 0.25f
#define RESOLUTION_MAX 4.0f
#define RECORDING_FPS_MIN 15
#define RECORDING_FPS_MAX 60
#define LOOP_LIMIT_MIN 64

/* ============================================================ keys that need more than their number */
static float clamp_float(float v, float min, float max) {
  return v < min ? min : v > max ? max : v;
}

static void set_resolution(const char* v) {
  g_opt_resf = clamp_float((float)atof(v), RESOLUTION_MIN, RESOLUTION_MAX);
}

static void set_resolution_min(const char* v) {
  g_opt_resmin = clamp_float((float)atof(v), RESOLUTION_MIN, 1);
}

static void set_keyboard_text(const char* v) {
  snprintf(g_opt_swkbd, sizeof g_opt_swkbd, "%s", v);
}

/* 0 for no limit, 30, or 60 and up. below 60 the game would run slow, it does a step per image */
static void set_fps_limit(const char* v) {
  int fps = atoi(v);
  g_opt_fps = fps == 0 || fps == 30 || fps >= 60 ? fps : 60;
}

static void set_fps_target(const char* v) {
  int fps = atoi(v);
  g_opt_frame_skip = fps == 30 ? 1 : fps == 20 ? 2 : 0;
  if (fps == 120) {
    lsfg_ini("lsfg", "1");
    lsfg_ini("lsfg_multiplier", "2");
    lsfg_ini("lsfg_target", "120");
  }
}

static void set_recording_fps(const char* v) {
  int fps = atoi(v);
  g_opt_rec_fps = fps < RECORDING_FPS_MIN   ? RECORDING_FPS_MIN
                  : fps > RECORDING_FPS_MAX ? RECORDING_FPS_MAX
                                            : fps;
}

static void set_audio_slowdown(const char* v) {
  g_opt_audio_slowdown = atoi(v) != 0;
}

/* normally page 0 reads as zeros and a write there goes unnoticed. mario kart 8 wrote -1.0f through a NULL
   pointer at 0x98 and crashed much later, when it read it back. with this the crash is in the write, like on
   the console */
static void set_null_trap(const char* v) {
  g_opt_null_trap = atoi(v) == 1;
  if (g_opt_null_trap && g_mem)
    mem_trap_null();
}

static int number_or_auto(const char* v) {
  return strcmp(v, "auto") ? atoi(v) : AUTO;
}

static void set_driver_exclusive(const char* v) {
  g_opt_drv_excl = number_or_auto(v);
}

static void set_shader_process(const char* v) {
  g_opt_shader_proc = number_or_auto(v);
}

static void set_loop_limit(const char* v) {
  if (atoi(v) >= LOOP_LIMIT_MIN)
    g_loop_limit = (u32)atoi(v);
}

static void set_heap_max(const char* v) {
  g_heap_max = (u64)atoi(v) << 20;
}

/* ============================================================ the table */
typedef struct {
  const char* key;
  const char* value; /* the default one */
  const char*
      help; /* NULL for the end of a section and for the keys that aren't written unless they're there */
  int* number; /* where it goes */
  void (*set)(const char* value);
} Option;

typedef struct {
  const char* title;
  const Option* options;
} Section;

static const Option g_display[] = {
  { "docked", "0", "1 = TV mode (1920x1080 / 1600x900 games), 0 = handheld mode (1280x720)", &g_opt_docked },
  { "fullscreen", "1", "1 = start in fullscreen (F11 or Alt+Enter toggles it in game)" },
  { "language", "1",
    "Game language: 0 Japanese, 1 English (US), 2 French, 3 German, 4 Italian, 5 Spanish,\n"
    ";   6 Chinese, 7 Korean, 8 Dutch, 9 Portuguese, 10 Russian, 11 Taiwanese, 12 English (UK),\n"
    ";   13 French (Canada), 14 Spanish (Latin America)",
    &g_opt_lang },
  { "keyboard_text", "Player", "What the on-screen keyboard answers when a game asks for text (names...)",
    NULL, set_keyboard_text },
  { 0 },
};

static const Option g_controls[] = {
  { "mouse_right_stick", "0", "Right stick: 0 = IJKL, 1 = mouse (change with F1)" },
  { "mouse_sensitivity", "1.00",
    "Mouse sensitivity: F1 10%..500% goes from 5x to 1250x speed, on a curve so 100% stays close to before" },
  { "mouse_invert", "0", "Mouse inversion: 0 = normal, 1 = horizontal, 2 = vertical, 3 = both" },
  { 0 },
};

static const Option g_graphics[] = {
  { "resolution", "1", "Internal 3D resolution: 1 = native, 2 = double, 0.75 / 0.5 = faster (applies live)",
    NULL, set_resolution },
  { "dynamic_resolution", "0",
    "1 = lower the resolution automatically when the GPU can't keep up (down to dynamic_resolution_min)",
    &g_opt_resdyn },
  { "dynamic_resolution_min", "0.6", "Lowest internal resolution allowed by dynamic_resolution", NULL,
    set_resolution_min },
  { "game_dynamic_resolution", "0",
    "1 = let the game lower its own resolution like on the console (0 = always full resolution)",
    &g_opt_drs },
  { "shadows", "1", "0 = disable shadow maps (more FPS)", &g_opt_shadows },
  { "renderer", "opengl",
    "opengl, or vulkan_native = the Vulkan renderer (v190 test, Windows; F1 switches it and restarts the "
    "game)" },
  { 0 },
};

static const Option g_performance[] = {
  { "fps_target", "60",
    "Experimental: 30 or 20 = draw only every 2nd / 3rd frame, the game keeps its normal speed (less GPU "
    "work,\n"
    ";   effects updated on skipped frames can flicker). 120 = frame generation x2 (needs Lossless.dll, see "
    "lsfg). "
    "60 = normal",
    NULL, set_fps_target },
  { "fps_limit", "1",
    "1 = 60 FPS, 30 = cap displayed frames at 30 while the game keeps its 60 Hz update rate, 0 = unlimited. "
    "F4 toggles between 60 and unlimited",
    NULL, set_fps_limit },
  { "forced_vsync", "0", "1 = always wait for vsync (can lower FPS a lot on slow PCs)", &g_opt_vsync },
  { "null_trap", "0",
    "1 = a write through a NULL pointer stops the game with a precise log (diagnostics; 0 = normal)", NULL,
    set_null_trap },
  { "memory_gb", "0",
    "Memory the game sees: 0 = automatic (3.2 GB like the console, or what game_profiles.ini\n"
    ";   gives this game), 4 = console (3.2 GB), 6 or 8 = extended (like yuzu's extended memory layout)",
    &g_opt_mem_gb },
  { "driver_exclusive", "auto",
    "auto = on for intel on windows (its driver crashes when compiling and drawing at the same time),\n"
    ";   1 = always, 0 = never",
    NULL, set_driver_exclusive },
  { "shader_thread", "1",
    "1 = compile shaders on a separate thread (no freezes), 0 = on the GPU thread (short freezes;\n"
    ";   try it if the game crashes inside the video driver)",
    &g_opt_shader_thread },
  { "low_priority_shader_compiler", "1", "1 = compile shaders at low priority (less stutter on weak CPUs)",
    &g_opt_cmp_low },
  { 0 },
};

static const Option g_frame_generation[] = {
  { "lsfg", "1",
    "In-game frame generation (LSFG). Uses Lossless.dll from an installed Lossless Scaling\n"
    ";   (copy it into this folder or set lsfg_dll). Only generates frames when the game is below "
    "lsfg_target" },
  { "lsfg_target", "60", "Target FPS for frame generation" },
  { "lsfg_multiplier", "2", "2 = x2, 3 = x3, 4 = x4" },
  { "lsfg_flow", "0.5", "Flow scale: 1 = best quality, 0.5 = faster (recommended on integrated GPUs)" },
  { "lsfg_resolution", "720", "Resolution (height) used for frame generation" },
  { "lsfg_dll", "", "Path to Lossless.dll (empty = search automatically)" },
  { "lossless_scaling", "0",
    "1 = also launch the Lossless Scaling app with the game (not needed when using lsfg)" },
  { "lossless_path", "", "Path to LosslessScaling.exe (empty = search in Steam)" },
  { 0 },
};

static const Option g_audio[] = {
  { "audio_slowdown", "1",
    "1 = slow live audio smoothly when the PC cannot keep up; retain every queued sample (F1)", NULL,
    set_audio_slowdown },
  { 0 },
};

static const Option g_recordings[] = {
  { "smooth_recording", "1",
    "1 = F7 recordings are always smooth: the game runs in slow motion while recording\n"
    ";   if the PC can't keep up, but the exported video plays at normal speed with no stutter",
    &g_opt_rec_smooth },
  { "recording_fps", "60", "FPS of the exported video (constant)", NULL, set_recording_fps },
  { 0 },
};

static const Option g_debug[] = {
  { "log", "1", "Log detail: 1 = normal, 2 = everything (slow)", &g_verbose },
  { "diag", "0", "1 = automatic diagnostic dumps (F5 always works)", &g_opt_diag },
  { "profile", "0", "1 = write profile.txt every 10 seconds (CPU profiler)", &g_opt_prof },
  { 0 },
};

static const Option g_unlisted[] = {
  { "loop_limit", NULL, NULL, NULL, set_loop_limit }, /* see shader.c */
  { "shader_process", NULL, NULL, NULL, set_shader_process }, /* 1 compiles the shaders in another process */
  { "heap_max_mb", NULL, NULL, NULL, set_heap_max },
  { 0 },
};

static const Section g_sections[] = {
  { "Display", g_display },
  { "Controls", g_controls },
  { "Graphics", g_graphics },
  { "Performance", g_performance },
  { "Frame generation", g_frame_generation },
  { "Audio", g_audio },
  { "Recording", g_recordings },
  { "Debug", g_debug },
};

static const Option* find_in(const Option* o, const char* key) {
  for (; o->key; o++)
    if (!strcmp(o->key, key))
      return o;
  return NULL;
}

static const Option* find_listed(const char* key) {
  const Option* o = NULL;
  for (int i = 0; i < ARRAY_LEN(g_sections) && !o; i++)
    o = find_in(g_sections[i].options, key);
  return o;
}

/* some keys are only known by the window or by the frame generation, so those get everything */
static void apply(const char* key, const char* value) {
  const Option* o = find_listed(key);
  if (!o)
    o = find_in(g_unlisted, key);
  if (o && o->number)
    *o->number = atoi(value);
  if (o && o->set)
    o->set(value);
  lsfg_ini(key, value);
  backend_ini(key, value);
}

/* ============================================================ values of the file */
#define VALUES_MAX 128

static struct {
  char key[64], value[1024];
} g_values[VALUES_MAX]; /* also the ones that nothing here knows, to write them back */
static int g_count;

static void store(const char* key, const char* value) {
  int i = 0;
  while (i < g_count && strcmp(g_values[i].key, key))
    i++;
  if (i == VALUES_MAX)
    return;
  if (i == g_count) {
    g_count++;
    snprintf(g_values[i].key, sizeof g_values[i].key, "%s", key);
  }
  snprintf(g_values[i].value, sizeof g_values[i].value, "%s", value);
}

static const char* value_of(const Option* o) {
  for (int i = 0; i < g_count; i++)
    if (!strcmp(g_values[i].key, o->key))
      return g_values[i].value;
  return o->value;
}

/* the first versions had the keys in spanish */
static const char* current_name(const char* key) {
  static const char* const renamed[][2] = {
    { "modo_tv", "docked" },
    { "idioma", "language" },
    { "resolucion", "resolution" },
    { "resolucion_dinamica", "dynamic_resolution" },
    { "resolucion_minima", "dynamic_resolution_min" },
    { "resolucion_dinamica_del_juego", "game_dynamic_resolution" },
    { "sombras", "shadows" },
    { "perfil", "profile" },
    { "compilador_prioridad_baja", "low_priority_shader_compiler" },
    { "vsync_forzado", "forced_vsync" },
    { "grabacion_fluida", "smooth_recording" },
    { "grabacion_fps", "recording_fps" },
    { "lsfg_objetivo", "lsfg_target" },
    { "lsfg_multiplicador", "lsfg_multiplier" },
    { "lsfg_flujo", "lsfg_flow" },
    { "lsfg_resolucion", "lsfg_resolution" },
    { "lossless_ruta", "lossless_path" },
    { "controles", "touch_controls" },
    { "controles_opacidad", "touch_controls_opacity" },
  };
  for (int i = 0; i < ARRAY_LEN(renamed); i++)
    if (!strcmp(key, renamed[i][0]))
      return renamed[i][1];
  return key;
}

/* ============================================================ the file */
static char g_path[1400];
static u64 g_modified; /* when it was written last */
static volatile int g_dirty;

static u64 modified_time(const char* path) {
  struct stat st;
  return stat(path, &st) ? 0 : (u64)st.st_mtime;
}

void ini_load(const char* path) {
  char line[1200];
  FILE* f = fopen(path, "r");
  if (!f)
    return;
  while (fgets(line, sizeof line, f)) {
    char *key = ini_trim(line), *value;
    if (!ini_split(key, &value) || !strcmp(key, "vsync")) /* an option that's gone */
      continue;
    store(current_name(key), value);
    apply(current_name(key), value);
  }
  fclose(f);
}

static void write_values(FILE* f) {
  fprintf(f,
          "; =====================================================================\n"
          ";  %s - SwitchRecomp settings\n"
          ";  Edit a value and save: most settings apply live while the game runs\n"
          ";  (docked, language, fullscreen and frame generation apply on restart).\n"
          ";  Keys in game: F1 help, F3 screenshot, F4 FPS limit, F5 trace,\n"
          ";  F7 record video, F8 full-res screenshot, F11 fullscreen.\n"
          "; =====================================================================\n",
          g_mod && g_mod->title ? g_mod->title : g_exename);
  for (int i = 0; i < ARRAY_LEN(g_sections); i++) {
    fprintf(f, "\n[%s]\n", g_sections[i].title);
    for (const Option* o = g_sections[i].options; o->key; o++)
      fprintf(f, "; %s\n%s=%s\n", o->help, o->key, value_of(o));
  }
  const char* title = "\n[Other]\n";
  for (int i = 0; i < g_count; i++)
    if (!find_listed(g_values[i].key)) {
      fprintf(f, "%s%s=%s\n", title, g_values[i].key, g_values[i].value);
      title = "";
    }
}

/* through another file, so a crash halfway doesn't lose the settings */
void ini_write(void) {
  char temporary[1450];
  snprintf(temporary, sizeof temporary, "%s.tmp", g_path);
  FILE* f = g_path[0] ? fopen(temporary, "w") : NULL;
  if (!f)
    return;
  write_values(f);
  fclose(f);
  remove(g_path);
  if (rename(temporary, g_path)) {
    remove(temporary);
    return;
  }
  g_modified = modified_time(g_path);
}

/* --key=value on the command line works for the window's keys and for these two. it isn't saved */
void options_read_argument(const char* argument) {
  char key[256], *value;
  if (strncmp(argument, "--", 2))
    return;
  snprintf(key, sizeof key, "%s", argument + 2);
  value = strchr(key, '=');
  if (!value)
    return;
  *value++ = 0;
  backend_ini(key, value);
  if (!strcmp(key, "docked"))
    g_opt_docked = atoi(value);
  else if (!strcmp(key, "fps_limit"))
    set_fps_limit(value);
}

void ini_set(const char* key, const char* value) {
  store(key, value);
  g_dirty = 1;
}

void ini_open(const char* path) {
  snprintf(g_path, sizeof g_path, "%s", path);
  ini_load(path);
  ini_write();
}

void ini_poll(void) {
  if (!g_path[0])
    return;
  if (g_dirty) {
    g_dirty = 0;
    ini_write();
    return;
  }
  u64 modified = modified_time(g_path);
  if (!modified || modified == g_modified)
    return;
  g_count = 0;
  ini_load(g_path);
  LOG("settings: %s reloaded\n", g_path);
  ini_write();
}
