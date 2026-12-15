# Build and run the Windows path tracer

The path tracer uses Vulkan. Start in the repository root in PowerShell.
The [architecture guide](PATH-TRACER-ARCHITECTURE.md) maps the runtime to source files.
See the [CVar reference](PATH-TRACER-CVARS.md) for defaults and activation times.

## Direct Windows install

Start with a working RBDOOM-3-BFG installation and your own Doom 3 BFG data. Put the RT release files in the game directory alongside the upstream executable, retaining the folder layout. Double-click **RBDoom3BFG-RT.exe**. You need a Vulkan ray-tracing GPU, current drivers and the x64 Visual C++ runtime. No launcher, command line, extracted material tree or custom config is required.

```text
RBDoom3BFG-RT.exe
base/renderprogs2/rt/spirv/    engine .bin files, including subdirectories
base/renderprogs2/rt/pt/       PT .spv files
base/pt/effects/               card-view.v1 and stock-lights.v1
```

The RT build uses a separate Windows Saved Games folder, `id Software\RBDOOM 3 BFG RT`. See [saved controls](PATH-TRACER-CVARS.md) for DLSS modes and grading. For example, a personal LUT at `base/textures/color_grading/mars.png` in that folder can be selected with `r_PTlut "textures/color_grading/mars.png"`. Stock archives, loose files and PK4 mods use the normal game filesystem. For a separate install without `base/_common.resources`, the optional `RBDOOM_BFG_ASSETS` environment variable can name the absolute path to the existing game root as a lower-priority read source.

For optional DLSS on a Streamline-enabled build, supply the matching signed Streamline **2.14.16** production runtime in `streamline\` next to the RT EXE. RR uses `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `sl.dlss_d.dll`, `nvngx_dlss.dll` and `nvngx_dlssd.dll`. FG also needs `sl.dlss_g.dll`, `sl.reflex.dll`, `sl.pcl.dll`, `NvLowLatencyVk.dll` and `nvngx_dlssg.dll`. Keep files from one kit together. Without the kit the game uses native Vulkan.

After a normal `PT_BASELINE=ON` Release build, stage just the RT files into an empty directory with `cmake --install build --config Release --component PTDirect --prefix build/rt-package`. Set `PT_STREAMLINE_ROOT` at **configure** time to build with optional DLSS support. The developer launcher uses its configured SDK. The direct executable has no dependency on its build directory. Only the developer launcher provides its external memory watchdog and isolated diagnostics.

## 1. Check the dependencies

The repository includes the modified NVRHI and ShaderMake sources. No submodule
initialization is needed. Use the Vulkan SDK headers through CMake's
`Vulkan::Headers` target. Keep RTXMU, OpenAL and FFmpeg disabled for this profile.
The Windows build uses XAudio2 and the included Bink decoder.

Obtain a separate [upstream RBDOOM-3-BFG source tree](https://github.com/RobertBeckebans/RBDOOM-3-BFG/tree/babd04b3e4469c7b59f8a2e590d1f2775b0f116f)
at `babd04b3e4469c7b59f8a2e590d1f2775b0f116f` or a checkout with identical inputs.
Set `RBDOOM_SOURCE_ROOT` to its root, the directory containing `neo`. CMake verifies
four generated headers (BRDF, blue noise and two fallback environment probes) and
the Windows icon, then stages them under the build directory. Header hashes accept
LF and CRLF. No game data is required to compile. See [third-party notices](../THIRD_PARTY_NOTICES.md).

- Use Visual Studio 2022 with the x64 C++ toolchain and Windows SDK, CMake 3.21 or newer and Python 3.11.
- Install the Vulkan SDK (tested with 1.4.341.1). Check that `VULKAN_SDK` points
  to the SDK root and its `Bin` includes `slangc`, `slangi`, `spirv-val` and `dxc`.
- Set `ISPC_EXECUTABLE` to the full path to your ISPC compiler.
- For the optional DLSS integration, set `PT_STREAMLINE_ROOT` in your environment
  to the local signed Streamline 2.14.16 SDK directory before configuration.
  The example clears the CMake option when the environment variable is unset.
- For gameplay tests, set `DOOM3_BFG_ASSETS` in this shell to your installed Doom 3 BFG directory
  containing `base/_common.resources` and `base/_ordered.resources`. The examples
  pass this path explicitly. The game data stays in place.

## 2. Configure and build

```powershell
$PY = (Get-Command python.exe -ErrorAction Stop).Source
$Upstream = (Resolve-Path -LiteralPath $env:RBDOOM_SOURCE_ROOT -ErrorAction Stop).Path
$ISPC = (Resolve-Path -LiteralPath $env:ISPC_EXECUTABLE -ErrorAction Stop).Path
cmake -S .\neo -B .\build -G 'Visual Studio 17 2022' -A x64 `
  -DPT_BASELINE=ON -DRENDERER_CLEAN_TESTS=ON -DNVRHI_WITH_RTXMU=OFF `
  -DUSE_DX12=ON -DUSE_DXIL_ON_DX12=ON -DUSE_VMA=ON -DUSE_VULKAN=ON `
  "-DRBDOOM_SOURCE_ROOT=$Upstream" "-DISPC_EXECUTABLE=$ISPC" `
  "-DSHADERMAKE_BIN_OUTPUT_PATH=$PWD/build/tools" `
  "-DPT_STREAMLINE_ROOT=$env:PT_STREAMLINE_ROOT" "-DPython3_EXECUTABLE=$PY"
cmake --build .\build --config Release --target RBDoom3BFG --parallel 4
```

`PtBaselineShaders` compiles and validates 57 renderer stages and stages
`stock-lights.v1` and `card-view.v1` in `build/pt-profile/runtime/base/pt/effects/`.
Use the build's validated count. An incremental output directory can contain
obsolete binaries. The ordinary engine post-processing shaders are separate.

### Offline checks in the same build

```powershell
cmake --build .\build --config Release --target renderer_clean_tests `
  renderer_clean_native_change_journal_tests renderer_clean_private_owner_ledger_tests --parallel 4
ctest --test-dir build/renderer/clean -C Release --output-on-failure
& $PY -B neo/renderer/clean/tests/PosedNormalsTest.py
& $PY -B neo/renderer/clean/tests/WorldScreenEndpointTest.py
& "$env:VULKAN_SDK/Bin/slangi.exe" neo/renderer/clean/tests/ProjectedDecalFields.slang
& $PY -B neo/renderer/clean/tests/GgxResponseTest.py
& $PY -B tools/pt-baseline/MemoryGuardTest.py
```

## 3. Launching & Playtesting (`tools/pt-baseline/PlayEnpro.py`)

The launcher stages `Enpro.cfg` as `base/autoexec.cfg` and `Enpro.json` as
`base/enpro-admission.json` under `build/pt-profile/runtime/`. Saves and receipts
stay under `build/pt-profile/`. Startup requires at least 12 GiB available RAM
and 24 GiB commit headroom. The guard also monitors private usage (12 GiB soft
limit), system pressure and sample freshness during play. Check the session
receipt for the specific reason after a stop.

### Common commands

Use `$PY` from the build example and set the installed game directory below. Inspect the
resolved arguments locally before sharing a receipt. They include absolute paths.

```powershell
$Assets = (Resolve-Path -LiteralPath $env:DOOM3_BFG_ASSETS -ErrorAction Stop).Path

# Interactive playtest on Enpro with FPS overlay (no time limit)
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $Assets --launch --fps

# Interactive playtest on any other stock map
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $Assets --launch --fps --map game/mars_city1

# Launch straight to the Doom 3 BFG main menu (New Game: Doom 3 / RoE / Lost Mission)
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $Assets --launch --fps --menu

# Bounded smoke run with full isolated qconsole.log (auto-closes via watchdog)
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $Assets --launch --smoke

# Warm steady-state CPU timing run (writes clean-warm-timing127.jsonl after 14 s window)
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $Assets --launch --smoke --warm-timing --extra-cmd "wait 1200" --extra-cmd "quit"

# Multi-map transition / reload smoke test
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $Assets --launch --smoke --map game/mars_city1 `
  --extra-cmd "wait 60" --extra-cmd "map game/delta1" --extra-cmd "wait 60" --extra-cmd "quit"

# Dry run (prints resolved argv, memory guard policy, and missing-input check without launching)
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $Assets
```

### Launcher CLI Flags
| Flag | Default | Description |
|---|---|---|
| `--launch` | off (dry run) | Launch the guarded `RBDoom3BFG.exe` child process. |
| `--map <name>` | `game/enpro` | Stock map to pass to `+map`. Always include the `game/` prefix (e.g., `game/mars_city1`, `game/admin`, `game/delta1`, `game/erebus1`). |
| `--menu` | off | Omit `+map` and launch directly into the Doom 3 main menu. |
| `--fps` | off | Bare `--fps` selects 1. Pass 0, 1, 2 or 3 explicitly to choose the display. |
| `--smoke` | off | Bounded session with `logFile 2`, isolated per-session save directory under `build/pt-profile/sessions/<id>/save/`, and 240 s watchdog. |
| `--warm-timing` | off | Sets `r_cleanWarmTiming127 1` to record a 10 s steady-state CPU/GPU timing window (`t = 3..13 s`, dumped at `t = 14 s` to `clean-warm-timing127.jsonl`). |
| `--extra-cmd "<cmd>"` | none | Repeatable. Splits and appends a Doom `+command` after `+map` (e.g., `--extra-cmd "wait 120" --extra-cmd "quit"`). Subject to Doom's 64-arg / 32-cmd / 1024-byte CLI limits. |
| `--assets <path>` | `DOOM3_BFG_ASSETS`, then `RBDOOM_BFG_ASSETS` | Pass the game root explicitly to override either variable. |

### In-Game Controls & Console Tips
- **Switch levels in-game (`~` console):** `map game/mars_city1`, `map game/mars_city2`, `map game/admin`, `map game/alphalabs1`, `map game/commoutside`, `map game/monorail`, `map game/delta1`, `map game/delta2a`, `map game/cpu`, `map game/hell1`, `map game/erebus1`, etc.
- **Composed screenshot + pose capture:** Press **`F10`** (bound to `cleanCaptureComposed` in `Enpro.cfg`).

---

## 4. Active CVars & Startup Parameters

See the [path tracer CVar reference](PATH-TRACER-CVARS.md) for public controls, profile settings, and diagnostics.

---

## 5. Active Console Commands

| Command | Description |
|---|---|
| `ptEditMaterial` | Open or close the PT material editor. For a key binding, enter `bind F9 ptEditMaterial` in the console. |
| `cleanMemoryReport [tag]` | Logs Windows process private commit & working set, Vulkan `VK_EXT_memory_budget` device-local & host-visible usage, clean renderer GPU breakdown (targets, buffers, static/dynamic textures, rigid arena, skinned buffers/BLAS), freed CPU pixel/arena bytes, and trimmed/retained NVRHI upload staging bytes. Also logged automatically at `first_frame`, `steady_120`, `before_unload`, and `after_unload`. |
| `cleanRigidStats [list [substr]]` | Reports unified rigid model cache hits/misses, lazy appends, active/peak entity slots, shading totals, and rigid arena vertex/index/fact highwaters. Optional `list [substr]` prints matching cached models. |
| `cleanSkinnedStats` | Reports unified MD5 bind/variant cache hits/misses, active/peak skinned slots, deformed output vertex highwater, retired slots, and dirty observations. |
| `cleanCaptureComposed` | Captures the current composed LDR image and matching camera pose JSON to `fs_savepath` (bound to `F10`). |
| `cleanStaticProfile` | Prints accumulated CPU timing profile counters for the clean renderer. |

Aim at a surface before opening the editor, or use **Pick center**. The
effective PT declaration is shared by every surface that resolves to it.
Use **Save edits** to persist roughness, metalness, and base-color tint under
`<profile>/<game>/pt/materials/edits.txt`. Share this one text file with
another user of the same mod. For example:

```text
PT material edits 1
"textures/base_wall/stepanel5ablu" maps auto roughness 0.32 tint 64 160 255 0.6 multiply
```

Each material can specify `maps auto` or `maps off`, optional `roughness` and
`metalness` from 0 to 1, and optional `tint R G B opacity mode`. Tint uses
8-bit sRGB artwork colors, strength from 0 to 1, and `normal`, `multiply`,
`lighten` or `darken`. Opacity controls tint strength and leaves coverage alone.

Valid PT albedo and response bitmaps take priority for the channels they
provide. Text fills the remaining channels, then native defaults apply. Fresh
slider and tint changes are previewed immediately. The editor shows which
source is active for base color, roughness and metalness. **Cancel** discards
the preview. **Revert to Default**, followed by **Save edits**, restores native
values and bypasses the material's package. Existing exports stay on disk.
Use **Use PT texture package** and **Save edits** to re-enable the package.
**Reload edits and maps** reads changes from disk.

**Export texture set** writes unlit UV-space PNGs under `pt/textures/`, keeping
the original virtual directories and stems where available. If a path is taken,
the package uses a material-specific subdirectory and preserves the existing
file. `pt/materials/packages.txt` contains the relative associations. Share it
with the PNGs to use the texture set without text edits. A valid albedo bypasses
text tint so a baked tint applies once.

Loaded response maps use linear RGBA8, with roughness in R, metalness in G,
AO in B, and authored displacement in A for RMAOD. Export works with both overrides off. Legacy specular RGB supplies a
per-texel estimate of roughness and continues to drive colored highlights.
The exported R channel contains that estimate. If R is unchanged on reload,
PT keeps deriving roughness after filtering the native specular map. Editing
R or baking a Roughness Override makes bitmap R authoritative. G is a gloss
reference for legacy materials until a Metalness Override is baked. Typed
RMAO(D) retains authored metalness, AO and optional displacement. The editor exports
applicable normal, coverage, legacy specular and emissive inputs as reference
images, marked in the package. These roles continue to use native inputs and
stage evaluation. Dynamic or unsupported reference inputs are recorded as
native dependencies, including coverage derived from diffuse RGB. Export is
limited to supported fixed opaque/cutout interactions. Active maps have a
1024-pixel side limit and a 16 MiB pixel budget. Reference images may be up
to 2048 per side within a 32 MiB decoded reference budget per set.
Filtering can differ from native
nonlinear texture decoding and derived roughness between texel centers.

Existing `overrides.v1` and `maps.v1` remain readable. Where they overlap, the
original scalar priority applies until **Preview bitmap priority** is saved for
that material. Export the current appearance before adopting the new priority
if you want to carry the older look forward.

---

## 6. Key Capacity Limits in `tools/pt-baseline/Enpro.json`

`Enpro.json` supplies explicit bounded capacities validated at startup and seal time (these are mostly soft admission ceilings rather than preallocations, except GPU arenas such as `gpu_md5_vertices`):
- `gpu_scope_bytes`: `5368709120` (5 GiB soft accounting ceiling for clean renderer GPU resources; the 12 GiB `MemoryGuard` process limit remains separate and strict).
- `portal_areas` / `portal_adjacencies`: `512` / `16384` (covers large multi-area stock Doom 3 levels).
- `native_lights` / `combined_lights`: `2048` / `3072` (analytic lights + static emissive NEE triangles).
- `emissive_triangles`: `1024` (mesh-light triangle budget; sealed world-area lights take priority, with qualified rigid emitters using the remaining capacity).
- `sky_sources` / `sky_versions` / `sky_gpu_bytes`: `16` / `32` / `536870912` (512 MiB sky cubemap pool, supporting 1024×1024 skyboxes across outdoor levels).
- `gpu_md5_vertices` / `gpu_md5_bytes`: `393216` / `671088640` (skinned deformed vertex pool sized for character-heavy levels like `mars_city2` and `commoutside`).
- `native_table_samples`: `1024` (covers all stock Doom 3 `table` declarations up to `table640` at 632 samples).

### Artwork-driven effect lights

Supported additive stages on world particle models, world particle births and
accepted sprite, tube and beam effects cast light by default. The renderer evaluates the effective material after skin
or shader remapping, including conditions, animated UVs, vertex colour and native
particle fade and expiry. Pure additive black contributes zero regardless of
alpha. For source-alpha add, source alpha also controls the emitted RGB. Blended
smoke and darkening filters cannot create light. A later supported blend can
attenuate earlier additive output.

The renderer samples a point on a live triangle and evaluates its artwork at
the sampled UV. A finite shadow ray connects that point to the first diffuse
receiver. Fixed cards retain their world geometry. For view-facing puffs and
aimed ribbons, the triangle faces the receiver while keeping the native particle
position or trail endpoints. World sources can illuminate off-camera.
`r_PTtransientcards` controls card visibility. `r_PTemissivescale` controls
luminous card RGB and artwork spill. `r_PTemissiveviewclamp` caps only the
camera-visible glow, before profile calibration. Native lamps use
`r_PTanalyticscale` independently, so both light sources can contribute at
the same placement.

The build deploys a camera-only policy at base/pt/effects/card-view.v1.
A native row keeps the effective material at native picture gain. A glow row
restores calibrated glow for a named particle declaration and its original
zero-based stage when the effective material also matches. Ambiguous stages
on shared smoke materials keep native gain when the producer has no stage ID.
An unavailable or invalid policy keeps all card picture gains native.

The normal build deploys `base/pt/effects/stock-lights.v1` with stock material
intent for verified appearance-only artwork. Optional `base/pt/effects/lights.txt`
overrides in the active mod or profile can tune artwork or mark it
appearance-only. Invalid custom files leave the stock intent active. Each file
accepts up to 256 records, blank lines and `#` comments.

```text
# appearance effective-material
# material effective-material radius reach offset-x offset-y offset-z artwork-gain
# particle declaration radius reach offset-x offset-y offset-z artwork-gain
# art map owner particle-declaration radius reach offset-x offset-y offset-z artwork-gain
# off map owner
```

Placement and particle recipes tune particle models. A placement recipe takes
precedence over a particle recipe, then over material tuning. A `material` row
also replaces an `appearance` annotation for the same effective material.
Artwork gain ranges from above zero through 100. The radius, reach and offset
fields are accepted for file compatibility. Surface-sampled artwork uses the
cards' own geometry for those properties.

Current-frame sampling supports up to 2,048 active cards and 4,096 stage bindings.
If the table fills, admission distributes slots across areas and owners and
records drops. Geometry capture and image binding have separate work budgets.
Continuous stages support up to 64 particles per stage. Runtime births keep
their individual positions through native expiry, and surface-particle deforms
use the native area-based or per-triangle distribution. Stock FX child particle
models use their live world render definition. View-weapon effects, player icons
and auxiliary render definitions outside the covered native producers are
outside this world-light path.

Explicit legacy rows still author a fixed linear-RGB sphere with the
active-particle envelope.

```text
# map owner particle-declaration radius reach offset-x offset-y offset-z linear-r linear-g linear-b
game/hell func_emitter_56 hh_fire1huge 12 192 0 0 36 1.0 0.35 0.10
```


### Spectrum writing

Scripted spectrum projection reveals the writing at its authored time even when
`r_PTanalyticscale` is zero. The selected point on a writing triangle can also
cast light from its diffuse artwork, using the same projection and falloff.
`r_PTemissivescale 0` disables this spill and leaves the native reveal visible.

This route estimates shadowed first-hit diffuse lighting with one fresh area
sample per eligible pixel on active frames. The authored specular reveal stays
in the picture. It uses at most 16 spectrum stages, 2,048 accepted draw pairs,
and 4,096 distinct source triangles per active publication.
