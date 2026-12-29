"""Run or inspect the local Ammo Skin Enpro profile built by CMake."""
import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SETTINGS = Path(__file__).resolve().parent
BUILD = ROOT / "build"
PROFILE = BUILD / "pt-profile"
RUNTIME = PROFILE / "runtime"
EXE = BUILD / "Release/RBDoom3BFG.exe"
STOCK = os.environ.get("DOOM3_BFG_ASSETS") or os.environ.get("RBDOOM_BFG_ASSETS")


def atomic_write(path, text):
    pending = path.with_suffix(path.suffix + ".pending")
    pending.write_text(text, encoding="utf-8")
    pending.replace(path)


def plan(assets, save, fps, smoke, map_name="game/enpro", warm_timing=False, extra_cmds=None):
    args = [str(EXE), "+safe"]
    pairs = [
        ("com_allowConsole", "1"), ("com_skipIntroVideos", "1"),
        ("fs_buildresources", "0"), ("fs_copyfiles", "0"), ("fs_game", ""),
        ("fs_game_base", ""), ("fs_inventoryAssetPath", str(assets)),
        ("r_pt", "1"), ("r_graphicsAPI", "vulkan"), ("sys_useSteamPath", "0"),
        ("fs_basepath", str(RUNTIME)), ("fs_savepath", str(save)),
        ("fs_inventoryWriteRoot", str(PROFILE)), ("logFile", "2" if smoke else "0"),
        ("r_vkPipelineCache127", "0"),
        ("com_showFPS", str(int(fps))),
    ]
    if warm_timing:
        pairs.append(("r_cleanWarmTiming127", "1"))
    for name, value in pairs:
        args.extend(("+set", name, value))
    if map_name:
        args.extend(("+map", map_name))
    if extra_cmds:
        for cmd in extra_cmds:
            parts = cmd.split()
            if not parts:
                continue
            parts[0] = parts[0] if parts[0].startswith("+") else "+" + parts[0]
            args.extend(parts)
    byte_count = len(subprocess.list2cmdline(args[1:]).encode("ascii"))
    if len(args) - 1 > 64 or sum(a.startswith("+") for a in args) > 32 or byte_count >= 1024:
        raise ValueError("Doom startup command exceeds the engine limits")
    return dict(argv=args, argument_count=len(args)-1, command_bytes=byte_count,
                cwd=str(PROFILE), save=str(save), runtime=str(RUNTIME), assets=str(assets),
                map=map_name)


def existing_game():
    """Toolhelp inventory; an enumeration failure is never an empty result."""
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [('dwSize', wintypes.DWORD), ('cntUsage', wintypes.DWORD),
                    ('th32ProcessID', wintypes.DWORD), ('th32DefaultHeapID', ctypes.c_size_t),
                    ('th32ModuleID', wintypes.DWORD), ('cntThreads', wintypes.DWORD),
                    ('th32ParentProcessID', wintypes.DWORD), ('pcPriClassBase', wintypes.LONG),
                    ('dwFlags', wintypes.DWORD), ('szExeFile', wintypes.WCHAR * 260)]
    kernel.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel.Process32FirstW.restype = wintypes.BOOL
    kernel.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel.Process32NextW.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL
    handle = kernel.CreateToolhelp32Snapshot(0x2, 0)
    if handle in (None, ctypes.c_void_p(-1).value):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        row = PROCESSENTRY32W()
        row.dwSize = ctypes.sizeof(row)
        if not kernel.Process32FirstW(handle, ctypes.byref(row)):
            error = ctypes.get_last_error()
            if error != 18:  # ERROR_NO_MORE_FILES is the only valid empty snapshot.
                raise ctypes.WinError(error)
            return False
        while True:
            name = row.szExeFile.casefold()
            if "doom" in name or (name.startswith("compiled") and "release" in name):
                return True
            if not kernel.Process32NextW(handle, ctypes.byref(row)):
                error = ctypes.get_last_error()
                if error != 18:
                    raise ctypes.WinError(error)
                break
        return False
    finally:
        if not kernel.CloseHandle(handle):
            raise ctypes.WinError(ctypes.get_last_error())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--assets", type=Path, default=STOCK, help="Installed stock asset root")
    parser.add_argument("--map", dest="map_name", default="game/enpro", help="Stock map to load (default: game/enpro; use '' or --menu for main menu)")
    parser.add_argument("--menu", action="store_true", help="Launch to the main menu instead of auto-loading a map")
    parser.add_argument("--launch", action="store_true", help="Start the owned guarded game")
    parser.add_argument("--fps", nargs="?", const=1, default=0, type=int, choices=(0, 1, 2, 3),
                        help="Select the engine FPS display (bare --fps uses 1, 2 adds PT and CPU/GPU stats)")
    parser.add_argument("--smoke", action="store_true", help="Use a bounded run with an isolated console log")
    parser.add_argument("--hd-models", action="store_true",
                        help="Reserve larger unified skinned mesh pools for high-detail MD5 models")
    parser.add_argument("--warm-timing", action="store_true", help="Enable warm steady-state CPU timing telemetry")
    parser.add_argument("--extra-cmd", action="append", default=[], help="Extra Doom '+' command to append after +map")
    opts = parser.parse_args()

    import OwnedAdmissionProcess as owned

    if not opts.assets:
        parser.error("Pass --assets or set DOOM3_BFG_ASSETS to the installed game root")
    assets = opts.assets.resolve()
    map_name = "" if opts.menu else opts.map_name
    save = PROFILE / ("smoke-save" if opts.smoke else "save")
    config = plan(assets, save, opts.fps, opts.smoke, map_name, opts.warm_timing, opts.extra_cmd)
    required = [EXE, RUNTIME / "shaders/compiled.stamp",
                RUNTIME / "base/pt/effects/stock-lights.v1", RUNTIME / "base/pt/effects/card-view.v1",
                assets / "base/_common.resources",
                assets / "base/_ordered.resources"]
    required.extend(RUNTIME / ("base/renderprogs2/spirv/builtin/post/" + name + ".bin")
                    for name in ("exposure.cs", "histogram.cs", "tonemapping.ps", "tonemapping.vs"))
    missing = [str(path) for path in required if not path.is_file()]
    settings = (SETTINGS / "Enpro.cfg").read_text(encoding="ascii")
    scene = json.loads((SETTINGS / "Enpro.json").read_bytes())
    scene["shader_directory"] = (RUNTIME / "shaders").as_posix()
    if opts.hd_models:
        # Per-pose output, repeated triangle work and unique metadata are independent.
        scene.update(json.loads((SETTINGS / "HdModels.json").read_bytes()))
    md5_limits = {k: v for k, v in scene.items() if k.startswith("gpu_md5_")}
    config.update(md5_limits=md5_limits, memory_guard=owned.MemoryGuard.policy(), missing=missing,
                  fps=opts.fps, capture_key="F10")
    if not opts.launch:
        print(json.dumps(config, indent=2))
        return int(bool(missing))
    if missing:
        raise RuntimeError("Missing build or installed inputs\n" + "\n".join(missing))
    if existing_game():
        raise RuntimeError("Another game process is already open")

    sessions = PROFILE / "sessions"
    sessions.mkdir(exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="enpro-", dir=sessions))
    if opts.smoke:
        save = run / "save"
        config = plan(assets, save, opts.fps, True, map_name, opts.warm_timing, opts.extra_cmd)
    else:
        # Keep pressure and owned-child cleanup active during normal play.
        owned.HARD_SECONDS = owned.LATEST_CLOSE_SECONDS = owned.OBSERVE_SECONDS = float("inf")
    save.mkdir(exist_ok=True)
    atomic_write(RUNTIME / "base/autoexec.cfg", settings)
    atomic_write(RUNTIME / "base/enpro-admission.json", json.dumps(scene, indent=2) + "\n")
    stdout, stderr = run / "stdout.log", run / "stderr.log"
    logs = [save / "base/qconsole.log"] if opts.smoke else [stdout, stderr]
    env = {**os.environ, "TEMP": str(run), "TMP": str(run)}
    # Keep the optional local SDK path out of the deployable executable.
    cache = BUILD / "CMakeCache.txt"
    if cache.is_file():
        for line in cache.read_text(encoding="utf-8").splitlines():
            if line.startswith("PT_STREAMLINE_ROOT:PATH="):
                env["PT_STREAMLINE_ROOT"] = line.partition("=")[2]
                break
    result = owned.run_owned(config["argv"], config["cwd"], stdout, stderr, logs, env=env)
    receipt = sessions / (run.name + ".json")
    result["md5_limits"] = md5_limits
    atomic_write(receipt, json.dumps(result, indent=2) + "\n")
    print(f"Session receipt {receipt}", flush=True)
    if result.get("wrapper_error"):
        print(result["wrapper_error"], flush=True)
    if result.get("first_failure") or result.get("exit_uncertain") or result.get("wrapper_error"):
        return 2
    return result["returncode"] if type(result.get("returncode")) is int else 2


if __name__ == "__main__":
    raise SystemExit(main())

