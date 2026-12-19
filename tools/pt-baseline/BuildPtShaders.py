"""Build the Enpro baseline's renderer stages from the committed sources."""
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess
import sys


def main():
    clean, output, sdk = map(Path, sys.argv[1:])
    shaders = clean / "shaders"
    retained = (shaders / "retained").as_posix()
    recipes = {row["name"]: row["arguments"]
               for row in json.loads((shaders / "Package.json").read_bytes())["recipes"]}
    output.mkdir(parents=True, exist_ok=True)
    jobs = {}

    def stage(name, variant=None, defines=(), probe=None):
        args = [arg.replace("@ROOT@", retained) for arg in recipes[name]]
        if probe:
            source = next(i for i, arg in enumerate(args) if arg.endswith(".slang"))
            args[source] = str(shaders / probe)
            args[args.index("-entry") + 1] = "main"
            args[args.index("-stage") + 1] = "compute"
        jobs[variant or name] = [sdk / "slangc.exe", *args, *defines, "-o"]

    merged = "-DUPT_COMPILED_MERGED_RIGID=1"
    no_shadow = "-DUPT_COMPILED_NO_SHADOW_CUTOUT=1"
    for name in recipes:
        stage(name)
    for name in ("best", "emitter", "hot48", "nee", "path", "primary", "spatial", "temporal"):
        stage(name, name + "-merged-rigid", (merged,))
    stage("direct", "direct-cutout")
    stage("direct", "direct-cutout-merged-rigid", (merged,))
    for name in ("direct", "path", "spatial", "temporal"):
        tag = name + ("-cutout" if name == "direct" else "")
        stage(name, tag + "-no-shadow-cutout", (no_shadow,))
        stage(name, tag + "-merged-rigid-no-shadow-cutout", (merged, no_shadow))
    for name in ("primary", "direct", "path", "spatial", "temporal"):
        tag = name + ("-cutout" if name == "direct" else "") + "-merged-rigid"
        if name != "primary":
            tag += "-no-shadow-cutout"
        defines = [merged, "-DUPT_COMPILED_VISIBLE_SKY=1", "-DUPT_COMPILED_FRONT_CUTOUT=1", no_shadow]
        defines.append("-DUPT_COMPILED_DECALS=1")
        if name == "primary":
            defines.extend(("-DUPT_COMPILED_VIEWMODEL=1", "-DUPT_LIQUID_POOL_PRIMARY=1",
                            "-I", retained + "/neo/shaders/slang_upt04"))
        elif name in ("path", "temporal", "spatial"):
            defines.append("-DRCP_FRESH_SKY=1")
        variant = tag + "-front-cutout-visible-sky"
        stage(name, variant, defines)
        if name == "path":
            stage(name, variant + "-mirrors", [*defines, "-DRCP_PRIMARY_MIRRORS=1"])
            stage(name, variant + "-residual", [*defines, "-DRCP_PRIMARY_RESIDUAL=1"])
    stage("path", "world-screen-pack", probe="WorldScreenPack.slang")
    glass = (merged, no_shadow, "-DUPT_COMPILED_FRONT_CUTOUT=1",
             "-DUPT_COMPILED_VISIBLE_SKY=1", "-DUPT_COMPILED_DECALS=1",
             "-DRCP_FRESH_SKY=1", "-DUPT_ORDINARY_GLASS=1")
    for width in (16, 32):
        stage("path", f"glass-resolve-{width}", glass + (f"-DGLASS_HDR16={int(width == 16)}",),
              probe="OrdinaryGlassResolve.slang")
        stage("path", f"glass-resolve-{width}-distort",
              glass + (f"-DGLASS_HDR16={int(width == 16)}", "-DGLASS_DISTORTION=1"),
              probe="OrdinaryGlassResolve.slang")
    for tag, entry, kind in (("vs", "vsMain", "vertex"), ("ps", "psMain", "fragment")):
        jobs["glass-coverage-" + tag] = [
            sdk / "slangc.exe", shaders / "OrdinaryGlassCoverage.slang", "-target", "spirv",
            "-profile", "sm_6_6", "-entry", entry, "-stage", kind, "-fvk-use-scalar-layout",
            "-fvk-use-entrypoint-name", "-O3", "-o"]
    for entry, kind in (
        ("cardVs", "vertex"), ("cardPs", "fragment"),
        ("clearVs", "vertex"), ("clearPs", "fragment"),
        ("resolveCards", "compute"), ("resolveCards16", "compute"),
    ):
        jobs["transient-" + entry] = [
            sdk / "slangc.exe", shaders / "TransientCards.slang", "-target", "spirv",
            "-profile", "sm_6_6", "-entry", entry.removesuffix("16"), "-stage", kind,
            "-fvk-use-scalar-layout", "-fvk-use-entrypoint-name", "-O3",
            f"-DCARD_HDR16={int(entry.endswith('16'))}",
            "-I", retained + "/neo/shaders/slang_upt_primary", "-o"]
        if entry not in ("cardVs", "clearVs"):
            jobs["transient-" + entry + "Extended"] = [
                *jobs["transient-" + entry][:-1], "-DCARD_EXTENDED=1", "-o"]
    for entry, kind in (("spectrumVs", "vertex"), ("spectrumPs", "fragment"),
                        ("spectrumResolve", "compute")):
        jobs[entry] = [
            sdk / "slangc.exe", shaders / "SpectrumWriting.slang", "-target", "spirv",
            "-profile", "sm_6_6", "-entry", entry, "-stage", kind, "-fvk-use-scalar-layout",
            "-fvk-use-entrypoint-name", "-O3",
            "-I", retained + "/neo/shaders/slang_upt_primary", "-o"]
    jobs["reconstruction-guides"] = [
        sdk / "slangc.exe", shaders / "ReconstructionGuides.slang", "-target", "spirv",
        "-entry", "main", "-stage", "compute", "-profile", "sm_6_6",
        "-fvk-use-entrypoint-name", "-O3", "-DUPT_COMPILED_DECALS=1",
        "-I", retained + "/neo/shaders/slang_upt04",
        "-I", retained + "/neo/shaders/slang_upt03",
        "-I", retained + "/neo/shaders/slang_upt_primary",
        "-I", retained + "/neo/shaders",
        "-o",
    ]
    skin = shaders / "md5/neo/shaders/builtin/pathtracing/pathtrace_skinning.cs.hlsl"
    jobs["md5-skinning"] = [
        sdk / "dxc.exe", str(skin), "-T", "cs_6_6", "-E", "main", "-spirv",
        "-fspv-target-env=vulkan1.2", "-fvk-u-shift", "384", "all", "-D", "SPIRV",
        "-D", "RB_PT_UPT_PREPARED_SKINNING=0", "-D", "RB_PT_UPT_COMPACT_SKINNING=1",
        "-D", "RB_PT_UPT_WIDE_SKINNING=0", "-Fo",
    ]

    def compile_stage(item):
        name, command = item
        target = output / (name + ".spv")
        pending = target.with_suffix(".pending.spv")
        result = subprocess.run([*command, pending], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode:
            raise RuntimeError(name + "\n" + result.stdout.decode(errors="replace"))
        subprocess.run([sdk / "spirv-val.exe", "--target-env", "vulkan1.2", "--scalar-block-layout",
                        pending], check=True)
        pending.replace(target)

    with ThreadPoolExecutor(max_workers=2) as workers:
        list(workers.map(compile_stage, jobs.items()))
    print(f"Built and validated {len(jobs)} renderer shader stages")


if __name__ == "__main__":
    main()

