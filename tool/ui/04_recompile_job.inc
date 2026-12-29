/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ recompile job */

static struct {
#ifdef _WIN32
  HANDLE proc, pipe;
#else
  pid_t pid;
  int fd;
#endif
  SDL_Thread* reader;
  SDL_mutex* lock;
  char pending[8192];
  int npending;
  int running, finished, ok, cancelled;
  char lines[10][200];
  int nlines;
  char phase[200];
  float progress, shown;
  char src[MAX_PATH], made[128];
  char header[200];
  double t0;
} J;

static int SDLCALL job_reader(void* arg) {
  (void)arg;
  char buf[1024];
#ifdef _WIN32
  DWORD n;
  while (ReadFile(J.pipe, buf, sizeof buf, &n, NULL) && n) {
#else
  ssize_t n;
  while ((n = read(J.fd, buf, sizeof buf)) > 0) {
#endif
    SDL_LockMutex(J.lock);
    if (J.npending + (int)n < (int)sizeof J.pending) {
      memcpy(J.pending + J.npending, buf, n);
      J.npending += n;
    }
    SDL_UnlockMutex(J.lock);
  }
  return 0;
}

static int find_python(char* out, size_t n) {
#ifndef _WIN32
  /* the package's own python first, then the system's */
  char p[MAX_PATH];
  snprintf(p, sizeof p, "%spython/bin/python3", px(app.here));
  if (!access(p, X_OK)) {
    px_quote(out, n, p);
    return 1;
  }
  if (!system("command -v python3 >/dev/null 2>&1")) {
    snprintf(out, n, "python3");
    return 1;
  }
  return 0;
#else
  char p[MAX_PATH];
  snprintf(p, sizeof p, "%spython\\python.exe", app.here);
  if (file_exists(p)) {
    snprintf(out, n, "\"%s\"", p);
    return 1;
  }
  const char* c[] = { "py.exe", "python.exe", "python3.exe" };
  for (int i = 0; i < 3; i++)
    if (SearchPathA(NULL, c[i], NULL, MAX_PATH, p, NULL)) {
      snprintf(out, n, "%s%s", c[i], i == 0 ? " -3" : "");
      return 1;
    }
  return 0;
#endif
}

static void job_line(const char* s) {
  if (!s[0])
    return;
  if (J.nlines == 10) {
    memmove(J.lines, J.lines + 1, sizeof J.lines[0] * 9);
    J.nlines = 9;
  }
  snprintf(J.lines[J.nlines++], sizeof J.lines[0], "%s", s);
  int a, b;
  const char* d;
  /* what the recompiler prints, turned into a rough progress */
  if (strstr(s, "Analyzing the code")) {
    snprintf(J.phase, sizeof J.phase, "Analyzing the game code...");
    J.progress = 0.05f;
  } else if (strstr(s, "Translating ARM64 to C")) {
    snprintf(J.phase, sizeof J.phase, "Translating ARM64 to C...");
    J.progress = 0.10f;
  } else if (sscanf(s, " C generated: %d/%d", &a, &b) == 2 && b)
    J.progress = 0.10f + 0.25f * a / b;
  else if (strstr(s, "Copying romfs")) {
    snprintf(J.phase, sizeof J.phase, "Copying the game data...");
    J.progress = 0.36f;
  } else if (strstr(s, "Compiling with")) {
    snprintf(J.phase, sizeof J.phase, "Compiling to native code...");
    J.progress = 0.40f;
  } else if (sscanf(s, " compiled %d/%d", &a, &b) == 2 && b)
    J.progress = 0.40f + 0.55f * a / b;
  else if (strstr(s, "Linking")) {
    snprintf(J.phase, sizeof J.phase, "Linking...");
    J.progress = 0.96f;
  } else if ((d = strstr(s, "Done: ")) != NULL) {
    const char* base = strrchr(d, '\\');
    const char* b2 = strrchr(d, '/');
    if (!base || (b2 && b2 > base))
      base = b2;
    base = base ? base + 1 : d + 6;
    snprintf(J.made, sizeof J.made, "%s", base);
    char* dot = strrchr(J.made, '.');
    if (dot && !_stricmp(dot, ".exe"))
      *dot = 0;
    J.progress = 1;
  }
}

static int job_start(const char* src) {
  char py[MAX_PATH], cc[MAX_PATH], cmd[6144];
  memset(&J.pending, 0, sizeof J.pending);
  J.npending = 0;
  J.nlines = 0;
  J.progress = J.shown = 0;
  J.finished = J.ok = J.cancelled = 0;
  J.made[0] = 0;
  snprintf(J.src, sizeof J.src, "%s", src);
  const char* nm = strrchr(src, '\\');
  if (!nm || (strrchr(src, '/') && strrchr(src, '/') > nm))
    nm = strrchr(src, '/');
  snprintf(J.header, sizeof J.header, "Recompiling: %s", nm ? nm + 1 : src);
  snprintf(J.phase, sizeof J.phase, "Starting...");
  J.t0 = app.now;
  if (!find_python(py, sizeof py)) {
#ifdef _WIN32
    /* install.bat gets python (and GCC) into this folder, it opens in its own window */
    char ib[MAX_PATH];
    snprintf(ib, sizeof ib, "%sInstall.bat", app.here);
    if (file_exists(ib) && (INT_PTR)ShellExecuteA(NULL, "open", ib, NULL, app.here, SW_SHOWNORMAL) > 32)
      job_line("Python is not installed yet: Install.bat is downloading it (and GCC) in another window. "
               "Recompile again when it says All done.");
    else
      job_line("Python 3 was not found. Double-click Install.bat (needs internet) or install Python from "
               "python.org.");
#else
    job_line("Python 3 was not found. Double-click Install.sh (needs internet) or install python3 with the "
             "system package manager.");
#endif
    J.finished = 1;
    return 0;
  }
#ifndef _WIN32
  /* linux: the GCC that "Install GCC.sh" puts in gcc/, else the system's gcc (or clang). the game comes out
     as <name> + <name>_code.so */
  char lcc_own[MAX_PATH * 2];
  snprintf(cc, sizeof cc, "%sgcc/bin/x86_64-conda-linux-gnu-gcc", px(app.here));
  px_quote(lcc_own, sizeof lcc_own, cc);
  const char* lcc = !access(cc, X_OK)                             ? lcc_own
                    : !system("command -v gcc >/dev/null 2>&1")   ? "gcc"
                    : !system("command -v clang >/dev/null 2>&1") ? "clang"
                                                                  : NULL;
  /* no compiler at all: download GCC first (tool/get_deps.py, into gcc/) and then recompile, all in this job
   */
  char inst[MAX_PATH * 3] = "";
  if (!lcc) {
    char gp[MAX_PATH], qg[MAX_PATH * 2];
    snprintf(gp, sizeof gp, "%stool/get_deps.py", px(app.here));
    if (!access(gp, R_OK)) {
      px_quote(qg, sizeof qg, gp);
      snprintf(inst, sizeof inst, "%s -u -I %s gcc && ", py, qg);
      lcc = lcc_own;
      job_line("No C compiler found: downloading GCC first (only this time).");
    }
  }
  if (!lcc) {
    job_line("No C compiler found. Double-click Install.sh in the SwitchRecomp folder (needs internet), then "
             "Recompile.");
    J.finished = 1;
    return 0;
  }
  char qs[MAX_PATH * 2], qo[MAX_PATH * 2], qh[MAX_PATH * 2];
  char outdir[MAX_PATH];
  snprintf(outdir, sizeof outdir, "%s", px(app.games_dir));
  size_t ol = strlen(outdir);
  if (ol > 1 && outdir[ol - 1] == '/')
    outdir[ol - 1] = 0;
  px_quote(qs, sizeof qs, px(src));
  px_quote(qo, sizeof qo, outdir);
  char sp[MAX_PATH];
  snprintf(sp, sizeof sp, "%sswitchrecomp.py", px(app.here));
  px_quote(qh, sizeof qh, sp);
  snprintf(cmd, sizeof cmd, "%s%s -u %s %s --target linux --backend x11 --outdir %s --cc %s --jobs %d%s",
           inst, py, qh, qs, qo, lcc, px_nproc(), app.native ? " --native" : "");
  if (inst[0]) { /* px_spawn_pipe execs the command, so the && chain needs its own shell */
    char ch[sizeof cmd];
    px_quote(ch, sizeof ch, cmd);
    snprintf(cmd, sizeof cmd, "/bin/sh -c %s", ch);
  }
  if (!px_spawn_pipe(cmd, px(app.here), &J.pid, &J.fd)) {
    job_line("Could not start Python.");
    J.finished = 1;
    return 0;
  }
  J.running = 1;
  job_line(strcmp(lcc, "clang") ? "Compiler: GCC" : "Compiler: Clang");
  J.reader = SDL_CreateThread(job_reader, "reader", NULL);
  return 1;
#endif
#ifdef _WIN32
  int gcc = app.gcc;
  snprintf(cc, sizeof cc, "%sgcc\\Library\\bin\\x86_64-w64-mingw32-gcc.exe", app.here);
  if (gcc && !file_exists(cc)) {
    /* GCC is a separate download, building with TCC is better than not building at all */
    job_line("GCC is not installed: using TCC. Double-click Install.bat (needs internet) and use Recompile "
             "for a faster game.");
    gcc = 0;
  }
  if (!gcc)
    snprintf(cc, sizeof cc, "%stcc\\tcc.exe", app.here);
  if (!file_exists(cc)) {
    job_line("The bundled compiler is missing. Unzip the complete package.");
    J.finished = 1;
    return 0;
  }
  /* the compilers' DLLs */
  static char path[16384], np[17000];
  GetEnvironmentVariableA("PATH", path, sizeof path);
  snprintf(np, sizeof np, "%sgcc\\Library\\bin;%stcc;%s", app.here, app.here, path);
  SetEnvironmentVariableA("PATH", np);
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  /* --outdir must not end in a backslash: \" would escape the quote */
  char outdir[MAX_PATH];
  snprintf(outdir, sizeof outdir, "%s", app.games_dir);
  size_t ol = strlen(outdir);
  if (ol > 3 && outdir[ol - 1] == '\\')
    outdir[ol - 1] = 0;
  snprintf(cmd, sizeof cmd,
           "%s -u \"%sswitchrecomp.py\" \"%s\" --target win64 --outdir \"%s\" --cc \"%s\" --jobs %d%s", py,
           app.here, src, outdir, cc, (int)si.dwNumberOfProcessors, gcc && app.native ? " --native" : "");
  SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
  HANDLE rd, wr;
  CreatePipe(&rd, &wr, &sa, 0);
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOA st;
  memset(&st, 0, sizeof st);
  st.cb = sizeof st;
  st.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  st.hStdOutput = wr;
  st.hStdError = wr;
  st.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi;
  if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, app.here, &st, &pi)) {
    CloseHandle(rd);
    CloseHandle(wr);
    job_line("Could not start Python.");
    J.finished = 1;
    return 0;
  }
  CloseHandle(wr);
  CloseHandle(pi.hThread);
  J.proc = pi.hProcess;
  J.pipe = rd;
  J.running = 1;
  job_line(gcc ? "Compiler: GCC (takes longer, the game runs faster)"
               : "Compiler: TCC (fast to build, the game runs slower)");
  J.reader = SDL_CreateThread(job_reader, "reader", NULL);
  return 1;
#endif
}

static void job_poll(void) {
  if (!J.running)
    return;
  char local[8192];
  int n;
  SDL_LockMutex(J.lock);
  n = J.npending;
  memcpy(local, J.pending, n);
  J.npending = 0;
  SDL_UnlockMutex(J.lock);
  static char acc[1024];
  static int nacc;
  for (int i = 0; i < n; i++) {
    char ch = local[i];
    if (ch == '\r')
      continue;
    if (ch == '\n' || nacc == (int)sizeof acc - 1) {
      acc[nacc] = 0;
      job_line(acc);
      nacc = 0;
    } else
      acc[nacc++] = ch;
  }
#ifdef _WIN32
  if (WaitForSingleObject(J.proc, 0) == WAIT_OBJECT_0) {
#else
  int wst = 0;
  if (waitpid(J.pid, &wst, WNOHANG) == J.pid) {
#endif
    SDL_WaitThread(J.reader, NULL);
    /* whatever came after the last poll */
    SDL_LockMutex(J.lock);
    for (int i = 0; i < J.npending; i++) {
      char ch = J.pending[i];
      if (ch == '\r')
        continue;
      if (ch == '\n') {
        acc[nacc] = 0;
        job_line(acc);
        nacc = 0;
      } else if (nacc < (int)sizeof acc - 1)
        acc[nacc++] = ch;
    }
    J.npending = 0;
    SDL_UnlockMutex(J.lock);
    if (nacc) {
      acc[nacc] = 0;
      job_line(acc);
      nacc = 0;
    }
#ifdef _WIN32
    DWORD code = 1;
    GetExitCodeProcess(J.proc, &code);
    CloseHandle(J.proc);
    CloseHandle(J.pipe);
#else
    int code = WIFEXITED(wst) ? WEXITSTATUS(wst) : 1;
    close(J.fd);
#endif
    J.running = 0;
    J.finished = 1;
    J.ok = code == 0 && !J.cancelled && J.made[0];
    if (J.ok) {
      snprintf(J.phase, sizeof J.phase, "Done. The game is in the games folder.");
      /* remember the dump, for "Recompile" later */
      char p[MAX_PATH];
      snprintf(p, sizeof p, "%s%s.src", app.games_dir, J.made);
      FILE* f = fopen(p, "w");
      if (f) {
        fprintf(f, "%s\n", J.src);
        fclose(f);
      }
    } else if (J.cancelled)
      snprintf(J.phase, sizeof J.phase, "Cancelled.");
    else
      snprintf(J.phase, sizeof J.phase, "It did not work. The last lines below say why.");
  }
}

static void job_cancel(void) {
  if (!J.running)
    return;
  J.cancelled = 1;
#ifndef _WIN32
  kill(-J.pid, SIGTERM); /* its whole process group: python and the compilers */
  return;
#else
  /* python and the compilers it started */
  char cmd[64];
  snprintf(cmd, sizeof cmd, "taskkill /T /F /PID %lu", GetProcessId(J.proc));
  STARTUPINFOA st;
  memset(&st, 0, sizeof st);
  st.cb = sizeof st;
  PROCESS_INFORMATION pi;
  if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &st, &pi)) {
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
  } else
    TerminateProcess(J.proc, 1);
#endif
}
