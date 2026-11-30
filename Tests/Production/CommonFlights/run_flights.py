"""Run matched stock-vessel inputs through one installed Linux host and SDK."""
import argparse
import csv
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path


CASES = {
    # scenario, physics step, ticks, render stride, capture time, replay
    "runway": ("Runway33Circuit.scn", ".05", 10600, 8, 150, None),
    "vc": ("vc.scn", ".05", 64, 1, 2.5, "vc.csv"),
    "iss": ("iss.scn", ".05", 600, 10, 10, "iss-save.csv"),
    "iss-reopen": (None, ".05", 90, 3, 3, "iss-undock.csv"),
    "atlantis": ("AtlantisGrapple.scn", ".05", 600, 1, 10, None),
    "moon": ("DG to the moon.scn", ".5", 8700, 8, 308720, None),
}


# Optional launcher regressions. Keep the default five-flight matrix stable.
MENU_TOURS = {"solar-menu": "Solar system.scn", "earth-menu": "Earth views.scn"}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fly(args, compositor, name):
    if name in MENU_TOURS:
        scenario_name = (args.root / "assets/Scenarios/2024 Edition" / MENU_TOURS[name]).resolve()
        replay = Path(__file__).resolve().parent / "inputs/menu-tour.csv"
        step, ticks, stride, capture = ".05", 550, 1, 12
    else:
        scenario_name, step, ticks, stride, capture, replay = CASES[name]
    if name == "atlantis":
        stride = args.arm_stride
    lane = args.output / args.renderer
    run = lane / name
    run.mkdir(parents=True)
    inputs = args.root / "inputs"
    engine = args.root / "engine"
    scenario = inputs / scenario_name if scenario_name else lane / "iss" / "docked.scn"
    if not scenario.is_file():
        (run / "result.json").write_text(json.dumps({"status": "blocked", "missing": str(scenario)}))
        return False
    save = run / {"iss": "docked.scn", "iss-reopen": "undocked.scn"}.get(name, "quicksave.scn")
    if name == "vc" and args.renderer == "opengl":
        (run / "instrument-evidence.enabled").touch()
    if name in MENU_TOURS:
        (run / "menu-evidence.enabled").touch()
    if name == "moon":
        (run / "playback.enabled").touch()
    config = inputs / "flight.cfg"
    planets = args.root / "planets" if (args.root / "planets").is_dir() else args.cache / "archive-data"
    data = args.root / "data" if (args.root / "data").is_dir() else args.cache / "native-celestial-data"
    cmd = [engine / "orbiter-production", "--assets", args.root / "assets",
           "--modules", engine / "NativeModules", "--planets", planets,
           "--data", data, "--graphics", args.renderer,
           "--config", config, "--scenario", scenario, "--fixed-step", step, "--ticks", ticks,
           "--render-every", stride, "--isolated-renderer-random", "--run",
           "--save", save, "--evidence", run]
    if replay:
        cmd.extend(["--replay", inputs / replay])
    if args.renderer != "opengl":
        cmd.extend(["--capture-time", capture])
    cmd = list(map(str, cmd))
    module = {"opengl": "OGLClient", "vulkan": "VulkanClient", "d3d9": "D3D9Client"}[args.renderer]
    files = [engine / "orbiter-production", engine / "native-sdk/OrbiterNativeBuild.h",
             engine / "NativeModules/Graphics" / (module + ".so"), config, scenario]
    if replay:
        files.append(inputs / replay)
    record = {"command": cmd, "sha256": {str(p): digest(p) for p in files}}
    (run / "launch.json").write_text(json.dumps(record, indent=2) + "\n")
    with compositor(args.cache / "phase6-wayland-input-tools-final", run / "display", renderer="gl") as seat:
        env = dict(seat.environment)
        dxvk = args.cache / "nassp9-apollo7/remaining-missions/wine-baseline/dxvk/usr/lib"
        local_sdl = Path("/work/sdl-build")
        sdl = local_sdl if (local_sdl / "libSDL3.so.0").is_file() else args.cache / "d3d9-dxvk/native-deps/usr/lib/x86_64-linux-gnu"
        libraries = (engine, engine / "lib", engine / "NativeModules/Plugin") if (engine / "runtime.json").is_file() else (engine, sdl, dxvk)
        env.update(LD_LIBRARY_PATH=os.pathsep.join(map(str, libraries)),
                   SDL_VIDEODRIVER="wayland", SDL_AUDIODRIVER="dummy",
                   XDG_DATA_HOME=str(run / "user"), XDG_CACHE_HOME=str(run / "cache"),
                   ORBITER_COMMON_FRAME_TIME=str(capture), ORBITER_COMMON_FRAME_OUTPUT=str(run / "opengl-frame.ppm"))
        if args.renderer == "opengl" and os.environ.get("ORBITER_COMMON_OBSERVER"):
            env["LD_PRELOAD"] = os.environ["ORBITER_COMMON_OBSERVER"]
            if name != "vc":
                capture_tick = 4904 if name == "moon" else round(float(capture) / float(step))
                (run / "remaining-stock-finalized-frame-v2.txt").write_text(
                    f"remaining-stock-matched-clock-v2 {capture_tick}\n")
        if args.renderer != "opengl":
            prefix = "ORBITER_" + args.renderer.upper()
            env[prefix + "_FRAME_TRACE"] = str(run / "frames.csv")
            if name == "vc":
                (run / "captures").mkdir()
                env[prefix + "_CAPTURE_DIR"] = str(run / "captures")
                env[prefix + "_CAPTURE_FPS"] = "2"
        start = time.monotonic()
        with (run / "flight.log").open("wb") as log:
            try:
                result = subprocess.run(cmd, env=env, cwd=run, stdout=log, stderr=subprocess.STDOUT, timeout=args.timeout)
                status, exit_code = "exited", result.returncode
            except subprocess.TimeoutExpired:
                status, exit_code = "timed-out", None
        record.update(status=status, exit_code=exit_code, elapsed_s=round(time.monotonic() - start, 2))
    if name in MENU_TOURS and status == "exited" and exit_code == 0:
        with (run / "menu-windows.csv").open() as stream:
            positions = {int(row["frame"]): float(row["y"]) for row in csv.DictReader(stream)
                         if row["name"] == "##MenuInfoBar"}
        # F4 opens, hides and reopens the bar after the world has loaded.
        record["menu_open_hide_reopen"] = all(
            frame in positions and (positions[frame] >= 0) == shown
            for frame, shown in ((250, True), (375, False), (490, True)))
        if not record["menu_open_hide_reopen"]:
            status = record["status"] = "menu-check-failed"
    (run / "result.json").write_text(json.dumps(record, indent=2) + "\n")
    print(args.renderer, name, status, exit_code, flush=True)
    return status == "exited" and exit_code == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=1200)
    parser.add_argument("--arm-stride", type=int, choices=(1, 4), default=1,
                        help="Physics ticks per Atlantis presentation; use 4 for the sparse-render control")
    parser.add_argument("renderer", choices=("opengl", "vulkan", "d3d9"))
    parser.add_argument("cases", nargs="*", metavar="CASE", help=", ".join([*CASES, *MENU_TOURS]))
    args = parser.parse_args()
    if set(args.cases) - CASES.keys() - MENU_TOURS.keys():
        parser.error("Unknown flight case")
    args.output = args.output or args.root / "runs"
    # The fixture uses TMPDIR for its private socket and never touches the desktop.
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "WaylandInput"))
    sys.path.insert(0, str(args.root / "tools"))
    from flight_display import flight_display
    results = [fly(args, flight_display, name) for name in args.cases or CASES]
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
