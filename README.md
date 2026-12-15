# RBDOOM-3-BFG RT

A Windows x64 Vulkan path tracer for **Doom 3 BFG Edition**, built on
[RBDOOM-3-BFG](https://github.com/RobertBeckebans/RBDOOM-3-BFG).
This early testing build supports campaign play. Expect differences from raster
lighting and occasional missing effects. Reports with the map, location, steps
and relevant video settings are useful.

## Play

1. Start with a working RBDOOM-3-BFG installation and your own Doom 3 BFG game data.
   You need a Vulkan ray-tracing GPU, a current driver and the x64 Visual C++ runtime.
2. From a built RT package, place `RBDoom3BFG-RT.exe` and the contents of its `base`
   folder in the installation, keeping the directory layout. Back up overlapping
   renderer files or use a separate installation. Leave the original executable in place.
3. Start **RBDoom3BFG-RT.exe**. No Python or command-line flags are needed.
   The RT executable uses its own Saved Games directory. Native Vulkan rendering
   works without the optional NVIDIA runtime.

See [installation and optional DLSS](docs/PATH-TRACER-USAGE-AND-CVARS.md#direct-windows-install)
and the [console settings](docs/PATH-TRACER-CVARS.md). The game reads the mounted
archives and normal mod overrides. No extracted material directory is required.

## Build

This is a source repository. Follow the [Windows build guide](docs/PATH-TRACER-USAGE-AND-CVARS.md)
for the compiler, pinned upstream inputs, Release build, tests and packaging.
NVRHI and ShaderMake source are included. The source tree excludes game archives,
the upstream game-data overlay, SDK binaries and compiled releases.

The [renderer guide](docs/PATH-TRACER-ARCHITECTURE.md) describes frame recording,
material admission and shader ownership. The optional guarded developer launcher
keeps its saves, configuration and diagnostics inside the build directory.

## Credits and notices

Based on [id Software's Doom 3 BFG source](https://github.com/id-Software/DOOM-3-BFG)
and Robert Beckebans and contributors' [RBDOOM-3-BFG](https://github.com/RobertBeckebans/RBDOOM-3-BFG).
See the [engine license](LICENSE.md), [exceptions](LICENSE_EXCEPTIONS.md),
[third-party notices](THIRD_PARTY_NOTICES.md) and copyright notices in individual files.
Game content and optional third-party runtimes must be supplied separately.
