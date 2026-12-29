/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* settings: the .ini next to the exe, game_profiles.ini and the SWR_* variables */
#ifndef SWR_OPTIONS_H
#define SWR_OPTIONS_H
#include "cpu.h"

/* ============================================================ values, with their key in the .ini when it's
 * another */
/* display */
extern int g_opt_docked, g_opt_lang;
extern char g_opt_swkbd[64]; /* keyboard_text */
/* graphics */
extern int g_opt_res;
extern float g_opt_resf; /* resolution */
extern int g_opt_resdyn; /* dynamic_resolution */
extern float g_opt_resmin; /* dynamic_resolution_min */
extern int g_opt_drs; /* game_dynamic_resolution */
extern int g_opt_shadows;
/* performance */
extern int g_opt_fps; /* fps_limit */
extern int g_opt_frame_skip; /* from fps_target: 1 draws every 2nd frame, 2 every 3rd */
extern int g_opt_vsync; /* forced_vsync */
extern int g_opt_mem_gb;
extern int g_opt_drv_excl; /* driver_exclusive, -1 for auto */
extern int g_opt_shader_thread;
extern int g_opt_shader_proc; /* shader_process, -1 for auto */
extern int g_opt_cmp_low; /* low_priority_shader_compiler */
extern u32 g_loop_limit;
extern int g_opt_null_trap;
/* sound, recording, debug */
extern int g_opt_audio_slowdown;
extern int g_opt_rec_smooth, g_opt_rec_fps;
extern int g_opt_diag, g_opt_prof;
/* the vulkan renderer's, in snxvk_glue.c */
extern int g_opt_hdr, g_opt_aniso;

/* per game, from game_profiles.ini */
extern int g_profile_mem_gb, g_profile_vp9_frame_cache;

/* ============================================================ the .ini */
/* the other modules that read keys. backend_ini is in backend.h */
void lsfg_ini(const char* key, const char* value);
void ini_open(const char* path);
void ini_set(const char* key, const char* value); /* saves a setting changed inside the game */
void options_read_argument(const char* argument);
void ini_poll(void); /* reads the file again when somebody edited it */

/* the SWR_* variables that are set, in the log */
void swr_opts_report(void);
#endif
