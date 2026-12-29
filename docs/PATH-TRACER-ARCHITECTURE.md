# Unified Path-Traced Renderer Architecture

The Windows path tracer retains scene resources across frames.

The renderer runs on **Vulkan + NVRHI** (`com_smp 0`, single-threaded foreground submission) with ReSTIR/path-tracing shaders compiled from `neo/renderer/clean/shaders/` and live C++ runtime glue under `neo/renderer/clean/`.

---

### Finding the implementation

Start in `neo/renderer/clean/`. The implementation includes below stay in their
owner's translation unit. This keeps private types local and preserves initialization
order and the lifetime of renderer state.

| Concern | Entry point and boundary |
|---|---|
| Frame submission | `ConnectedStaticRenderer.cpp` joins the native view and submits the frame. `WorldScreenCapture.inl` ranks picture leases separately from persistent light ownership. `ComposedCapture.inl` owns F10 readback and `FrameDiagnostics.inl` handles optional debug output. |
| GPU resources | `ConnectedStaticGpu.cpp` records work. `ConnectedGpuPipeline.inl` owns map resources and pairs pass layouts with shader variants. `WarmGpuRecord.inl` stages speculative work and separates rollback from submitted ownership. |
| Retained scene | `NativeRetainedScene.cpp` stages owners. `NativeFactoryBindings.inl` checks registered sources and selector ranges. `NativeSelectionInputs.inl` accounts for selected dependencies before reservation in `NativeRetainedDependencies.cpp`. |
| Material data | `StaticWorldPrepare.cpp` uses `PreparedMaterialUvs.inl` for plane allocation and reuse, and `PreparedMaterialEncoding.inl` for shader-facing rows. |

### Shader inputs and provenance

`neo/shaders/CMakeLists.txt` declares the shader target and dependencies.
`tools/pt-baseline/BuildPtShaders.py` uses the `recipes` in `shaders/Package.json`
and compiles sources from this checkout. Its `files` hashes, source root and
recipe-source hashes record historical import metadata. They do not attest to the
current files. `PrototypePrimaryRuntime.json` and `PrototypeMaterialSelection.json`
also describe earlier sources. The runtime does not need the prototype checkout.

An `OfflineStage` in `runtime/OfflineRenderer.h` still loads live pipelines.
The material and reuse modules with `probe` in their filenames are imported by
active shader stages. Check both the pass graph and compiled variants before
removing diagnostic code. See [third-party notices](../THIRD_PARTY_NOTICES.md).

## 1. Core Architectural Invariants

1. **Unified, per-surface material classification — never whole-model rejection.**
   Every surface on static map areas, rigid entities, and skinned MD5 entities is classified independently by `MaterialSurfaceClassifier` into `{NonDrawn, Opaque, Cutout, Sky, DeferredEffect}`, cached by `(idMaterial*, mutationVersion)`. An unsupported translucent, GUI, flare, or deform sibling never vetoes valid `Opaque`/`Cutout` sibling surfaces.
2. **No gameplay C++ class cohorts and no asset/entity-name whitelists.**
   Rigid entities, MD5 skinned entities, and analytic lights are driven directly from `idRenderWorldLocal` (`UpdateEntityDef` / `FreeEntityDef` / `entityDefs[]` / `lightDefs[]`) and `renderEntity_t` / `idRenderModel` / `renderLight_t` properties — never gated by gameplay subclasses (`idStaticEntity`, `idItem`, `idMoveable`, `idProjectile`, `idAI`, `idAnimated`, `idLight`) or seal-time visibility.
3. **Fast steady state (2–4 ms CPU target).**
   - `O(1)` dirty tracking on entity mutations; zero warm static area walks; zero repeat uploads of immutable geometry, material, or BLAS data after first sight.
   - Measured warm steady state on `game/enpro` (2560×1440, 600 frames over 10 s): **3.14 ms median** (`3.17 ms` mean, `3.52 ms` p95: `capture` 0.92 ms + `record` 2.11 ms + `submit` 0.10 ms), GPU median **14.63 ms**, with `warm_area_walks=0`, `blas=0`, `geometry=0`, `materials=0`, `skin_appends=0`.
4. **Memory discipline (12 GiB private-commit guard intact).**
   Prior GPU pipelines are drained and destroyed on `WorldUnloading()` with immediate NVRHI GC; CPU decoded/packed pixel buffers and duplicate arena vectors are freed immediately after Vulkan upload; completed NVRHI upload staging chunks are trimmed to a single 64 MiB chunk.

---

## 2. Subsystem Overview

### Per-Surface Material Classification (`MaterialSurfaceClassifier`)
- **Files:** `neo/renderer/clean/MaterialSurfaceClassifier.h`, `neo/renderer/clean/MaterialSurfaceClassifier.cpp`
- **Responsibilities:**
  - Classifies each `idMaterial` structurally (zero string/substring heuristics) into `NonDrawn`, `Opaque`, `Cutout`, `Sky`, or `DeferredEffect`.
  - Extracts diffuse, normal (eliding `globalImages->flatNormalMap`), specular, alpha-test coverage (supporting `SL_COVERAGE`, standalone alpha masks, and `MC_PERFORATED`), static UV matrices, and emissive stages.
  - Accepts a static, single-stage alpha-blended rigid picture only when the unmodulated stage and every BC3 mip prove full opacity. Its unlit picture is visible on the authored side and does not become a light or shadow caster.
  - Resolves authored eye layers on the same posed opaque head even when the surface disallows projected wounds. Wounds still require overlay permission.
  - Preserves living skinned coverage, including a conditional cutout. During a certified burn, the owner publishes the native mask, addressing and alpha thresholds. Primary and secondary hits use the lit core, optional unlit edge and holes without changing the mesh or registering a light.
  - Evaluates additive emissive stages (`blend add`) via `EvaluateEmissiveStageRgb` (`CleanEvaluateRegisters`), classifying both pure single-sided `blend add` meshes (e.g., armor shard/medkit LEDs, dispenser lights, commando eyes) and opaque-with-emissive surfaces (e.g., laptops, vending machines, swinging lamps, kiosks, panels) as physical emitters (`emissiveLightCandidate = true`, with `MaterialOpaqueEmitter` keeping opaque emitters physically reflective on secondary bounce rays), while keeping two-sided flares, beams, flames, deforms, decals, and vertex-colored particles in `DeferredEffect`.

### Shared Shading & Texture Cache (`UnifiedShadingCache`)
- **Files:** `neo/renderer/clean/UnifiedShadingCache.h`, `neo/renderer/clean/UnifiedShadingCache.cpp`
- **Responsibilities:**
  - Single unified material (`response28` / `coverage12` / `skyFlag`) and bindless texture table shared by static map areas, rigid models, and MD5 skinned models.
  - Deduplicates textures by `idImage*` and `(identity, revision)` and deduplicates identical material rows.
  - Resolves RGBA diffuse fallback when `YCoCg` is unavailable, BC3 RGBA coverage fallback for clamped cutouts, and RGBA emissive textures across `Emission`/`Diffuse`/`Specular` usages.
  - Immediately releases CPU decoded/packed pixel storage (`Image::ReleasePixelStorage()`) after synchronous NVRHI `cmd->writeTexture()` upload while retaining metadata and revision keys for zero repeat uploads.

### Static Map Areas (`BeginCompiledWorld` → `PrepareCompiledStaticWorld`)
- **Files:** `neo/renderer/clean/ConnectedCompiledWorld.inl`, `neo/renderer/clean/StaticWorldPrepare.h`, `neo/renderer/clean/StaticWorldPrepare.cpp`, `neo/renderer/clean/NativeEmission.cpp`
- **Responsibilities:**
  - Runs once on map activation (`BeginCompiledWorld()`), classifying every brush area surface through `GlobalMaterialSurfaceClassifier()` and encoding shading via `UnifiedShadingCache`.
  - Preserves visible sky apertures (`EncodeSkyMaterial()` with configured sky pool limits — minimum 256 MiB / 16 sources / 32 versions), textured emissive surfaces (gracefully capping NEE emitter triangles against `emissive_triangles` while keeping visual emission active), front/casting/non-solid/no-shadow cutouts, and per-surface `DeferredEffect`/`NonDrawn` omission.
  - Sealed sky apertures use the same directional cube and tint for primary visibility and inward-facing scattering hits. Scatter energy accumulates from fresh paths outside temporal and spatial sky replay. Finite shadow rays still pass through apertures.
  - Selects the `-visible-sky` shader pipeline unconditionally for unified compiled worlds so interior stock maps with `0` sky apertures load cleanly without missing shader variants.

### Unified Dynamic Rigid Entities (`UnifiedRigidScene` + `UnifiedRigidGpu`)
- **Files:** `neo/renderer/clean/UnifiedRigidScene.h`, `neo/renderer/clean/UnifiedRigidScene.cpp`, `neo/renderer/clean/ConnectedStaticGpu.cpp`
- **Responsibilities:**
  - Seeded from `world.entityDefs[]` at map activation and maintained incrementally via `O(1)` dirty hooks in `idRenderWorldLocal::UpdateEntityDef` / `FreeEntityDef`.
  - Covers every rigid `idRenderModel` (static props, doors, movers, items, pickups, moveables, projectiles, ejected brass/debris, world weapons) regardless of gameplay class or spawn time.
  - Lazily appends model geometry, materials, and model-space BLASes on first sight into a persistent GPU rigid arena (`UnifiedRigidGpu`). Dirty publications update TLAS transforms and visibility masks.
  - All emissive rigid surfaces (pure-additive pickups/lights and opaque-with-emissive props, both constant and live `parm`/`time`/`global`/`sound`-driven) reuse that lifecycle for mesh-light membership (`emissive_triangles = 16384`, partitioned with pure-additive emitters ahead of opaque emitters). Per-entity live RGB (`emitterTint`) is carried on `UptSceneInstance` (`MaterialRigidEmitterTint`) and unified across Primary, BSDF bounce, and NEE evaluation. Dynamic color changes and moving rigid emitters update in-place via a steady-membership fast path with per-flight partial buffer patches (preserving 2–4 ms steady CPU frame time).

### Unified MD5 Skinned Entities (`UnifiedSkinnedScene` + `UnifiedSkinnedGpu`)
- **Files:** `neo/renderer/clean/UnifiedSkinnedScene.h`, `neo/renderer/clean/UnifiedSkinnedScene.cpp`, `neo/renderer/clean/UnifiedSkinnedGpu.h`, `neo/renderer/Model_md5.cpp`
- **Responsibilities:**
  - Seeded from `world.entityDefs[]` and tracked incrementally via `UpdateEntityDef` / `FreeEntityDef` (covers NPCs, zombies, monsters, swinging MD5 chains/lamps, articulated figures, doors, first-person viewmodel hands/weapons).
  - Deduplicates immutable bind-pose vertex/index buffers by `(idRenderModelMD5*, SourceKey)` and material variants by `(model, skin, customShader)`.
  - `SkinnedTriangleTables.h` assigns one dense metadata range per distinct immutable material variant. Actors share its primary facts, hit routing and traversal policy while retaining independent poses, history, BLAS instances and visibility. The shader sees the stored row count. The active triangle limit counts every instance.
  - Each GPU flight reuses unchanged table ranges only after a successful submission. A different owner, offset or count requires fresh writes. Reordering can move ranges. A failed recording or submission leaves the affected flight without a reuse certificate.
  - Per-frame GPU compute skinning (`md5-skinning.spv`) writes compacted deformed vertices into flight-ring output pools (default `maxOutputVertices = 393,216`, `maxSlots = 256`) and builds/refits per-slot BLASes in world space, evaluating live per-entity emissive tints (`emitterTint`) consistently across primary and secondary hits.

### Unified Analytic World Lights (`CaptureCompiledLights` + `EvaluateNativeSphere`)
- **Files:** `neo/renderer/clean/NativeGameLight.cpp`, `neo/renderer/clean/NativeWorldAdmission.cpp`, `neo/renderer/clean/NativePortal.cpp`, `neo/renderer/clean/NativeLights.h`
- **Responsibilities:**
  - Walks all live `world.lightDefs[]` directly every frame — uniformly capturing map-authored `idLight`s, flickering/strobe/pulse/sound-driven lights, swinging projected ceiling fixtures, player flashlights, weapon muzzle/GUI/nozzle lights, imp fireball hand & projectile lights, AI/sentry robot muzzle flashes, burning barrels, explosions, and savegame-restored lights.
  - Preserves live animated light shader register evaluation (`CleanEvaluateRegisters` with `view.time[0]` and `light.parms.referenceSound`), respects `NativeLightSuppressedForView` and `idLight::IsHidden()` / `GetCurrentLightLevel() == 0`, and skips unsupported per-light rows without aborting the map.
  - Admits projected/spot lights (`!p.pointLight`) using frustum/target radius and relaxes the `NativePortal` bounds sanity limit to `1e6f` so large outdoor Doom 3 lights (e.g., `game/mars_city1`) work cleanly.

---

### PT light fixtures

An optional immutable per-map profile binds an exact authored name to a live light
owner after native register evaluation. Preview additionally pins the spawn identity.
Stock has no profile row. A disabled entry retains any saved shape but zeros
only the named analytic row before active indexing. Pairing and companion
muting are inactive while disabled. Sphere edits retain the current evaluated
source centre and scale radiance by intensity times the squared ratio of
stock to edited emitter radius. The global lighting controls and current
animation still apply. A changed fixture revision invalidates history.

The rectangle replaces that analytic row, preserving the native portal domain and
scripted RGB. New edits scale the single native RGB evaluation before the stock
sphere's radius multiplier, using the shared reference emitter area divided by
aperture area. Old profiles without the fixed tag retain sphere power. Native
influence radius still participates in sampling priority. The optional mute saves the linked light's authored
name on the replacement. Each capture checks the current sound link and both
owners before clearing the matched stock row. It updates the eligible count
and weapon dense index before packing. No saved handles or emitter pointers
cross loads. A missing link leaves the stock companion active. The profile
rejects conflicting overrides. Only confirmed mutes can be saved.

Array capture expands one native evaluation in the aperture's U/V frame.
Cell (0,0) keeps the native identity. Additional cells use bit 30 and
a six-bit (Y,X) suffix below the source slot, preserving the original
generation. They follow the sorted native prefix, before effect lights.
Native rows have priority. Overflow retains the whole stock source.
Grids inherit the owner's portal and influence policy. An array's
clipping overlay checks each cell once per selected edit revision.

The selected aperture requests a joined, read-only intersection check
against nearby static model triangles. The check uses borrowed surface
views, without instantiating dynamic models or exposing writable aliases.
Nine inset probes check solid BSP space. A short forward search compares
the nearest triangle winding at each sample to distinguish a surface the
aperture crossed from a separate obstruction facing it.
The editor reports accepted rectangle output only from a complete submission
matching its current preview revision.
The 112-byte analytic record carries planar bit 23, disc bit 21, outward normal,
area, width and twist in the two mesh-index words and recess in the second Doom
parameter. The radius is an area-equivalent ranking hint. The unsupported compact
format fails closed. A changed profile or pairing invalidates history against the
accepted predecessor. Replay also checks shape, endpoint and receiver support.

For discs the projected back opening has radius tR and is shifted in the
front plane. A contained projection uses concentric disc sampling. Partial
overlap uses two circular segments divided by their common chord. Choose
a segment by area, invert its area CDF with 18 bisections, then sample
the perpendicular chord. Replay checks both circles and uses the same
inverse overlap area. Beam recovery uses the coaxial disc view factor
for automatic fields and circular overlap versus ray angle for manual fields.

For automatic field width, compress the two outward ray slopes by 1/sqrt(g).
Writing mu = cos(theta), the directional radiance multiplier is
`g / (1 + (g-1)*(1-mu^2))^2`. Its cosine-weighted hemispheric integral
is pi for all g. Solve the half-intensity condition at half the requested
full angle using intensity proportional to mu times radiance. Compressing
slopes is equivalent to dividing aperture separation by sqrt(g) in the
aligned-rectangle diffuse view factor F. Recovery fraction e adds back
e*(1-F) of the input using a single gain across all surviving rays, rounded
down and limited to 64x. This is a fixture output model. It adds no rays,
mirror geometry, IES data or per-receiver compensation.

For manual field width, interpolate relative intensity in cosine space.
Two monotone cubics join the on-axis peak, 50% beam and 10% field knots.
A rational tail matches the slope at the field knot and tends to zero
intensity at grazing. Integrate intensity analytically to normalize power.
For a recess, integrate the azimuth-averaged aperture overlap against that
intensity by bounded quadrature at profile load or preview publication.
The per-frame capture reads the resulting packed word.

In automatic mode, bits 17-30 of padding0 carry (g-1)*512 and bits 3-16
carry (recovery gain-1)*256. The 15-degree minimum leaves bit 31 clear.
Manual mode sets bit 31. Bits 23-30 and 14-22 hold full beam and field
widths in half-degree steps. Bits 3-13 hold floor(32 + 160*log2(gain))
including normalization and recovery, rounded down by less than 0.44%.
Bits 0-2 keep their original history meaning.
Zero upper bits preserve the diffuse emitter. The proposal still samples
the entire clipped area. Apply beam gain to emitted radiance once per
direction, including on reconnection and glass probes. The portal domain,
light selection weights and proposal density stay unchanged. A beam
edit rejects incompatible history. Artwork visible in an ideal mirror
keeps its original material. The beam modifies analytic illumination.

Sampling follows the RTXDI uniform rectangle and area-to-solid-angle convention,
with fixture-local axes as in Remix. For receiver height h and virtual depth d the
projection scale is t = h/(h+d). Intersect the projected equal-size rear box with
the front aperture. The projected area is t² times the visible rear area. Sample
uniformly there and convert to solid angle with distance² / cosine at the front
endpoint. This also gives the rear-plane density along the same ray. Reject empty,
back-facing and degenerate supports. Visibility ends at the aperture. Existing
discrete light-selection weights remain in the estimator. Analytic sources are
NEE-only with no competing BSDF intersection. Glass highlights use a center probe.

Explicit pairing resolves against the admitted area and rigid triangle prefix
after capacity decisions. Only complementary triangles of the same owner and
surface qualify. Changes in topology, aperture or relevant rigid motion refresh
the match. Ambiguity restores the native analytic value before remapping. Bit 22
retains the triangle lookup and proposal probabilities, with a zero contribution
from paired triangle draws and continuous secondary emission. This can waste
proposals. The real primary artwork and singular mirror hits remain visible.
The renderer adds no geometry. Paired preview confirmation waits for an accepted
submission. Raster, projected card interactions and the native map remain separate.

CPU checks include the CTest target `renderer_clean_rect_fixture`, the independent
ray oracle in tools/pt-baseline/RectFixtureProjectionTest.py and the actual Slang
module control below. From a Visual Studio developer shell at the repository root
with the Vulkan SDK on PATH and the private build directory already created, run

~~~powershell
$shaders = "neo/renderer/clean/shaders/retained/neo/shaders"
slangc neo/renderer/clean/tests/RectFixtureSampling.slang `
    -I "$shaders/slang_upt03" -I "$shaders/slang_upt04" `
    -I "$shaders/slang_upt05" -I "$shaders/slang_upt_primary" `
    -target cpp -stage compute -entry testSampling -o build/RectFixtureSampling.generated.h
cl /nologo /EHsc /std:c++17 /O2 /Ibuild /Fo:build/RectFixtureSamplingTest.obj /Fe:build/RectFixtureSamplingTest.exe tools/pt-baseline/RectFixtureSamplingTest.cpp
.\build\RectFixtureSamplingTest.exe
~~~

## 3. Memory Management & Verified Footprint

### Memory Optimizations Active
1. **Clean teardown on reload/map switch:** `WorldUnloading()` calls `ResetGpuForWorldUnload()` (`waitForIdle()` → destroy `Pipeline`, retired buffers, sky pool, caches → `device->runGarbageCollection()`), preventing double-residency across reloads and map transitions.
2. **CPU pixel & arena release:** `Image::ReleasePixelStorage()` frees decoded/packed pixel vectors immediately after `cmd->writeTexture()` copies them to Vulkan upload staging (for both static and lazy dynamic textures), and duplicate static bulk CPU vectors on `plan->arena` are cleared once GPU upload completes (~640 MiB freed on `game/enpro`).
3. **NVRHI upload staging trims:**
   - `r_cleanLevelImageStaging = 2` trims completed `idImageManager::LoadLevelImages` upload chunks (typically trimming 1.6–2.0 GiB down to NVRHI's single 64 MiB default chunk) and `idRenderModelManagerLocal::TrimLevelModelStaging("map_ready")` checks model staging.
   - `TrimCompletedUploadPools()` in `RenderBackend_NVRHI.cpp` (`GL_StartFrame`) performs a one-shot trim on `backEnd.commandList` after cold-start and burst uploads (zero warm-frame cost when idle), trimming ~704–896 MiB back down to 64 MiB retained.

### Verified Footprint (`game/enpro`, 2560×1440, 12 GiB Guard Active)
- **Peak private commit:** **8.81 GiB** (down from **10.43 GiB** baseline; reload peak **8.84 GiB** with zero reload spike).
- **Steady-state private commit:** **7.86 GiB** (`8,049 MiB`), working set **811 MiB**:
  - **Clean renderer GPU (`clean_gpu_total`):** **3.14 GiB** (`3,219 MiB`) — `OfflineResources` targets/reservoirs `1,090 MiB`, GPU buffers `804 MiB`, static textures `323 MiB`, dynamic textures `314 MiB`, skinned GPU buffers/BLAS `287 MiB`, static geometry/material buffers `~290 MiB`, rigid arena `100 MiB`, static/rigid BLAS+TLAS `12 MiB`. All freed on `WorldUnloading()`.
  - **Native engine + Vulkan/NVRHI baseline (`after_unload`):** **5.05 GiB** (`5,166 MiB` private commit; `3,332 MiB` device-local VRAM for native 3,719 stock level images + native framebuffers/shadowmaps/vertex cache; `571 MiB` host-visible Vulkan pools incl. 64 MiB default upload chunk; ~1.26 GiB native CPU engine/game/sound/AAS/driver heaps).

---

## 4. Verified Multi-Map Coverage & Current Boundaries

Verified with zero Vulkan errors and exit code `0` across **14 stock Doom 3 / RoE maps** (including live in-game `map` transitions and `saveGame`/`loadGame` cycles):
`game/enpro`, `game/admin`, `game/mars_city1`, `game/mars_city2`, `game/mc_underground`, `game/alphalabs1`, `game/commoutside`, `game/monorail`, `game/delta1`, `game/delta2a`, `game/cpu`, `game/hell1`, `game/hellhole`, `game/erebus1`.

### Current Known Scope / Next Milestones
- **Projected/spot lights** are currently represented as omnidirectional sphere emitters at the light apex with frustum/target radius; adding true cone/projection attenuation in the GPU light shader is a future milestone.
- **Skinned MD5 emissive surfaces** emit consistently on primary and secondary BSDF bounce hits with live per-entity RGB evaluation; adding deformed MD5 triangles to the NEE mesh-light CDF is a future milestone.
- **Permanent decals** with a fixed native diffuse or RGB destination-multiply stage can bind to a nearby opaque world receiver during map preparation. Their clipped footprint retains the original card UV and card-owner tint. Lettering adds a lit diffuse response on the backing plane. The RGB filter multiplies both lit lobes. Primary and continuation rays share the response. Native projected marks reuse their clipped receiver primitives and fade over their stock lifetime. PT evaluates ordered ambient stages with receiving-owner registers and independent UV transforms. Each stage uses its authored RGB or alpha blend factors and four-channel depth and lifetime fade where it requests vertex colour. This covers the teleport burn mask followed by its additive glow.
- **`DeferredEffect` surfaces** (other decals, alpha-blended glass, interactive in-world SWF GUIs, volumetric beams/flares, particle sprites) remain omitted from the opaque/cutout ray-traced pass.
- **Portal-sky (`portalSky`)** stages (used in `hell1` / `erebus1` / `hellhole`) are currently omitted unless backed by a standard `TG_SKYBOX_CUBE` camera cubemap.

### Permanent animated filters

Unbound permanent cards using ordered native ambient filters can attach to certified world receivers when their owner first appears. Attachment is rebuilt on owner or geometry change. The sparse mark rows carry the card owner's live conditions, tint and UV transforms and share the projected decal resolver. Existing projected batches keep priority within the row capacity. A surface is declined when its backing needs exclusion polygons or the receiver has a sealed additive or alpha-over layer whose ordering would change.
