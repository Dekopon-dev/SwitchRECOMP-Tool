# SwitchRecomp regression checks

Checks to run before a release, from fastest to slowest.

| Level | What |
| --- | --- |
| 0 | The four runtimes and the tool build |
| 1 | Unit tests (audio, recording clock) |
| 2 | Homebrew GPU test programs, screenshots against a baseline |
| 3 | Games, scene by scene |
| 4 | Intel on Windows |

---

## Level 0: build

From the `SwitchRecomp` folder:

```sh
for t in "linux x11 gcc" "win64 win32 x86_64-w64-mingw32-gcc" "linux headless gcc" "win64 headless x86_64-w64-mingw32-gcc"; do
  set -- $t; python3 switchrecomp.py --build-runtime --target $1 --backend $2 --cc $3 2>&1 | grep -E "error|Done"
done
tool/build_tool.sh SwitchRecomp.exe && tool/build_tool_linux.sh SwitchRecomp.bin
```

Pass when:
- all four print `Done:` and nothing prints `error`;
- the runtime inside each package is the one just built (`md5sum` the package's `bin/` files against `bin/`);
- the Windows zip and the Linux tar.gz are under 20 MB and contain no `gcc/`, `python/`, `games/*/*` or
  `__pycache__`;

The first line of every game log has the runtime version.

## Level 1: unit tests

```sh
sh tests/run_audio.sh
```

This builds `tests/test_audio.c` and `tests/test_record_time.c` with AddressSanitizer and UndefinedBehaviorSanitizer
and runs them with SDL's dummy audio device. Pass when every line says `PASS` and the sanitizers report nothing.
`tests/VALIDATION.txt` has the expected output. It matters for changes in `runtime/audio/` or the
recorder.

## Level 2: homebrew GPU test programs

Small Switch homebrew programs, each drawing one thing the runtime has broken before, recompiled with SwitchRecomp
and run under Xvfb for 3 seconds. The last frame is saved and compared pixel by pixel with the same program under
the last good runtime.

**The test programs are not in the package.** They were lost and have to be rebuilt (devkitPro with deko3d,
then recompiled with SwitchRecomp). Each one goes in its own folder under `tests/regress/programs/<name>/`, like a
game folder (`<name>_code.so`, `<name>_data/`). The set used for v190:

| Folder | Covers |
| --- | --- |
| `deko_examples` | deko3d's example programs (triangles, textures, uniforms, depth) |
| `deko_basic` | the simplest clear + triangle |
| `cubeout` | rendering into cubemap faces and sampling the cubemap |
| `mipout`, `mip2out` | mip chains rendered level by level, sampling at a given LOD |
| `vol3out` | 3D textures rendered slice by slice |
| `aliasout` | a render target sampled through a texture at the same address |
| `swzout` | texture swizzles (component reorders, constant 0 and 1) |
| `srgbout` | sRGB render targets and textures |
| `lutout` | small lookup textures (LUTs) |
| `imgout` | image stores from fragment shaders |
| `csout` | compute shaders writing storage buffers and images |
| `cslatout` | compute results read back by the CPU (readback latency, held fences) |
| `ssboout` | global memory (storage buffers) read and written by shaders |
| `zeroout` | constant buffer reads past the bound size (must read 0) |
| `dmaout` | DMA engine copies |
| `chout` | several GPU channels at once |

A program for each new kind of bug (cubemap mips written by compute, depth array layers) is worth adding.

### Running it

```sh
# once, with the last runtime known to be good: the baseline
tests/regress/regrun.sh path/to/good/runtime_linux_x11 base
# with the new runtime
tests/regress/regrun.sh bin/runtime_linux_x11 new
python3 tests/regress/cmpreg.py new base
```

Needs `Xvfb` and Mesa (the software renderer is enough). `regrun.sh` prints the frame count and image hash of each
program. `cmpreg.py` prints `same`, `DIFFERENT n pixels` or `NO IMAGE` (crashed or never presented: read
`new.out` in that folder).

Known noise: `dmaout` always differs (it draws timing-dependent data), and `deko_examples` differs on some runs. Run
any other difference twice. If it persists, it's a regression: open both `.ppm` images and the program's log, and
find the change that caused it (section "When something breaks").

Repeat level 2 with `SWR_DRV_EXCL=1` set (the Intel driver-exclusive path) when a change touches `glq.c`, the
compile thread or fences.

## Level 3: games

Copy the new runtime over each game's executable and start every scene from the game's own menu. What matters is
whether it gets there, how it looks, the FPS in `performance.txt` and the log.

| Game | GPU used for testing | Scene | Should look like / check |
| --- | --- | --- | --- |
| Super Mario Odyssey | AMD (Linux), Intel Iris Xe and Intel HD (Windows) | title, Cap Kingdom, first 3D minute | no black or blue screen, bloom correct, table artifacts gone, no freeze when 3D starts |
| Sonic Frontiers | AMD (Linux) | Sky Sanctuary start (Cyber Space) | bright green level with sun shadows (as in the reference screenshots), not black or washed out blue |
| Tomodachi Life | Intel HD Gen11 (Windows) | boot, loading screen, 3D island map | no freeze on the loading screen, map loads in a few seconds, Miis render |
| GBA (Nintendo Switch Online) | any | boot | the Game Boy Advance menu shows, not black, not 2 s per frame |
| Celeste, Brawlhalla | any | boot and first level | sound plays (audout) |
| A Xenoblade title | any | boot | no out-of-memory crash (automatic extra memory) |
| Any game | any | F5, F7, F1 | F5 writes a trace, F7 records with sound, F1 opens the settings |

Compare against the previous runtime when something looks different: same scene, both screenshots side by side.

## Level 4: Intel on Windows

Intel's Windows driver is where most freezes come from (driver exclusive mode, the shader helper process).

- Tomodachi Life and Super Mario Odyssey to their 3D scenes, 2 minutes each.
- After a freeze, wait 10 s and send the log and `threads.txt`. The **GPU progress** lines show the pass and the
  shaders the GPU didn't finish.
- Once with `loop_limit=2048` in the game's `.ini`. If that avoids a freeze, a shader is looping.
- Check that the log says `driver exclusive mode` and that the helper process is off unless the driver crashed
  before (`shader_process`).

---

## When something breaks

1. Bisect with builds. The driver paths in `runtime/swr_opts.c` (`SWR_NO_UBO_RING`, `SWR_NO_GLQ`,
   `SWR_NO_TEXVIEW`, `SWR_CS_SYNC`, `SWR_SYNC_SHADERS`...) help tell a driver problem from a runtime one.
2. Compare F5 traces of the good and the bad run (`DEVELOPER_GUIDE.md`, section 5).
3. Fix the cause without a game check, then run levels 0 to 2 and the game that broke.
