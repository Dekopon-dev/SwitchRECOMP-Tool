# SwitchRecomp developer guide

SwitchRecomp is a static recompiler for Nintendo Switch games: AArch64 code becomes C (Python front end), GCC turns
that C into a native module, and a C runtime emulates Horizon OS (kernel, IPC, services) and the Maxwell GPU
(OpenGL 4.6, plus an optional Vulkan renderer on Windows). This guide covers building it, how the parts fit together, reading the logs and traces a game
writes, and the bugs that are still open.

The version is v190 (`SWR_RUNTIME_VERSION` in `runtime/main.c`) and changes are listed in `CHANGELOG_v190.txt`.
Emulators like yuzu or Eden are useful to understand the hardware, but GPL-2.0-only code can't go in here.
Python, GCC and SDL2 aren't shipped, `Install.bat` / `Install.sh` download them.

---

## 1. What to install

### Linux (Debian/Ubuntu package names)

```sh
sudo apt install build-essential gcc python3 \
    libsdl2-dev libx11-dev libgl-dev libegl-dev \
    mingw-w64 gcc-mingw-w64-x86-64-win32 \
    squashfs-tools p7zip-full zip imagemagick xdotool wine
```

- `gcc`, `python3`: the recompiler and the Linux runtime.
- `libsdl2-dev`, `libx11-dev`, `libgl-dev`: the Linux x11 runtime (audio uses SDL2).
- `x86_64-w64-mingw32-gcc` (the win32 thread model variant): cross-builds the Windows runtime and tool.
- `squashfs-tools`: builds the AppImage. `p7zip-full`: opens users' capture `.7z` files.
- `imagemagick`: converts the `.ppm` images in traces (`convert x.ppm x.png`, `montage`).
- `libegl-dev` and Mesa (llvmpipe): offscreen replay of captured shaders (section 5.4).
- `wine` (optional): runs the Windows build to check it starts.

### Windows

Run `Install.bat`. It downloads Python 3.14 (NuGet) and GCC (conda-forge) into the SwitchRecomp folder and checks
each download against its SHA-256. `tool/get_deps.py` holds the pinned URLs and hashes.

---

## 2. Building

All commands run from the `SwitchRecomp` folder.

```sh
# runtimes (one per target/backend)
python3 switchrecomp.py --build-runtime --target linux --backend x11      --cc gcc
python3 switchrecomp.py --build-runtime --target win64 --backend win32    --cc x86_64-w64-mingw32-gcc
python3 switchrecomp.py --build-runtime --target linux --backend headless --cc gcc
python3 switchrecomp.py --build-runtime --target win64 --backend headless --cc x86_64-w64-mingw32-gcc
# outputs: bin/runtime_linux_x11, bin/runtime_win64_win32.exe, bin/runtime_*_headless[.exe]

# the GUI tool (SwitchRecomp.exe / SwitchRecomp.bin)
tool/build_tool.sh SwitchRecomp.exe        # Windows tool, cross-built
tool/build_tool_linux.sh SwitchRecomp.bin  # Linux tool
```

A game folder holds `<Game>` (or `<Game>.exe`), which is a copy of the runtime, plus `<Game>_code.so` /
`<Game>_code.dll` (the recompiled game), `<Game>_data/`, `<Game>.ini` and `<Game>.log`. To test a runtime
change on a game, copy the new runtime over the game's executable and keep the same name. The tool's
"Update all games" does that for every game. Windows Explorer sometimes renames the copy; check the name.

Packaging (what the release has):
- Windows zip: the whole `SwitchRecomp` folder, without `gcc/`, `python/`, `games/*/*` and `__pycache__`.
- Linux tar.gz: the Linux package folder (`SwitchRecomp` launcher script + `SwitchRecomp.bin`, `lib/`, `bin/`).
- AppImage: the Linux package + `AppRun`, built with `mksquashfs -comp zstd` on top of an AppImage runtime.

Regression checks (builds, unit tests, homebrew GPU tests, games) are in REGRESSION.md.

---

## 3. Where things are

| Path | What it does |
| --- | --- |
| `switchrecomp.py`, `a64.py`, `codegen.py`, `brt.py`, `nxloader.py`, `tools_sym.py` | Recompiler: loads NSO/NRO, decodes AArch64 (`a64.py`), emits C (`codegen.py`), compiles the module |
| `runtime/main.c`, `app/`, `platform/` | Startup, `.ini` options, stall watchdog, and what depends on the OS (logs, crashes, threads) |
| `runtime/kernel/`, `services/`, `ipc.c` | Horizon kernel and SVCs, IPC, one file per HLE service. Command names in `ipc_cmds.h` |
| `runtime/nvdrv.c`, `host1x.c` | nvhost devices, syncpoints, GPFIFO submits, NVDEC/VIC |
| `runtime/gpu/` | GPU thread front end (pushbuffer, semaphores) and the Maxwell engines |
| `runtime/gpu_gl.c`, `gpu_gl/` | The OpenGL renderer: textures, render targets, draws, compute, traces, profiler |
| `runtime/shader.c`, `shader/` | Maxwell shader -> GLSL translator (`shader_to_glsl`) |
| `runtime/glq.c`, `glq_gen.c` | GL call queue: the GPU thread records GL calls, a GL thread runs them. Driver lock for Intel |
| `runtime/shader_proc.c` | Optional helper process that compiles shaders (Intel crash isolation) |
| `runtime/astc.c`, `bcn/` | Texture decoders |
| `runtime/audio/` | audren mixer, audout, output (waveOut / SDL2) |
| `runtime/backend/` | Window, input, F-key menus |
| `runtime/lsfg.c` | Lossless Scaling frame generation integration |
| `runtime/snxvk/`, `runtime/snxvk_glue.c` | Optional Vulkan renderer (ScarletNX's GPU front end, GPL-3.0, see `runtime/snxvk/README.txt`) and the glue to the runtime |
| `tool/` | The GUI tool (`main.c` and its parts in `ui/`), `Install` scripts, `get_deps.py` |
| `tool/dev/replay.c` | Offline replay of one captured draw (section 5.4) |

### How a frame flows
1. The game writes GPU commands and calls `nvdrv` SubmitGpfifo -> `gpu_submit()` queues the work for the GPU thread
   (a submit with a wait fence is waited on by the GPU thread, not by the game thread).
2. The GPU thread parses the pushbuffer and runs engine methods (`gpu/`).
3. Draws, clears and dispatches become GL calls in `gpu_gl.c`. Those calls go through `glq.c` to the GL thread.
4. Shaders: `shader.c` translates on first use and the compiler thread compiles. A draw whose shader isn't ready is
   skipped ("waiting for shader") and drawn once it is.
5. Present: `vi` / `present_addr` shows the frame, then `frame_stats()` and the profiler run.

### GPU concepts that cause most bugs
- Textures and render targets share guest addresses. `tex_from_tic()` finds the texture for a TIC entry. If a
  render target (RT) exists at that address, the GPU copy is used instead of guest memory. Arrays, cubemaps and mip
  chains that the game renders level by level into separate RTs are assembled by `layered_from_rts()`
  (`gpu: ... assembled from its render targets` in the log). Missing mips are box-generated (`lvl_gen`).
- Compute image writes (SUST) bind a TIC; `img_level()` picks the mip from TIC word 7.
- Constant buffers are uploaded into a persistent ring (`upload_cbufs_ring`). Reads past the bound size must
  return 0 (zero tail), or shaders read leftovers from other draws.
- Shaders with jumps run as `while(true){ switch(pc){...} }` with a runaway-loop bound (`loop_limit=` in the `.ini`,
  default 16384) so a translation bug can't hang the GPU. A hit is not silent: the shader counts it in an atomic
  counter and the log says `shaders: ERROR ... hit the runaway-loop bound` with the shader's hash and stage.
- Intel on Windows: "driver exclusive mode" (the GL thread and compiler take turns inside the driver). The Intel
  driver crashes or hangs when two threads are inside it.

---

## 4. Diagnostic files

| File | Where | What to look for |
| --- | --- | --- |
| `<Game>.log` | game folder | The first lines (runtime version, GPU, driver checks). `warning: 6 s without a new image` blocks with the GPU thread, GL thread, compile thread and GPU progress (which pass the GPU didn't finish, with its shaders). `gpu:` lines about assembled textures, depth copies, failed shaders |
| `threads.txt` | game folder | Written every 15 s. Every guest thread's state, plus the GPU/GL/compile thread lines and GPU progress. A stuck game thread waiting on a mutex/condvar/event points to the blocked subsystem |
| `performance.txt` | game folder | Every 5 s: FPS, CPU, GPU thread breakdown, GPU time of one frame per render target / compute shader, blocking GL calls. Shows where frame time goes |
| `captures/traces/N/` | game folder, after F5 | One frame, fully listed (section 5) |
| `captures/rt_*.ppm`, `screenshot_*.ppm` | after F5 | The render targets and the presented image |

Useful keys in game: F5 trace of the next frame, F1 settings, F7 record video, F11 fullscreen.

Useful `.ini` options (the game's `.ini` lists them all with comments): `shadows`, `resolution`, `loop_limit`,
`driver_exclusive`, `shader_thread`, `shader_process`, `memory_gb`, `log=2` (verbose), `diag=1`.

Environment variables (`SWR_*`) are for developers and are all listed, with what they do, in `runtime/swr_opts.c`:
debug dumps and traces, test hooks, driver workarounds and tuning numbers. A correct fix has no switch to turn it
off. The log lists the variables that are set, and warns about unknown ones. `python3 tests/check_swr_opts.py`
checks the table against the code.

Per-game defaults (memory size, VP9 frame cache) live in `game_profiles.ini`, by title id, each with its reason. No
game title or title id goes in the code.

---

## 5. Reading an F5 trace

`captures/traces/1/trace.txt` lists every operation of one frame in order:
- `#N CLEAR ...`: clears (target address, color, depth, layer).
- `#N DRAW vs=<hash> fs=<hash> ...`: then its render targets (`rt0 <addr> WxH fmt`), depth (`z ...`), blend state,
  every texture (`fs texK: ... tic fmt ... addr=... -> RT #n` or `-> tex #n`), every constant buffer
  (values and the offset of its bytes in `cbdata.bin`), and `result rt0: dNNNN.ppm`.
- `COMPUTE <hash> grid ... buffers ...`: a dispatch. The `image K: <addr> ... mip M (tic levels a..b)` lines just
  before a COMPUTE line belong to that dispatch.
- `DMA`, `BLIT2D`: copies.
- At the end: `tex #n` for every texture used. Cubemaps and arrays list the mean and max of every mip, and shadow
  arrays list min/mean/max per layer. A black or NaN level shows up there.

Files next to it:
- `dNNNN.ppm`: the result of draw N, at reduced size, color on the left, alpha on the right.
- `sh_<hash>_vs.glsl` / `_fs.glsl` / `cs_<hash>.glsl`: the translated shaders. `.bin`: the Maxwell code.
- `texNNN_<addr>_WxH_f<fmt>[_rt].ppm`: thumbnails of the textures.
- `cbdata.bin`: the bytes of every constant buffer the trace lists.

### 5.1 Finding where an image goes wrong
1. Make a contact sheet: `montage -label '%f' d04*.ppm -tile 6x -geometry 320x90+2+2 sheet.png`.
2. Find the first draw whose result looks wrong, and read its entry in `trace.txt`.
3. Check its inputs: the textures it samples (`-> RT #n`), and which earlier draw or compute wrote them (search for
   that address).
4. Check the shader: the GLSL of its `fs=` hash. The G-buffer flags, the constants it reads, and its loops.

### 5.2 Constants
`fs cbN @addr bound=... data=cbdata.bin+OFF (SIZE bytes)` -> read with Python
`struct.unpack_from('<4f', data, OFF + 16*index)` to get `cbN.d[index]`.

### 5.3 Comparing two runs
Take a trace with the fix and one with it switched off (an `SWR_*` switch), and compare the same draw number:
results (`convert dNNNN.ppm -format '%[fx:mean]' info:` on each half), texture mips at the end of the trace, and
constants.

### 5.4 Replaying a draw offline (no game needed)
`tool/dev/replay.c` draws one captured fullscreen pass with Mesa's software renderer. Changing its inputs shows
what the shader does:

```sh
gcc -O1 -o replay tool/dev/replay.c -lEGL -lGL -lm
# the shader: replace binding=113 (render scale UBO) with binding=80, llvmpipe has fewer UBO slots
sed 's/binding=113/binding=80/' captures/traces/1/sh_<fs>_fs.glsl > fs.glsl
EGL_PLATFORM=surfaceless ./replay fs.glsl captures/traces/1/sh_<vs>_vs.glsl captures/traces/1/cbdata.bin config.txt out.ppm
```

`config.txt`, one line per input (the bindings come from the GLSL: textures 32+K for fs `texK`, UBO bindings from
the `layout(std140, binding=...)` lines):

```
size 320 180
ubo 21 681b0 1c00                       # binding, offset in cbdata.bin, size (hex)
ubof 80 1 1 1 1                         # a UBO with one vec4
ssbo 8                                  # an empty storage buffer
tex2d 32 captures/traces/1/tex167_..._rt.ppm   # a texture from a trace thumbnail
texcube 39 c 0.5 0.5 0.5 1              # a constant cubemap (CUBE_MIP0ONLY=1: only mip 0 filled)
texcubearr 38 c 0.5 0.5 0.5 1
tex2darr 42 c 1 1 1 1
```

It prints the mean/max of the output. Changing one input at a time shows which one the result depends on: that is
how the Frontiers lighting was traced to the sky cubemap.

---

## 6. Known issues

### Sonic Frontiers (Linux, AMD RX 470): world lighting black
- The G-buffer is correct. The deferred lighting pass (`fs=1b0fb8fff1cc3963`, around draw #456) outputs black
  except on emissive objects.
- An offline replay shows that pass's output scales with the sky cubemap `5ff960000` (128x128, 7 mips, sampled as
  `tex7` with `textureLod`). With only mip 0 filled the result is fully black.
- Compute shaders build the cubemap mips (`7bdab8afd8b212db` writes mip 0 of a probe cube, `755f7a0611293bb6`
  writes mips 1-6 in one dispatch, `48c3e0b42e09bacf` prefilters). The mip means at the end of an F5 trace, with and
  without `SWR_IMG_LEVEL_2D_ONLY=1`, show where it goes black.
- Also worth checking: the shadow cascades (`5f0580000` + n*0x400000, an array assembled from 4 depth RTs) and
  whether the sampled TIC has a base level other than 0.
- Reference: Sky Sanctuary is bright and green with sharp sun shadows.

### Super Mario Odyssey and Tomodachi Life on Intel HD Gen11 (Windows): freeze when 3D starts
- When the 3D scene starts, the frame never completes on the GPU (GL thread stuck in the driver for more than 12 s,
  audio keeps playing). Tomodachi measured about 6 s of GPU time in one pass on its 3D map.
- Likely cause: a shader that runs into the runaway-loop bound on every pixel, from garbage constants read past a buffer's
  end or from a translation bug.
- The GPU watchdog in the log and `threads.txt` names the unfinished pass and its shaders. A shader that hits the runaway-loop
  bound is named in the log (`shaders: ERROR ...`); `loop_limit=2048` in the `.ini` makes such a freeze shorter.

---

## 7. Code style

C99 with GNU extensions in the runtime, Python 3 in the recompiler, and C++ only where a library needs it
(`lsfg_spvc.cpp`, `bcn/`). The C is formatted with `clang-format`, using the `.clang-format` in the repository.

- Types are `u8 u16 u32 u64 i32 i64`. Names are lowercase with underscores, globals start with `g_` and stat
  counters with `st_`.
- Log lines start with the subsystem (`gpu:`, `audio:`, `nvdrv:`) and are limited with a static counter when they
  can repeat.
- Driver workarounds and slower paths to bisect with go in `runtime/swr_opts.c`.
- Comments are short, lowercase and in English, and say why. Usually they name the game that broke without that code.
- Register and class names come from NVIDIA's headers, command names from Switchbrew and SwIPC.

## 8. Chasing a bug

Start with the log, then `threads.txt`, `performance.txt` and an F5 trace. Look for the first thing that goes wrong
(a draw, a stalled thread, a slow pass) and check its inputs. An `SWR_*` switch, a replay or a trace comparison
usually shows the cause. After the fix, build the four runtimes (section 2) and add a line to the changelog.
