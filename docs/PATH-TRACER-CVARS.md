# Path tracer CVars

This is the reference for project-specific path-tracer controls, the standard play profile, and supported diagnostics. See the [build and launcher guide](PATH-TRACER-USAGE-AND-CVARS.md) for commands and capacity settings.

**Engine default** is the registered value before startup arguments and configs. **Profile value** is what the [standard launcher](../tools/pt-baseline/PlayEnpro.py) or [Enpro.cfg](../tools/pt-baseline/Enpro.cfg) selects. The same profile applies when the launcher selects another map. **Startup** settings take effect after relaunch. The [direct RT executable](PATH-TRACER-USAGE-AND-CVARS.md#direct-windows-install) starts with `r_pt 1`, `com_smp 0`, Vulkan and the compiled-world profile. It archives the public `r_PT*` display and lighting controls below in `Saved Games\id Software\RBDOOM 3 BFG RT\base\D3BFGConfig.cfg`. The diagnostic renderer switch `r_pt`, action `r_PTlutreload`, developer paths and probes remain session-only.

On direct launch the engine applies its defaults, `default.cfg`, the saved config, `autoexec.cfg` and final command-line overrides in order. Later player-profile loading leaves the local PT choices intact. The guarded developer launcher uses a different profile and `+safe`, which skips the saved config.

## Public controls

| CVar | Type and values | Engine default | Profile value | When it takes effect | Purpose |
|---|---|---|---|---|---|
| `r_pt` | Boolean `0` or `1` | `0` | `1` | Next joined frame | `0` selects raster. `1` selects PT. PT requires a compatible Vulkan device, `com_smp 0`, and the PT profile. Returning to PT prepares the current native world again. |
| `r_PTdlssrr` | Boolean `0/1` | `0` | `0` | Next PT frame | Enables DLSS Ray Reconstruction on supported Windows Vulkan builds. Set `-DPT_STREAMLINE_ROOT=<local SDK path>` to the matching signed Streamline 2.14.16 package containing `include` and `bin/x64`. Leave the CMake path empty for ordinary PT without the provider. |
| `r_PTdlssrrmode` | Integer `0` to `3` | `0` | `0` | Next PT frame | Selects `0` Full resolution, `1` Quality, `2` Balanced or `3` Performance. Reduced modes use the SDK-recommended render size and retain display-resolution output. The selection takes effect when RR is enabled. Extent changes reset pixel history. On failure the current frame uses its ordinary HDR beauty and later frames return to display-sized PT when allocation permits. |
| `r_PTdlssfg` | Boolean `0/1` | `0` | `0` | Startup opt-in. Live off/on after plug-in load. | Experimental 2× DLSS Frame Generation. Requires active RR and an Immediate Vulkan swapchain with a shared graphics/present queue (`r_swapInterval 0` and `r_vkPreferFastSync 0`). Accepted FG frames use alpha-over for compatible additive HUD artwork. Continuous in-engine shots can generate frames when their foreground composition is compatible. Hard camera cuts reset history and present a real frame before generation resumes. Off and ineligible frames use stock blending. |
| `r_PTreflectionquality` | Boolean `0/1` | `1` | Engine default | Next joined PT frame | `1` keeps deterministic opaque mirrors (roughness at or below 0.001) and extended glossy bounces. `0` uses sampled GGX and the normal two-step path, so polished surfaces can look noisier and repeated reflections can be darker. Savings depend on the view. Both keep per-triangle materials, live emission and actual sampled specular hit distances for RR. Switching resets path and RR history. Glass and raster are unchanged. |
| `r_PTanalyticscale` | Float `0` to `100` | `1` | Engine default | Next joined PT frame | Multiplies evaluated analytic light radiance, including native light animation and muzzle lights. |
| `r_PTemissivescale` | Float `0` to `100` | `1` | Engine default | Next joined PT frame | Multiplies ordinary material emission in direct and reflected views and in sampled lighting. Also controls the direct picture of supported luminous cards and first-hit diffuse spill from supported live additive world cards, diffuse spectrum-writing emission, and current-frame diffuse spill from receiver-bound additive decals. Native analytic lamps use their independent gain and can contribute alongside the artwork. The scripted spectrum reveal uses its native stage timing and gain independently of this multiplier and of the ordinary analytic gain. |
| `r_PTscreenbrightness` | Float `0` to `100` | `1` | Archived | Next joined PT frame | Scales linear live world-screen RGB and its reflections, plus the on-weapon GUI image, independently of material emission. Supported world screens cast first-bounce diffuse light using their last completed picture, even after picture eviction. A screen starts dark until its first completed draw. Hidden or removed owners stop casting immediately. Off-camera animation without a new picture keeps its last measured colour. Embedded movies use the supported GUI blend stages. Standalone video uses one ambient replacement stage on a planar opaque surface with explicit UVs. `0` removes screen RGB and spill while retaining authored transmission to the housing or background. Completed first-person displays also light the visible housing of their own weapon. The authored weapon GUI lamp uses the separate analytic light path. |
| `r_PTscreenviewclamp` | Float `0` to `100` | `0` | Engine default | Next joined PT frame | Optional maximum gain for directly viewed world-screen artwork, including embedded movies and standalone video. `0` disables the cap. Screen transmission, reflections, sampled spill and first-person weapon displays use their existing settings. |
| `r_PTemissiveviewclamp` | Float `0` to `100` | `0` | Engine default | Next joined PT frame | Optional maximum gain for the camera-visible emission of ordinary materials and supported luminous cards. `0` disables the cap. It limits `r_PTemissivescale` before profile calibration, preserving the emissive-map contrast setting. Sampled lighting, reflected emission, decals, special light bodies and sky use their existing paths. |
| `r_PTemissivemapcontrast` | Float `0` to `1` | `1` | Engine default | Next joined PT frame | Reduces the baked halo in native emissive maps for visible, reflected and sampled light. `1` applies full halo reduction while preserving bright cores and the stage's tint. Set `0` to restore the original signal. A change resets PT lighting history. |
| `r_PTskyboxscale` | Float `0` to `100` | `1` | Engine default | Next joined PT frame | Multiplies authored aperture radiance in camera and bounce rays, and any configured environment radiance. True misses in the compiled profile are dark. |
| `r_PTglass` | Boolean `0` or `1` | `1` | Engine default | Next joined PT frame | Enables ordinary thin panes, supported skinned lens filters and single-filter opaque mirror subviews. Mirrors keep real surface depth and motion. The terminal reflection sees the local player’s posed world body and bound skinned attachments, excluding the first-person viewmodel. At `0` the opaque substrate remains visible. Thin panes use neutral transmission, angle-dependent reflection, smooth mesh or authored lighting normals, supported alpha cutouts, and accepted nearby lights. |
| `r_PTtransientcards` | Boolean `0` or `1` | `1` | Engine default | Next joined PT frame | Composites supported additive, alpha-over, inverse-RGB and local destination-alpha stages from sprite, tube and flare meshes, native sprite/beam models, live puffs and trails, placed or spawned particle models, and mesh-surface particle deforms after reconstruction. Alpha-over smoke uses authored texture alpha and unshadowed local diffuse lighting. Particle snapshots apply authored sprite deformation once. Rigid meshes include late two-sided additive shells and front-facing scrolling additive layers. Supported lit particles, posed surfaces and front-facing translucent rigid shells use their authored bump, diffuse, specular and additive stages with bounded, unshadowed projected point lighting. Luminous stages receive the same direct-view gain and profile calibration as ordinary emission. Smoke, filters and appearance-only indicators keep their native blend roles. Native lights and eligible artwork-driven effect lights supply spill independently of this toggle. |
| `r_PTliquidpools` | Boolean `0` or `1` | `0` | Engine default | Next map load | Shades supported wet blood decals as a pigmented reflective film on their existing opaque receiver. Overlap uses the strongest coverage once. The film filters the diffuse colour and reflects without a metallic tint. Fully coated areas use the mirror path at `r_PTreflectionquality 1` and sampled gloss at `0`. Existing dry decals are used at `0`. |
| `r_PTglassdistortion` | Boolean `0` or `1` | `0` | Engine default | Next joined PT frame | Requires `r_PTglass 1` and a supported lighting normal. Projects the bump to the background depth to displace transmitted HDR after reconstruction, up to 12 display pixels. Surface and foreground checks keep the original sample where a shift crosses a boundary. |
| `r_PTglassreflectionlighting` | Integer `0` to `2` | `0` | Engine default | Next joined PT frame | Controls analytic lighting at the reflected surface. `0` uses flat-lit albedo and authored emission. `1` adds up to two unshadowed local lights. `2` uses the same light budget and traces one shadow ray for the strongest valid contribution. |

Use the exact names above in the console, for example `r_PTemissivescale 0.5`. A multiplier of `1` preserves the profile calibration and `0` removes that class's radiance. The profile uses `r_lightScale 3` for the native light calibration and `emissive_scale 4` in [Enpro.json](../tools/pt-baseline/Enpro.json). Changes to the analytic, material emission, sky, or screen multiplier reset reservoir and NEE-cache history while keeping geometry and material bindings resident. The multipliers apply only to PT.

For example, set `r_PTscreenbrightness 5` and `r_PTscreenviewclamp 1` for 5× screen spill where supported and 1× directly viewed artwork. `r_PTemissivescale 5` with `r_PTemissiveviewclamp 1` gives the same split for ordinary material emitters. The two caps act independently, retain hue and contrast, and never raise a gain already below the cap. Camera-visible emission still goes through the current exposure and tone mapper.

The world and first-person pictures share 16 atlas tiles and a budget of eight redraws per frame. See [PT world screens](PT-WORLD-SCREENS.md) for supported composition and lighting.

For supported additive artwork with a proven powered stage, PT suppresses the synthesized diffuse colour. The artwork colour is available at zero physical emission gain or when every eligible stage is proven unpowered, wherever existing coverage accepts the surface. Materials with ambiguous shared animation keep their previous diffuse response. Authored diffuse and explicit base-colour edits retain their own values.

Use `r_pt` in place of the retired `r_cleanStaticRenderer` and `r_PTskyboxscale` in place of the former absolute `r_pathTracingSkyCubeBrightness` control. Switch to `r_pt 0` before enabling `com_smp`. [Public registrations](../neo/renderer/clean/ConnectedStaticRenderer.cpp#L50)

### Decals and wounds

`r_PTliquidpools` controls wet film. Dry impact marks and supported MD5 wounds work with it off. To isolate them, use the existing renderer switches `r_skipDecals 1` for projected marks or `r_skipOverlays 1` for posed wounds. Both default to `0`. These switches can also affect raster drawing. A skipped impact can expire before the renderer processes it.

The permanent artwork budget is 16,384 source triangles at map load. Those triangles share up to 4,079 receiver charts. Projected marks and wounds use a separate pool of up to 8,191 receiver charts and 65,536 rows per bank. One wound can span hundreds of mesh triangles. Overlapping impacts can share a chart but still consume additional rows. Wounds keep their impact UVs on the deforming mesh and use clamped pigment, without liquid film.

### DLSS startup and FPS display

To select Quality, enter `r_PTdlssrr 1` and `r_PTdlssrrmode 1` in the console. For frame generation on supported hardware use `r_PTdlssfg 1`, `r_swapInterval 0` and `r_vkPreferFastSync 0`, then relaunch. FG requires immediate presentation, which can tear. The local config owns both presentation settings so a late player-profile load cannot change the selected presentation mode. All three settings are archived independently. Missing support leaves your requests in place and uses the available rendering path. When starting from the standard launcher, `--fps 2` enables the statistics panel and bare `--fps` selects the rendered-FPS overlay.

```powershell
python -B .\tools\pt-baseline\PlayEnpro.py --launch --fps 2 --extra-cmd 'set r_PTdlssrr 1' --extra-cmd 'set r_PTdlssfg 1' --extra-cmd 'set r_swapInterval 0' --extra-cmd 'set r_vkPreferFastSync 0'
```

The statistics panel keeps rendered FPS and CPU/GPU timings. Its SDK rate covers the last settled 120-rendered-frame window. It reports measured 1× as inactive, and clears the rate when FG is off, paused, unavailable, or still measuring. The SDK rate comes from Streamline's present counter.

Old `r_PTrayreconstruction` writes still accept `0` (disable RR), `1` (Full resolution and enable RR) and `2` (Quality and enable RR). Old `r_PTframegeneration` writes control `r_PTdlssfg`. Writes through `set` or the console apply in order, including startup `+set`.

## PT colour grading

| CVar | Type and values | Engine and profile default | When it takes effect | Purpose |
|---|---|---|---|---|
| `r_hdrAutoExposure` | Boolean `0` or `1` | `0` | Next PT tonemap | `0` uses fixed exposure without metering. `1` adapts to scene luminance on rendered PT frames. |
| `r_exposure` | Float EV, `-4` to `4` | `0.5` | Next PT tonemap | Archived. Each +1 EV doubles gain before the tone curve. In manual PT, EV `-1` gives unity gain. In auto PT this offsets the metered gain. |
| `r_PTtonemap` | Integer `0` or `1` | `0` | Next PT tonemap | Selects ACES (`0`) or Minimal AgX Default (`1`). |
| `r_PTcontrast` | Float `0` to `2` | `1` | Next PT tonemap | Contrast about 0.5 after tonemapping. |
| `r_PTsaturation` | Float `0` to `2` | `1` | Next PT tonemap | Saturation after contrast. `0` gives greyscale. |
| `r_PTlut` | String, VFS path relative to `base` | Empty | Next PT tonemap | Selects a PNG strip in display space. Set to `""` to disable. |
| `r_PTlutreload` | Boolean `0` or `1` | `0` | Next PT tonemap | Set to `1` to reread the selected PNG. Clears itself after processing. |

The strip has `N` blue slices across its width. Each slice is `N` red
columns by `N` green rows, with black at the top left of the first slice
for an identity strip. Use width `N*N` and height `N` with `2 <= N <= 64` and
a file no larger than 2 MiB. For the isolated launcher, put loose PNGs under
`build/pt-profile/runtime/base`. For example, use
`r_PTlut "textures/color_grading/mars.png"`. An unreadable or invalid strip
disables the LUT and reports a warning. Select another path or use
`r_PTlutreload 1` after repairing the file.

Use `r_PTtonemap 1` for AgX Default or `r_PTtonemap 0` for ACES. Both use
`r_exposure` and adapted luminance. AgX maps the exposed HDR directly with
its own highlight roll-off. Contrast and saturation work in display-linear
space, followed by the PNG lookup in display space. HUD elements are drawn
afterward, and F10 records the composed result. Raster keeps its native
tonemap.

## Profile settings

The standard launcher sets these as part of its renderer configuration. Direct startup uses the same compiled-world, authored light, emission, sky, muzzle, BSP reuse and image staging values. Its capacity profile is built into the executable. The private JSON override and isolated inventory roots belong to the developer launcher.

| CVar | Type and values | Engine default | Profile value | When it takes effect | Purpose |
|---|---|---|---|---|---|
| `r_cleanStaticConfig` | String, relative runtime file path | Empty | `enpro-admission.json` | Startup | Selects the staged JSON renderer configuration and capacity limits. |
| `r_cleanCompiledWorldOnly` | Boolean `0` or `1` | `0` | `1` | Startup | Selects the unified compiled-world path with dynamic rigid and skinned entities. |
| `r_cleanCompiledAuthoredLights` | Boolean `0` or `1` | `0` | `1` | Startup | Captures native analytic lights from the loaded render world's live light definitions. |
| `r_cleanCompiledEmission` | Boolean `0` or `1` | `0` | `1` | Startup | Enables compiled surface emission and static-area emitter sampling. Requires compiled world and authored lights. |
| `r_cleanCompiledVisibleSky` | Boolean `0` or `1` | `0` | `1` | Startup | Enables authored sky cubemap apertures for primary and indirect lighting in the compiled world. |
| `r_cleanCompiledMuzzleLight` | Boolean `0` or `1` | `0` | `1` | Startup | Identifies the local first-person muzzle light for native capture and reporting. |
| `r_cleanLightBspReuse127` | Boolean `0` or `1` | `0` | `1` | Live | Reuses cached BSP light-area candidates when native light shape data matches. |
| `r_cleanLevelImageStaging` | Integer `0` to `2` | `0` | `2` | Startup | `0` disables the level staging hook, `1` reports, and `2` also trims completed reusable Vulkan upload chunks at level-load boundaries. |
| `r_cleanComposedCapture` | Boolean `0` or `1` | `0` | `1` | Startup | Enables `cleanCaptureComposed` in the isolated compiled profile. The command saves a composed PNG and matching camera pose. |
| `com_cleanProfileComposedF10` | Boolean `0` or `1` | `0` | `1` | Startup | Defaults F10 to composed capture after the isolated profile config loads. |
| `fs_inventoryAssetPath` | String, directory path | Empty | Installed root selected by `--assets` | Startup | Selects the read-only native asset root. |
| `fs_inventoryWriteRoot` | String, directory path | Empty | `build/pt-profile` | Startup | Limits isolated profile writes to this root. |

## Diagnostics

These project diagnostics are Boolean startup controls. Each defaults to `0` and the standard launcher leaves it off unless stated below.

| CVar | Purpose |
|---|---|
| `r_cleanWarmTiming127` | `--warm-timing` sets `1`. Records a bounded Windows warm timing sample to `clean-warm-timing127.jsonl` in the isolated save directory. |
| `r_cleanCompiledGpuBreakdown` | Adds GPU pass durations and CPU capture slices during warm timing. `spatial_present_us` is included in reuse. `optics_us` covers the separate glass, screen and card compositor. CPU slices cover posed updates, projected charts, screens, cards and light capture. `effect_lights_us` is a subset of light capture, alongside the active effect and draw counts. |
| `r_cleanWarmDeferReports127` | Defers routine successful geometry and registration reports during the warm timing window. |
| `r_cleanCaptureProfile` | Enables native capture counters and per-attempt geometry diagnostics. `cleanStaticProfile` reports aggregate CPU counters. |
| `r_cleanNativeCoverage` | Writes `clean-native-coverage.jsonl` at map admission in an isolated compiled session. Reports native spawn and CPU admission outcomes. |
| `r_vkPipelineCache127` | Enables the private Vulkan startup-cache experiment for a verified configuration. The standard launcher explicitly sets `0`. |

## Related engine settings

| CVar | Engine default and profile value | Timing and persistence |
|---|---|---|
| `r_graphicsAPI` | Fixed at `vulkan` in the RT build, even with `+set r_graphicsAPI dx12` or `r_pt 0`. | Read-only, including video restart. |
| `com_smp` | Boolean `1` by default, profile `0`. PT uses the joined foreground game thread. | Live, session only. |
| `r_lightScale` | Float `0` to `100`. Both default and profile use `3`. The native calibration applies in raster and feeds PT analytic capture before the PT multiplier. | Live, archived. |
| `r_skipGuiShaders` | Integer `0` to `3`. Engine default `0`. The launcher leaves it unset. | Live, session only. `1` skips the native surface GUI route and PT first-person GUI pictures. PT world-screen pictures have their own producer. |
| `fs_basepath` and `fs_savepath` | Empty registered strings. The launcher selects `build/pt-profile/runtime` and an isolated play or smoke save directory. | Startup, session only. |
| `fs_buildresources` and `fs_copyfiles` | Boolean `0` by default and in the profile. | Startup, session only. |
| `r_vidMode`, `r_fullscreen`, `r_windowWidth` / `r_windowHeight` and `r_customWidth` / `r_customHeight` | Defaults `0`, `0`, and `1280×720` for both size pairs. Profile uses custom mode `-1`, windowed `0`, and `2560×1440` for both pairs. | The launcher applies them at startup. Archive settings. |
| `r_useParallelAddModels` and `r_useParallelAddShadows` | Boolean and integer `0` to `1` respectively. Both default to `1` and the profile sets both to `0`. | Live, session only. |
| `r_useValidationLayers` | Integer. Default `1`, profile `0`. `0` disables validation, `1` enables NVRHI validation, and `2` enables backend validation as well. | Startup, session only. |
| `com_allowConsole` | Boolean `1` by default. The launcher also sets `1`. | Startup, session only. |
| `com_showFPS` | Integer `0` by default. Bare `--fps` selects `1`. `--fps 2` enables CPU and GPU timings plus measured Streamline FPS and FG status. | Live, archived. |
| `logFile` | Log modes `0` to `2`, default `0`. The launcher selects `2` for `--smoke`. `1` buffers the log and `2` flushes each print. | Live, session only. |
