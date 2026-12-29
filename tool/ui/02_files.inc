/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ files */

#ifdef _WIN32
static int file_exists(const char* p) {
  return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}
#else
static int file_exists(const char* p) {
  return access(px(p), F_OK) == 0;
}
#endif

static void path_join(char* out, size_t n, const char* a, const char* b) {
  snprintf(out, n, "%s%s", a, b);
}

/* key=value .ini, comments with ';' or '#' */
static int ini_get(const char* file, const char* key, char* val, size_t n) {
  FILE* f = fopen(file, "r");
  val[0] = 0;
  if (!f)
    return 0;
  char line[1024];
  size_t kl = strlen(key);
  int found = 0;
  while (fgets(line, sizeof line, f)) {
    char* p = line;
    while (*p == ' ' || *p == '\t')
      p++;
    if (!strncmp(p, key, kl)) {
      char* q = p + kl;
      while (*q == ' ' || *q == '\t')
        q++;
      if (*q != '=')
        continue;
      q++;
      while (*q == ' ' || *q == '\t')
        q++;
      char* e = q + strcspn(q, "\r\n;");
      while (e > q && (e[-1] == ' ' || e[-1] == '\t'))
        e--;
      snprintf(val, n, "%.*s", (int)(e - q), q);
      found = 1;
    }
  }
  fclose(f);
  return found;
}

static void ini_set(const char* file, const char* key, const char* val) {
  FILE* f = fopen(file, "r");
  char* buf = NULL;
  size_t len = 0, cap = 0;
  int done = 0;
  char line[1024];
  size_t kl = strlen(key);
  if (f) {
    while (fgets(line, sizeof line, f)) {
      char* p = line;
      while (*p == ' ' || *p == '\t')
        p++;
      char out[1100];
      const char* w = line;
      if (!strncmp(p, key, kl)) {
        char* q = p + kl;
        while (*q == ' ' || *q == '\t')
          q++;
        if (*q == '=') {
          snprintf(out, sizeof out, "%s=%s\n", key, val);
          w = out;
          done = 1;
        }
      }
      size_t l = strlen(w);
      if (len + l + 1 > cap) {
        cap = (len + l + 1) * 2;
        buf = realloc(buf, cap);
      }
      memcpy(buf + len, w, l);
      len += l;
    }
    fclose(f);
  }
  if (!done) {
    if (len && buf[len - 1] != '\n') {
      if (len + 2 > cap) {
        cap = len + 64;
        buf = realloc(buf, cap);
      }
      buf[len++] = '\n';
    }
    snprintf(line, sizeof line, "%s=%s\n", key, val);
    size_t l = strlen(line);
    if (len + l + 1 > cap) {
      cap = len + l + 64;
      buf = realloc(buf, cap);
    }
    memcpy(buf + len, line, l);
    len += l;
  }
  f = fopen(file, "w");
  if (f) {
    fwrite(buf, 1, len, f);
    fclose(f);
  }
  free(buf);
}

static void tool_ini(char* out, size_t n) {
  path_join(out, n, app.here, "SwitchRecomp.ini");
}
static void runtime_path(char* out, size_t n) {
  path_join(out, n, app.here, RUNTIME_FILE);
}
static void game_file(char* out, size_t n, const Game* g, const char* suffix) {
  snprintf(out, n, "%s%s%s", g->dir, g->name, suffix);
}

static int same_file(const char* a, const char* b) {
  FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
  int same = fa && fb;
  if (same) {
    fseek(fa, 0, SEEK_END);
    fseek(fb, 0, SEEK_END);
    same = ftell(fa) == ftell(fb);
    fseek(fa, 0, SEEK_SET);
    fseek(fb, 0, SEEK_SET);
    static char x[65536], y[65536];
    while (same) {
      size_t n = fread(x, 1, sizeof x, fa), m = fread(y, 1, sizeof y, fb);
      if (n != m || memcmp(x, y, n))
        same = 0;
      if (!n)
        break;
    }
  }
  if (fa)
    fclose(fa);
  if (fb)
    fclose(fb);
  return same;
}

/* the English title in control.nacp, else the first one there is */
static void nacp_title(const char* path, char* out, size_t n) {
  FILE* f = fopen(path, "rb");
  if (!f)
    return;
  static char nacp[0x3000];
  size_t got = fread(nacp, 1, sizeof nacp, f);
  fclose(f);
  for (int i = 0; i < 16 && (size_t)(i + 1) * 0x300 <= got; i++) {
    const char* t = nacp + i * 0x300;
    if (t[0]) {
      snprintf(out, n, "%.*s", 0x200, t);
      return;
    }
  }
}

/* icon_*.dat in the control data are JPEGs; the English one first */
static int find_icon_in(const char* dir, int depth, char* out, size_t n) {
  static const char* const names[] = { "icon_AmericanEnglish.dat", "icon.jpg", "icon.png",
                                       "icon_BritishEnglish.dat", "icon_Japanese.dat" };
  char p[MAX_PATH];
  for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
    snprintf(p, sizeof p, "%s\\%s", dir, names[i]);
    if (file_exists(p)) {
      snprintf(out, n, "%s", p);
      return 1;
    }
  }
  snprintf(p, sizeof p, "%s\\icon_*.dat", dir);
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA(p, &fd);
  if (h != INVALID_HANDLE_VALUE) {
    snprintf(out, n, "%s\\%s", dir, fd.cFileName);
    FindClose(h);
    return 1;
  }
  if (depth <= 0)
    return 0;
  /* control/ and similar folders, not the big romfs */
  snprintf(p, sizeof p, "%s\\*", dir);
  h = FindFirstFileA(p, &fd);
  if (h == INVALID_HANDLE_VALUE)
    return 0;
  int found = 0;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.')
      continue;
    if (!_stricmp(fd.cFileName, "romfs") || !_stricmp(fd.cFileName, "exefs") ||
        !_stricmp(fd.cFileName, "save"))
      continue;
    char sub[MAX_PATH];
    snprintf(sub, sizeof sub, "%s\\%s", dir, fd.cFileName);
    found = find_icon_in(sub, depth - 1, out, n);
  } while (!found && FindNextFileA(h, &fd));
  FindClose(h);
  return found;
}

/* the game has no icon in <name>_data, so take one from the data folder or the dump and keep it as
   <name>_data\icon.jpg */
static void extract_icon(Game* g) {
  char have[MAX_PATH], p[MAX_PATH], dst[MAX_PATH];
  static const char* const known[] = { "_data\\icon.jpg", "_data\\icon.png" };
  for (int i = 0; i < 2; i++) {
    game_file(p, sizeof p, g, known[i]);
    if (file_exists(p))
      return;
  }
  game_file(p, sizeof p, g, "_data");
  int ok = find_icon_in(p, 2, have, sizeof have);
  if (!ok && g->src[0])
    ok = find_icon_in(g->src, 2, have, sizeof have);
  if (!ok)
    return;
  game_file(dst, sizeof dst, g, "_data\\icon.jpg");
  if (strlen(have) > 4 && !_stricmp(have + strlen(have) - 4, ".png"))
    game_file(dst, sizeof dst, g, "_data\\icon.png");
  CopyFileA(have, dst, TRUE);
}

static void load_game(Game* g, SDL_Renderer* r) {
  char p[MAX_PATH], rt[MAX_PATH];
  snprintf(g->title, sizeof g->title, "%s", g->name);
  game_file(p, sizeof p, g, "_data\\control.nacp");
  nacp_title(p, g->title, sizeof g->title);
  game_file(p, sizeof p, g, ".src");
  g->src[0] = 0;
  FILE* sf = fopen(p, "r");
  if (sf) {
    if (fgets(g->src, sizeof g->src, sf))
      g->src[strcspn(g->src, "\r\n")] = 0;
    fclose(sf);
  }
  extract_icon(g);
  game_file(p, sizeof p, g, "_data\\icon_original.jpg");
  g->custom_icon = file_exists(p);
  game_file(p, sizeof p, g, "_data\\icon_original.png");
  g->custom_icon |= file_exists(p);
  game_file(p, sizeof p, g, "_data\\icon_custom");
  g->custom_icon |= file_exists(p);
  static const char* const icons[] = { "_data\\icon.jpg", "_data\\icon.png",
                                       "_data\\icon_AmericanEnglish.dat", ".jpg", ".png" };
  g->icon = NULL;
  for (unsigned i = 0; i < sizeof icons / sizeof icons[0] && !g->icon; i++) {
    game_file(p, sizeof p, g, icons[i]);
    if (!file_exists(p))
      continue;
    SDL_Surface* s = IMG_Load(p);
    if (s) {
      g->icon = SDL_CreateTextureFromSurface(r, s);
      SDL_FreeSurface(s);
    }
  }
  game_file(p, sizeof p, g, EXE_SUFFIX);
  runtime_path(rt, sizeof rt);
  g->up_to_date = same_file(p, rt);
  /* the runtime says it in the first lines of the game's log */
  g->tcc = 0;
  game_file(p, sizeof p, g, ".log");
  FILE* f = fopen(p, "r");
  if (f) {
    char line[512];
    for (int i = 0; i < 4 && fgets(line, sizeof line, f); i++)
      if (strstr(line, "compiled with TCC"))
        g->tcc = 1;
    fclose(f);
  }
}

static void unload_games(void) {
  for (int i = 0; i < app.ngames; i++)
    if (app.games[i].icon)
      SDL_DestroyTexture(app.games[i].icon);
  app.ngames = 0;
}

static int game_cmp(const void* a, const void* b) {
  return _stricmp(((const Game*)a)->title, ((const Game*)b)->title);
}

/* games are <name>.exe + <name>_code.dll in the folder or any subfolder (one folder per game is fine) */
static void scan_dir(const char* dir, int depth, SDL_Renderer* r) {
  char pat[MAX_PATH];
  snprintf(pat, sizeof pat, "%s*", dir);
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA(pat, &fd);
  if (h == INVALID_HANDLE_VALUE)
    return;
  do {
    if (fd.cFileName[0] == '.')
      continue;
    size_t l = strlen(fd.cFileName);
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      /* not the games' own data and build folders */
      if (depth <= 0 ||
          (l > 5 && (!_stricmp(fd.cFileName + l - 5, "_data") ||
                     (l > 6 && !_stricmp(fd.cFileName + l - 6, "_build")))) ||
          !_stricmp(fd.cFileName, "shader_cache") || !_stricmp(fd.cFileName, "captures"))
        continue;
      char sub[MAX_PATH];
      snprintf(sub, sizeof sub, "%s%s\\", dir, fd.cFileName);
      scan_dir(sub, depth - 1, r);
      continue;
    }
    size_t cl = strlen(CODE_SUFFIX);
    if (l <= cl || _stricmp(fd.cFileName + l - cl, CODE_SUFFIX) || app.ngames >= MAX_GAMES)
      continue;
    Game* g = &app.games[app.ngames];
    memset(g, 0, sizeof *g);
    snprintf(g->name, sizeof g->name, "%.*s", (int)(l - cl), fd.cFileName);
    snprintf(g->dir, sizeof g->dir, "%s", dir);
    char exe[MAX_PATH];
    game_file(exe, sizeof exe, g, EXE_SUFFIX);
    if (!file_exists(exe))
      continue;
    load_game(g, r);
    app.ngames++;
  } while (FindNextFileA(h, &fd));
  FindClose(h);
}

static void load_games(SDL_Renderer* r) {
  unload_games();
  scan_dir(app.games_dir, 4, r);
  qsort(app.games, app.ngames, sizeof(Game), game_cmp);
}

static void read_version(void) {
  char p[MAX_PATH];
  path_join(p, sizeof p, app.here, "bin\\runtime_version.txt");
  snprintf(app.version, sizeof app.version, "?");
  FILE* f = fopen(p, "r");
  if (f) {
    if (fgets(app.version, sizeof app.version, f))
      app.version[strcspn(app.version, "\r\n")] = 0;
    fclose(f);
  }
}
