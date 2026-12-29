/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ actions */

static void launch_game(const Game* g) {
  char exe[MAX_PATH], dir[MAX_PATH];
  game_file(exe, sizeof exe, g, EXE_SUFFIX);
  snprintf(dir, sizeof dir, "%s", g->dir);
#ifdef _WIN32
  ShellExecuteA(NULL, "open", exe, NULL, dir, SW_SHOWNORMAL);
#else
  px_open(exe, dir);
#endif
}

static void open_folder(const Game* g) {
#ifndef _WIN32
  CreateDirectoryA(app.games_dir, NULL);
  px_open(g ? g->dir : app.games_dir, NULL);
  return;
#else
  if (g) {
    char exe[MAX_PATH], args[MAX_PATH + 16];
    game_file(exe, sizeof exe, g, EXE_SUFFIX);
    snprintf(args, sizeof args, "/select,\"%s\"", exe);
    ShellExecuteA(NULL, "open", "explorer.exe", args, NULL, SW_SHOWNORMAL);
  } else {
    CreateDirectoryA(app.games_dir, NULL);
    ShellExecuteA(NULL, "open", app.games_dir, NULL, NULL, SW_SHOWNORMAL);
  }
#endif
}

/* the runtime is the exe and the game code is the dll next to it, so a new runtime only needs the exe copied
 */
static int update_game(Game* g) {
  char exe[MAX_PATH], rt[MAX_PATH];
  game_file(exe, sizeof exe, g, EXE_SUFFIX);
  runtime_path(rt, sizeof rt);
  if (g->up_to_date)
    return 1;
  if (!CopyFileA(rt, exe, FALSE))
    return 0;
  g->up_to_date = 1;
  return 1;
}

static int pick_file(char* out, const char* title) {
#ifndef _WIN32
  return px_dialog(out, MAX_PATH, title, 0,
                   "--file-filter='Pictures | *.jpg *.jpeg *.png *.bmp *.dat' --file-filter='All files | *'",
                   "'*.jpg *.jpeg *.png *.bmp *.dat|Pictures'") > 0;
#else
  OPENFILENAMEA of;
  memset(&of, 0, sizeof of);
  out[0] = 0;
  of.lStructSize = sizeof of;
  of.lpstrFilter = "Pictures (jpg, png, bmp)\0*.jpg;*.jpeg;*.png;*.bmp;*.dat\0All files\0*.*\0";
  of.lpstrFile = out;
  of.nMaxFile = MAX_PATH;
  of.lpstrTitle = title;
  of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  return GetOpenFileNameA(&of) && out[0];
#endif
}

/* the picked picture becomes <name>_data\icon.png, square 256x256 (cropped to the middle). the game's own
   icon is kept as icon_original.* */
static int set_custom_icon(Game* g, const char* file) {
  SDL_Surface* s = IMG_Load(file);
  if (!s)
    return 0;
  SDL_Surface* c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ABGR8888, 0);
  SDL_FreeSurface(s);
  if (!c)
    return 0;
  int side = c->w < c->h ? c->w : c->h;
  SDL_Rect src = { (c->w - side) / 2, (c->h - side) / 2, side, side };
  SDL_Surface* d = SDL_CreateRGBSurfaceWithFormat(0, 256, 256, 32, SDL_PIXELFORMAT_ABGR8888);
  SDL_SetSurfaceBlendMode(c, SDL_BLENDMODE_NONE);
  SDL_BlitScaled(c, &src, d, NULL);
  SDL_FreeSurface(c);
  char dir[MAX_PATH], p[MAX_PATH], o[MAX_PATH];
  game_file(dir, sizeof dir, g, "_data");
  CreateDirectoryA(dir, NULL);
  static const char* const ext[] = { "jpg", "png" };
  for (int i = 0; i < 2; i++) {
    snprintf(p, sizeof p, "%s\\icon.%s", dir, ext[i]);
    snprintf(o, sizeof o, "%s\\icon_original.%s", dir, ext[i]);
    if (file_exists(p) && !file_exists(o))
      MoveFileA(p, o);
    else if (file_exists(p))
      DeleteFileA(p);
  }
  snprintf(p, sizeof p, "%s\\icon.png", dir);
  int ok = IMG_SavePNG(d, p) == 0;
  SDL_FreeSurface(d);
  snprintf(o, sizeof o, "%s\\icon_custom", dir);
  FILE* f = fopen(o, "w");
  if (f)
    fclose(f);
  return ok;
}

/* back to the game's own icon */
static void restore_icon(Game* g) {
  char dir[MAX_PATH], p[MAX_PATH], o[MAX_PATH];
  game_file(dir, sizeof dir, g, "_data");
  snprintf(p, sizeof p, "%s\\icon.png", dir);
  DeleteFileA(p);
  snprintf(p, sizeof p, "%s\\icon_custom", dir);
  DeleteFileA(p);
  static const char* const ext[] = { "jpg", "png" };
  for (int i = 0; i < 2; i++) {
    snprintf(o, sizeof o, "%s\\icon_original.%s", dir, ext[i]);
    snprintf(p, sizeof p, "%s\\icon.%s", dir, ext[i]);
    if (file_exists(o))
      MoveFileA(o, p);
  }
}

static int pick_folder(char* out, const char* title) {
#ifndef _WIN32
  return px_dialog(out, MAX_PATH, title, 1, "", "") > 0;
#else
  BROWSEINFOA bi;
  memset(&bi, 0, sizeof bi);
  bi.lpszTitle = title;
  bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  PIDLIST_ABSOLUTE id = SHBrowseForFolderA(&bi);
  if (!id)
    return 0;
  int ok = SHGetPathFromIDListA(id, out);
  CoTaskMemFree(id);
  return ok && out[0];
#endif
}
