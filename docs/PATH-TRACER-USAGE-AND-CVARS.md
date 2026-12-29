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

`PtBaselineShaders` compiles and validates 59 renderer shader stages and copies
`stock-lights.v1` and `card-view.v1` in `build/pt-profile/runtime/base/pt/effects/`.
Use the build's validated count. An incremental output directory can contain
obsolete binaries. The ordinary engine post-processing shaders are separate.

### Offline checks in the same build

```powershell
cmake --build .\build --config Release --target renderer_clean_tests renderer_clean_rect_fixture_tests `
  renderer_clean_native_change_journal_tests renderer_clean_private_owner_ledger_tests --parallel 4
ctest --test-dir build/renderer/clean -C Release --output-on-failure
& $PY -B neo/renderer/clean/tests/PosedNormalsTest.py
& $PY -B neo/renderer/clean/tests/WorldScreenEndpointTest.py
& "$env:VULKAN_SDK/Bin/slangi.exe" neo/renderer/clean/tests/ProjectedDecalFields.slang
& $PY -B neo/renderer/clean/tests/GgxResponseTest.py
& $PY -B neo/renderer/clean/tests/MaterialColorTest.py
& $PY -B tools/pt-baseline/MemoryGuardTest.py
& $PY -B tools/pt-baseline/RectFixtureProjectionTest.py
```

## 3. Launching & Playtesting (`tools/pt-baseline/PlayEnpro.py`)

The launcher stages `Enpro.cfg` as `base/autoexec.cfg` and `Enpro.json` as
`base/enpro-admission.json` under `build/pt-profile/runtime/`. Saves and receipts
stay under `build/pt-profile/`. Startup requires at least 12 GiB available RAM
and 24 GiB commit headroom. The guard also monitors private usage (12 GiB soft
limit), system pressure and sample freshness during play. Check the session
receipt for the specific reason after a stop.

### High-detail MD5 characters

Add `--hd-models` to the development launcher for a larger skinned pool. Omit `--launch` to inspect the limits and required files without starting the game.

```powershell
$PY = (Get-Command python.exe -ErrorAction Stop).Source
& $PY -B tools/pt-baseline/PlayEnpro.py --assets $env:DOOM3_BFG_ASSETS --hd-models --map game/mars_city1 --fps 2
```

For the direct Windows executable, add `-DPT_HD_MODELS=ON` when configuring with CMake 3.21 or newer, rebuild and package with `PTDirect`. This embeds the same five limits from `tools/pt-baseline/HdModels.json` and needs no launch arguments or installed JSON file. Use `-DPT_HD_MODELS=OFF` for the original memory footprint (the default for new builds). The isolated launcher selects these limits independently with `--hd-models`.

The developer launcher stages only the isolated runtime profile. Supply rigged MD5 meshes with independent local indices per surface. Keep each surface at or below 65,536 vertices including UV mirror splits. The launcher does not install models, retarget rigs or enable animated glTF.

To preserve authored shading, put an optional matching `.md5tbn` beside the `.md5mesh` with the same stem and relative game path. This also works with the regular skinned limits. Ship the source mesh with the companion. Even a line-ending change requires a new companion. Run `reloadModels` after replacing, adding or removing it. A valid pair prints `Applied MD5TBN1 bind frames`. A rejected companion warns and keeps the entire model's derived frames. Paired loads bypass binary reads and writes, so no generated caches need deleting.

MD5TBN1 uses little-endian uint32 fields. After the eight-byte magic (`MD5TBN1` plus NUL), write CRC-32 of the exact MD5 file, block count, payload size and payload CRC-32. The payload follows MD5 block order. Each block starts with source vertex count, triangle count and mode. Mode 0 keeps engine shading. Mode 1 adds eight bytes per source vertex in order (normal XYZ, zero, tangent XYZ, bitangent sign). Pack axis components as rounded `(component + 1) * 127.5` and sign as 0 or 255 for negative or positive. Supply bind-space frames for the sampled normal map, including the UV convention in the sign. Engine mirror vertices inherit their source frames. For a standalone reader check, compile `tools/pt-baseline/Md5TbnTest.cpp` with C++17 and pass the source mesh and companion paths.

| Unified pool | Default | HD |
| --- | ---: | ---: |
| Unique bind vertices | 262,144 | 524,288 |
| Posed output vertices | 393,216 | 1,310,720 |
| Active triangles across actors | 393,216 | 1,572,864 |
| Triangle rows across distinct active variants | 393,216 | 524,288 |
| Skinned buffers and BLAS ceiling | 640 MiB | 2 GiB |

The three optional JSON fields `gpu_md5_bind_vertices`, `gpu_md5_active_triangles` and `gpu_md5_metadata_triangles` must appear together. With them the unified path also reads `gpu_md5_vertices`, `gpu_md5_indices` and `gpu_md5_bytes` directly. The stock four-version layout requests about 390 MiB of fixed skinned buffers, the HD layout about 1,026 MiB before alignment and BLAS. Both keep the 5 GiB scene ceiling and the launcher's 12 GiB process guard. The profile reserves capacity up front. Exceeding a geometry limit can still omit actors, and GPU budget exhaustion can fail a frame.

Use `cleanSkinnedStats` to inspect the last GPU receipt. Compare `active_triangles` with `metadata_triangles` and watch `metadata_upload_bytes` after each flight warms up. A stable layout should register zero metadata bytes on reuse. Poses, transforms and per-instance routes still update. Build `tools/pt-baseline/SkinnedTriangleTablesTest.cpp` as standalone C++17 for CPU-only regression checks.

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

### Player flashlight and dynamic light presets

In a playable map, aim the flashlight at a wall and switch it on. Enter
`editLights` and close the console, then choose **Dynamic lights** in the
PT light finder. Use `editLights find` if the editor is already active.
The panel shows the weapon definition and the most recent CPU capture status.
It can edit the preset with the flashlight off. The battery, flicker, joint
motion, collision pushback, world/view selection and gameplay remain native.

- **Native texture** projects the flashlight image and falloff. **Circular**
  uses a round beam with a soft edge and smooth range fade. If the image
  pair cannot be bound the panel reports a circular fallback. Unsupported
  projection geometry keeps the original sphere.
- **Hotspot + spill** draws a bright center and a wider, dimmer beam. Start
  with a 16 degree hotspot, 45% hotspot softness and 12% spill level. The
  spill angle starts at your existing full angle (53.13 degrees by default).
  Both angles are full widths. Each has its own edge softness. Increasing
  spill adds light without changing the intensity at the center.
- **Bright + dark rings** adds a pair of smooth bands to the spill. Adjust
  either ring's contrast from -100% to +150% of the local spill level.
  Radius and half-width are percentages of the spill radius on a flat
  surface facing the beam. Rings can overlap and multiply. They leave
  the solid hotspot alone. **Clear rings** sets both contrasts to zero.
  The graph shows the lens response relative to its center, even with the
  light off. Wall brightness also depends on distance, angle and material.
- **Legacy PT sphere** restores the old omnidirectional approximation.
  **Disabled** turns off only the PT contribution.
- **Intensity** multiplies the animated source. **Diameter** sets shadow
  softness while keeping far-field brightness stable. The default 1x uses
  the original long-range flashlight calibration before lens attenuation.
  Narrowing the beam masks light without concentrating the remaining power.
  The default 53.13 degree full angle matches the stock square projection.
  Edge softness is the fraction of the outer half-width that fades to zero.
- Temperature is an approximate tint relative to 6500 K. Offset uses right,
  up and forward in the flashlight frame. Aim uses yaw right, pitch up and
  roll. Ctrl-click a number to type. Offsets are visual adjustments after
  native placement and can clip through walls.

Changes preview immediately. **Revert** discards the draft. **Reset to default**
previews the built-in textured beam and **Save reset** removes the saved row.
Leaving the panel discards unsaved edits. **Save preset** writes a global
`fs_savepath/base/pt/lights/dynamic.txt` file, separate from map fixtures and
the material presets. Copy this file to share settings. The development
launcher uses `build/pt-profile/save/base/pt/lights/dynamic.txt`.
Version 1 presets still load. Saving writes version 2 with the extra lens
controls. Older builds cannot read version 2. Keep a copy if switching back.
Classic and mounted modes share the lens, intensity, color and diameter.
Offset and aim apply only to the shoulder mount. Classic uses the handheld
light's native position and orientation, including its animation. A saved
classic muzzle or separate classic flashlight row remains on disk and
doesn't override the shared lens. Switching weapons restores the usual
weapon muzzle settings. The preset leaves raster lighting unchanged.

### Flashlights on level lights

Pick a native light in the finder and choose **Flashlight** beside **Disc**.
**Hotspot + spill** and **Circular** use the same controls as the player
beam, with independent range and placement. **Copy saved player lens**
appears for either saved analytic lens and keeps the fixture's offset,
aim and range. Save the level light separately. The cyan guide shows
the outer beam and the gold guide shows the hotspot. The guide is shortened
for editing. Projectors follow their native target. Point lights start
along the fixture's local +X axis.

The finder lists the original point or projected type. For lights sharing
a joint, save any draft before selecting the **Same joint** button. In
Mars City Underground the flashlight zombie has two lights at one origin.
Use `light_51357` for the beam and `light_51355` for the nearby fill.
In Mars City (`mars_city2`), the corresponding fill is `light_51358`.
Disable the fill separately if desired. Older builds cannot read a map
profile once it contains a flashlight row.

### Weapon glows, fire, projectiles and explosions

Open `editLights`, then **Dynamic lights** and **Combat / FX**. Select a
category default or use **Equipped muzzle** for the local weapon's muzzle
flash. For short flashes, play normally first. Reopen the panel and pick
the source from **Recently seen lights**. The list holds up to 64 distinct
native light definitions seen during PT capture on this map. Seeing a
source does not guarantee that it was bright or visible in that frame.

- **Weapon glows** controls the plasma nozzle and named attachments such
  as the grabber's side light. Set this category to **Disabled** and
  **Save preset** to mute them across weapons. **Equipped glows** overrides
  that choice for one weapon. Individual entries under **Seen on** take
  priority over both. Equip or activate an attachment first to see it.
  Shrink the diameter for a smaller sphere and lower intensity for less light.
- **Weapon display lights** controls light cast by the display independently
  of its visible screen. **Projection width** resizes the projected texture
  around its center, or sets sphere diameter on the fallback path.
- **Weapon fire** and **AI muzzle flashes** use the weapon definition and
  AI definition respectively. The view and world muzzle lights keep the
  game's view selection. A sentry's script spawns a separate spotlight
  bound to its light joint. Select that light in the PT light finder.
  In Enpro, search for `char_sentry_1_light`. Joint lights named
  `<owner>_<suffix>` with an explicitly named map owner can use their
  saved profile as soon as the script binds them, even on a fresh map.
  The sentry's muzzle preset only controls gunfire.
- **Projectiles / fireballs** and **Projectile explosions** have separate
  settings even for the same projectile. For example, adjust
  `flight/projectile_impfireball` for the glow in the imp's hand and
  during flight, and
  `explosion/projectile_impfireball` for its detonation.
- **Exploding barrels** covers native detonation lights. **FX lights**
  groups light actions by FX declaration and can include noncombat effects.
  It does not create lights from particles, decals or visual cards.

Choose **Custom** for an intensity multiplier, tint, temperature and
optional emitter diameter. A wider emitter softens shadows while retaining
the same approximate far-field power. Edits follow native movement,
color, flicker and fade. **Disabled** mutes the PT light. **Stock PT**
keeps the original response even under a custom category default.
**Reset to inherited** removes an override when saved. Older builds that
lack glow and display support cannot read a file containing those keys.

Use **Save preset** before leaving the panel or changing sources. The
settings apply across maps and are stored separately from the flashlight in
`fs_savepath/base/pt/lights/effects.txt`. Unsaved changes apply to current
and subsequent occurrences while editing. **Revert** cancels the preview.
Only existing lights admitted by PT can be customized. A missing native
light or a flash that ends before capture won't create a new light.

### PT fixture overrides

In a PT map, enter `editLights` in the console. This toggles the native editor and noclip.
Close the console to see **PT light finder**. Filter named map lights by name,
select a row or click a wire cube or yellow dot. Red cubes and [OFF] rows
identify disabled lights and zero-intensity overrides. Each cube spans 16 world
units at the edit origin. A pale blue line connects a displaced entity pivot to
the cube. A yellow line connects the cube to the original analytic source,
including the rotated light center. In the PT panel a cyan line connects that
source to the edited aperture. These guides remain visible through walls.
Hover a marker or list row to see its name and distance. Close the finder to fly and use
primary fire at an origin. Use `editLights find` to reopen the list. Eligible
lights open in the PT panel by default. **Raster controls** switches to the
native editor. The PT panel also shows the raster texture name.

#### Inspecting rejected panels

Choose **Fly & mark surfaces** in the finder or Texture presets. Fly normally,
aim the cyan ring at a panel and tap the mark key shown at the top left
(`P` if unbound). The key is temporary. The game keeps its bindings.
Wait for the saved count to advance, then mark another panel. Use
`editLights find` to return. Each press requests one inspection at the
next joined scene capture. The console prints the path after readback.

Reports go under `fs_savepath/base/pt/fixture-inspections/<map>/` as
separate text files. They contain the view ray, mesh and object identity,
material declarations and stages, triangle positions and UVs, preset checks,
and nearby native lights. No light or preset changes are applied.
The probe takes the nearest triangle per static surface, up to eight layers
within 128 units of the first hit. Glass, backsides and hidden surfaces can
appear. A layer does not establish final pixel visibility or light ownership.
Other models use approximate bounding boxes. A miss still records the view.

#### Texture presets

Open **Texture presets** from the PT light finder. This is an on-demand authoring
tool. Normal play uses the saved map lights without scanning the scene.

For a new level, click **Preview level presets** to match all saved material
rules in a single scan. The preview uses the settings saved for each material.
A **Material conflict** means two different rules claimed one light. Check
those individually. Use **Apply to map** to save the verified preview.

To update existing placements, open **Review saved lights** after a scan or
during preview. **Select unlinked** includes older automatic placements and
can also include hand edits. Check the old and proposed shapes, sizes and
intensities, untick anything to preserve, then choose **Preview checked**.
**Also include all new matches** brings in the new lights from that scan.
Reviewing a new set replaces the current preview. It never writes the map
profile until you apply. Off lights, spheres and manual pairs stay protected.
Changing an existing link to a different material requires individual review.

To suppress panel illumination while preserving an existing light, leave
**Suppress linked panel lighting** on, scan the material, open **Review saved
lights**, then enable **Link panels only (keep existing light settings)**.
Check the unlinked lights and use **Preview checked**. Outlines in this mode
show the original artwork. Each light needs the same number of panels as its
existing grid. **Apply to map** saves verified links without moving the light
or changing its beam or power.

For a new material, pick it, adjust the rule and choose **Save preset + preview**
to save the rule globally and try it on this map. **Preview material** tries
the current settings without saving the global preset. The detailed controls
are below.

1. Choose **Pick in world** and click a luminous face outside the panel, aim
   and choose **Pick center**, or filter the list by material or emission image.
   The list shows the eligible face count and a star for saved presets. The key
   combines the effective material, native emissive stage index and image name.
   Breakable strips such as `striplight3_break` have their own entry with
   both image bindings. A new preset starts on Rectangle if the scan found
   stretched faces. Existing presets keep their saved shape.
2. Choose **Disc** or **Rectangle**. Size is a percentage of the face along
   its texture axes. A disc uses the shorter side. For the Mars City round
   downlight, 62.5% of a 16-unit face gives a 10-unit diameter. Set clearance
   along the face normal, maximum matching distance and beam controls. Use
   **Flip normal** for reversed faces. Ctrl+click a number to type it.
3. **Save global preset** writes the rule under the private save root in
   `pt/lights/presets.txt`. Choose it on another map to reuse it. Deleting a
   rule leaves all previously applied map lights intact.
4. **Scan map** checks all comparable faces of this material. Green indicates
   new lights, blue indicates protected entries and yellow indicates a blocked
   match. Read the reason in the results list. Select a row to highlight the
   aperture and its line to the native light. **Group regular arrays** combines
   complete rectangular grids sharing a light, up to 8 by 8. The intensity is
   split unless **Per cell** is enabled.
   After picking a face, **Scan picked panel only** lets you review it on its
   own if neighbouring panels form an irregular group. Check that the light
   should serve just that face. Near ties and blocked paths still stop the match.
   If the closest light was deliberately disabled, enable **Skip lights saved
   as off** and scan again. This ignores disabled and zero-intensity PT
   overrides for matching only. Scripted flicker does not change the choice.
   Check the proposed next light before applying.
5. **Suppress linked panel lighting** starts checked for a new editor session.
   This option applies to the next scan and preview. It keeps the artwork
   visible to the camera and exact mirrors. The corresponding analytic light
   supplies the lighting. The link uses the original panel, so a smaller disc,
   clearance or a different beam does not change which triangles are linked.
   Each array cell links to its original face. The preview shows how many
   panels the submitted scene resolved and lists unresolved lights by name.
   A single stage can change colour over time. A stationary rigid prop may
   switch between two images if the native stages use opposite comparisons
   of one entity parameter against the same value. Both triangles must
   resolve to the same two-stage row. Simultaneous layers stay unsupported.
   Apply requires every requested link in the preview.
   **Preview verified lights only** leaves incomplete lights and whole
   incomplete arrays out of the new preview. **Preview all, keep unmatched
   panels lit** keeps all proposed fixtures but drops suppression for each
   incomplete light or grid. Those panels can contribute extra illumination.
   Both actions create a fresh preview. Review it before applying.
6. **Preview selected** or **Preview all new** tries the proposed replacements.
   New-light previews preserve existing overrides and linked partners. To deliberately
   change a saved, active, unpaired planar light, use **Preview replacing
   selected**. Check the result and choose **Apply to map** to save the normal
   map overrides. **Discard preview** or closing the panel cancels the preview.
   A changed profile on disk blocks the write. Reload the map before retrying.

A stationary rectangle must have two triangles, four vertices, one
untransformed image or verified image switch and one full UV tile. A repeating image can
use an integer-shifted tile such as U from -1 to 0. Both triangles must
use the same tile. Clamped images require the original 0 to 1 range.
Separate rectangles can
share a material surface. The picker skips deformed flare meshes and
rejects connected, tiled, cropped and moving layouts. A round lens also needs a nearly square face. The picker and matcher use structural BSP visibility. Props
and animated obstructions can still hide a match. The nearest eligible
stationary light on the emitting side wins, with near ties and irregular
arrays held for manual editing. This is a geometric suggestion, not an
authored link. An explicit Apply stores the panel links in the map profile.
Only uniquely resolved pairs with the expected material, stage, image,
world corners and UVs receive the artwork flag. Unresolved geometry keeps
its normal emission. A missing or disabled analytic owner requests no
suppression. Changing the grid counts or switching to a sphere drops the link.
**Unlink panel lighting** and **Save PT override** restore mesh lighting
while retaining the edited analytic shape. Companion muting is separate.
Previously saved overrides stay unchanged until explicitly replaced.

#### Individual light controls

- Use **Disable light** and **Save PT override** to silence a duplicate analytic
  source. Re-enable and save to recover the shape and controls. The native
  script, sound, raster light and any emissive artwork continue unchanged.
- **Sphere** starts at the stock source position and size. **Sphere radius**
  adjusts the emitter radius from 0.25 to 64 world units while preserving
  total power. **Intensity** scales that power from 0 to 64. The cyan rings
  show its extent. Drag the translation gizmo or type X/Y/Z offsets relative to
  the native analytic origin, including the rotated light center. Zero offset
  restores its original position. Keep the sphere clear of nearby surfaces.
  **Legacy radius power** starts enabled to match the native brightness.
- **Rectangle** gives independent placement. The cyan outline is the aperture, the
amber line points out of the emitting side. Offset uses the native light origin and
local axes. Type local X/Y/Z offsets and pitch/yaw/roll degrees directly, or
choose **Move** or **Rotate** and drag the 3D handles. **Local axes** changes
the handles between world and fixture axes. Stored values remain relative to
the native light. Width and length are full spans in Doom units. Recess moves
the virtual source back from the aperture.

- **Disc** uses the same placement, beam, field and recovery controls, with a
  diameter and circular aperture. Roll rotates the grid axes.
- **Array** places 1 to 8 lights along each local axis for rectangles and
  discs. Spacing is measured between centers in world units. For a pair
  64 units apart choose X count 2, Y count 1 and X spacing 64. The gizmo
  stays at the midpoint. A grid shares the intensity by default. **Full
  intensity per light** multiplies total power by the cell count. All cells
  inherit the same native color, animation, portal membership and power switch.
  Each cell costs a light slot. If the whole array cannot fit at capture, the
  native light remains active instead. Keep a grid within the original light's
  area. Manual aperture pairing requires a single rectangle. Texture presets can also link discs and grids.
  Unpair before changing to an array or disc. Emitting artwork stays active
  unless separately adjusted.

Fresh rectangle and disc conversions start at **12 units of recess**, **12× intensity**,
a **37-degree beam**, **Auto field** and **100% recovery**. Switching between
rectangle and disc keeps your adjustments. Saved overrides retain their settings.

An intensity of 1 uses a common power reference. Both shapes retain native
colour, sound or time animation and scripted switching. **Legacy radius power**
restores the stock sphere's radius-dependent power. Existing edits keep that
setting until you uncheck it and save the individual light. Equal geometry and
intensity now give equal output for equal animated RGB in the common mode.

**Preview captured** confirms native capture. **Submitted light peak** shows
the last committed frame's peak RGB before beam shaping. Zero means no active
analytic record that frame. Input peak is the animated, radius-independent
reference. Legacy gain shows the old size multiplier when the input is nonzero.
These values do not include visibility, reflections or other lights.

For Delta 5, filter for light_13. The map also defines light_5399 targeting it.
If their live sound link is present, enable **Mute linked stock light** on
light_13. Once the renderer confirms the mute, choose **Save PT override**.
The mute persists across reloads. To undo, uncheck and save, or remove
light_13's override. Discard restores the last saved settings. The companion's
panel artwork, sound and script state are untouched. A mute requires a stock
companion and an unpaired rectangle. Remove the mute before making a separate
override on the companion.

The aperture border turns red at a detected intersection. The check combines
sideways crossings with nine samples just in front of the aperture. It detects
samples inside solid map space and looks up to 8 units ahead for a ceiling
or other surface the panel has slipped behind. Flush placement is allowed.
Thin objects between samples may be missed. The warning can lag a drag by
one frame. Animated, procedural and translucent geometry is skipped. Cutout
triangles are checked without sampling their alpha.

- **Beam (50%)** sets the full width at half intensity before the recess.
  With **Auto field**, 120 degrees is diffuse and 15 degrees is the tightest beam.
- **Field (10%)** sets the full width at one tenth of peak intensity.
  Drag or Ctrl+click to set it independently. Manual angles use 0.5-degree
  steps. Field stays at least one degree wider than Beam and can reach 170
  degrees. **Auto field** restores the original curve for that beam width.
  Hover over the plot for intensity versus angle from the centre. Amber dots
  mark the beam and cyan dots mark the field, before geometric clipping.
- **Recovery** sets the percentage of blocked power redistributed into the
  remaining beam. New fixtures default to 100%. Zero keeps the absorbing
  baffle. At 100% the fixture aims
  for the same total output as a flush panel, subject to rounding and a 64x
  recovery gain limit. The editor warns when this limit prevents full recovery.
- **Output** estimates escaped power relative to the intensity-scaled input,
  before scene shadows. **Peak** compares on-axis radiance with the diffuse,
  flush panel at the same intensity. Neither is a screen brightness reading.

For a focused light try a 60-degree beam and 70-degree field at intensity 1.
Increase Field to 110 degrees for softer spill at the same beam width.
Lower any intensity previously increased to compensate for a deep recess.
The optional tags after recess are `beam 60 100`, `field 70`, `fixed` (common power), and
`panel` or `mute light_5399` in that order. Existing rows without a beam use 120 degrees and zero recovery. The
profile remains text. Older builds reject rows with these new fields.

**Save PT override** writes only the current map's small text profile.
**Raster controls** and **Resume PT draft** preserve the current preview while
you inspect the same light. **Discard**, closing the editor or changing selection
drops the draft. **Reset PT to stock** previews the unmodified native source.
Click **Save reset to stock** to remove its saved override, or **Discard** to undo.
Use the PT buttons only. The native editor still has its own separate map operations.

For an independently emitting face, align the aperture first and enable **Pair aligned
emissive quad**. The pair needs two admitted, non-layered triangles on one surface
with all four corners matching to 1/16 unit. Wait for confirmation before saving.
An ambiguous, missing or unsupported pair falls back to stock. Do not leave a second
emitter under an unpaired rectangle. On a script switch the analytic light follows
the native light. The authored artwork still uses its own material logic.

Profiles live in `base/pt/lights/<map>.v1` under the private save folder. The developer
launcher uses `build/pt-profile/save` for normal play. To share edits copy just the named
profile between matching maps while the game is closed. A conflicting disk edit
prevents saving until reload. Files allow up to 4096 entries, including 16
manual pairing requests, up to 4096 preset faces in total and at most 1 MiB. A bad profile is ignored as a unit.

For a visual check on stock Mars City, try the maintenance NPC by the computer cart
(`tim_func_static_1557`). The two nearby 16 × 4 brush faces are at
(-1302, -1088, 320) and (-1248, -1034, 320). The following example for
`game/mars_city1.v1` uses those brush planes and the entities' local axes.
It is an opt-in test placement. Confirm the actual pairing and alignment in the
map before judging lighting. No profile is shipped or automatically enabled.

~~~text
pt-fixtures 1
# name rectangle x y z pitch yaw roll width length intensity recess [beam degrees recoveryPercent] [field degrees] [fixed] [grid nx ny dx dy perLight] [panel | mute name]
# name disc x y z pitch yaw roll diameter intensity recess [same options except panel]
# name sphere radius intensity [offset x y z] [fixed]
light_4791 rectangle 0 -96 -22 0 90 0 16 4 1 0 panel
light_4794 rectangle 0 -96 -22 0 90 0 16 4 1 0 panel
~~~

Compare straight on, looking across the short axis at grazing incidence, and in a
reflection. Raise recess from 0 to 2 and check the wall falloff and shadow edge.
An analytic-only source has no visible proxy. Switch to Stock and back, check a
scripted off/on event and reload the saved map before comparing performance.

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
For a supported alpha-tested world or rigid surface, **Cutout shadows** sets
how direct lighting passes through the mask. **Auto (both sides)** tests the
same coverage and cutoff from either direction, even for a material with
`noShadows`. **Native** keeps the original face and shadow rules. **Disabled**
lets direct light through. These edits leave camera and reflection sidedness
unchanged. Entity-level suppression still applies. Animated UV effects,
particles, smoke, decals, viewmodels and skinned geometry retain their existing
rules. The optional text field is `cutoutShadow native` or `cutoutShadow off`.
Omitting it restores Auto.

Use **Save edits** to persist cutout shadows, roughness, metalness and base-color tint under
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
reference for legacy materials until a Metalness Override is baked. Camera
and reflected hits use the same specular estimate, including the full range
of doubled specular brightness for bright highlights.

PT decodes sRGB base color to linear light for native RMAO and RMAOD
materials and for regular legacy diffuse textures on opaque and cutout
surfaces. The conversion follows YCoCg unpacking and any artwork tint or
replacement albedo. Camera and reflected hits use this color for diffuse
shading and metallic reflectance, including metalness overrides. A 50% gray
input gives about 0.214 linear reflectance for a pure metal. RMAO channels
are data, so 0.5 roughness stays 0.5. The legacy specular estimate, alpha
keys and emission use their original inputs. Legacy flow and iris tints,
GUI surfaces and additive artwork keep their existing color handling.
Exported albedo PNGs stay in sRGB.

Typed RMAO(D) retains authored metalness, AO and optional displacement.
Both native maps and exported response maps preserve perceptual roughness
below 0.05. Zero can select a mirror reflection on eligible opaque primary
hits with `r_PTreflectionquality 1`. Sampled glossy reflections still limit
the minimum GGX width for numerical stability.

The editor exports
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
