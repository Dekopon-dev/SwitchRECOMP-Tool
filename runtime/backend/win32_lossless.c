/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* lossless_scaling=1 opens the Lossless Scaling app next to the game, if steam has it installed. the app
   captures the game's window by itself */
#include "win32.h"

#define STEAM_APP "\\steamapps\\common\\Lossless Scaling\\LosslessScaling.exe"

static int g_wanted;
static char g_path[1024]; /* lossless_path in the .ini */

int lossless_option(const char* key, const char* value) {
  if (!strcmp(key, "lossless_scaling"))
    g_wanted = atoi(value);
  else if (!strcmp(key, "lossless_path"))
    snprintf(g_path, sizeof g_path, "%s", value);
  else
    return 0;
  return 1;
}

static int is_file(const char* path) {
  DWORD attributes = GetFileAttributesA(path);
  return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

/* sets g_path when a steam library has the app */
static int find_in_library(const char* library) {
  char path[sizeof g_path];
  snprintf(path, sizeof path, "%s" STEAM_APP, library);
  for (char* p = path; *p; p++)
    if (*p == '/')
      *p = '\\';
  if (!is_file(path))
    return 0;
  strcpy(g_path, path);
  return 1;
}

/* a line of libraryfolders.vdf like "path"  "D:\\Games" */
static int read_library_path(char* line, char* path) {
  static const char key[] = "\"path\"";
  char* start = strstr(line, key);
  start = start ? strchr(start + sizeof key - 1, '"') : NULL;
  char* end = start ? strchr(start + 1, '"') : NULL;
  if (!end)
    return 0;
  for (char* p = start + 1; p < end; p++) {
    if (p[0] == '\\' && p[1] == '\\')
      p++;
    *path++ = *p;
  }
  *path = 0;
  return 1;
}

static int find_in_other_libraries(const char* steam) {
  char line[800], path[800];
  snprintf(path, sizeof path, "%s\\steamapps\\libraryfolders.vdf", steam);
  FILE* f = fopen(path, "r");
  int found = 0;
  while (f && !found && fgets(line, sizeof line, f))
    found = read_library_path(line, path) && find_in_library(path);
  if (f)
    fclose(f);
  return found;
}

static int find_app(void) {
  static const char default_steam[] = "C:\\Program Files (x86)\\Steam";
  char steam[600];
  DWORD size = sizeof steam;
  if (g_path[0] && is_file(g_path))
    return 1;
  if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", RRF_RT_ANY, NULL, steam,
                   &size) ||
      !steam[0])
    strcpy(steam, default_steam);
  return find_in_library(steam) || find_in_library(default_steam) ||
         find_in_library("C:\\Program Files\\Steam") || find_in_other_libraries(steam);
}

void lossless_start(void) {
  if (!g_wanted)
    return;
  if (FindWindowA(NULL, "Lossless Scaling")) {
    LOG("lossless scaling: already running\n");
    return;
  }
  if (!find_app()) {
    LOG("lossless scaling: not found (install it from Steam, or set "
        "lossless_path=C:\\...\\LosslessScaling.exe in the .ini)\n");
    return;
  }
  STARTUPINFOA startup = { .cb = sizeof startup,
                           .dwFlags = STARTF_USESHOWWINDOW,
                           .wShowWindow = SW_SHOWMINNOACTIVE };
  PROCESS_INFORMATION process;
  char folder[sizeof g_path];
  strcpy(folder, g_path);
  char* file = strrchr(folder, '\\');
  if (file)
    *file = 0;
  if (CreateProcessA(g_path, NULL, NULL, NULL, FALSE, 0, NULL, folder, &startup, &process)) {
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    LOG("lossless scaling: started (%s)\n", g_path);
  } else {
    LOG("lossless scaling: could not open %s (error %lu)\n", g_path, (unsigned long)GetLastError());
  }
  SetForegroundWindow(g_window);
}
