"""Run bounded cross-engine parity captures across OpenGL, Vulkan, and D3D9/DXVK."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from PIL import Image, ImageDraw

from check_msaa import scene_samples

LANES = ("opengl", "vulkan", "d3d9")


def build_scenarios(assets, output):
    dfly_panel = output / "dragonfly-panel.scn"
    text = (assets / "Scenarios/Dragonfly/Dragonfly.scn").read_text()
    if "  MODE Extern\n" not in text:
        raise ValueError("Dragonfly.scn missing expected MODE Extern camera block")
    dfly_panel.write_text(text.replace("  MODE Extern\n", "  MODE Cockpit\n", 1))
    return [
        ("dragonfly", assets / "Scenarios/Dragonfly/Dragonfly.scn"),
        ("dragonfly_panel", dfly_panel),
        ("saturn", assets / "Scenarios/The Solar System/Saturn.scn"),
        ("mars", assets / "Scenarios/Shuttle-A/Olympus spaceport on Mars.scn"),
        ("venus", assets / "Scenarios/The Solar System/Venus.scn"),
        ("mercury_solar", assets / "Scenarios/2024 Edition/Solar system.scn"),
        ("welcome_caption", assets / "Scenarios/2024 Edition/# Welcome to Orbiter 2024.scn"),
    ]


def build_env(args, lane, run, base_env, observer):
    engine = args.root / "engine"
    dxvk = args.cache / "nassp9-apollo7/remaining-missions/wine-baseline/dxvk/usr/lib"
    local_sdl = Path("/work/sdl-build")
    sdl = local_sdl if (local_sdl / "libSDL3.so.0").is_file() else args.cache / "d3d9-dxvk/native-deps/usr/lib/x86_64-linux-gnu"
    libraries = (
        (engine, engine / "lib", engine / "NativeModules/Plugin")
        if (engine / "runtime.json").is_file()
        else (engine, sdl, dxvk)
    )
    env = dict(base_env)
    env.update(
        LD_LIBRARY_PATH=os.pathsep.join(map(str, libraries)),
        SDL_VIDEODRIVER="wayland",
        SDL_AUDIODRIVER="dummy",
        XDG_DATA_HOME=str(run / "user"),
        XDG_CACHE_HOME=str(run / "cache"),
    )
    if lane == "opengl":
        env["LD_PRELOAD"] = str(observer)
    return env


def run_case(args, disp, name, scenario, lane, cfg, observer):
    run = args.output / name / lane
    run.mkdir(parents=True)
    stride = 1 if lane == "opengl" else 5
    ticks = 60
    if lane == "opengl":
        (run / "remaining-stock-finalized-frame-v2.txt").write_text(
            f"remaining-stock-matched-clock-v2 {ticks}\n"
        )
    planets = args.root / "planets" if (args.root / "planets").is_dir() else args.cache / "archive-data"
    data = args.root / "data" if (args.root / "data").is_dir() else args.cache / "native-celestial-data"
    cmd = [
        str(args.root / "engine/orbiter-production"),
        "--assets", str(args.root / "assets"),
        "--modules", str(args.root / "engine/NativeModules"),
        "--planets", str(planets),
        "--data", str(data),
        "--graphics", lane,
        "--config", str(cfg),
        "--scenario", str(scenario),
        "--fixed-step", "0.05",
        "--ticks", str(ticks),
        "--render-every", str(stride),
        "--isolated-renderer-random",
        "--run",
        "--evidence", str(run),
    ]
    env = build_env(args, lane, run, disp.environment, observer)
    proc = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=args.timeout)
    (run / "flight.log").write_text(proc.stdout)

    pic = None
    if lane == "opengl" and (run / "scene.rgba").is_file():
        frame = Image.frombytes("RGBA", (1280, 720), (run / "scene.rgba").read_bytes())
        frame = frame.transpose(Image.Transpose.FLIP_TOP_BOTTOM).convert("RGB")
        pic = run / "opengl-frame.png"
        frame.save(pic)
    else:
        bmp = run / f"{lane}-frame.bmp"
        if bmp.is_file():
            pic = bmp

    extrema = None
    nonblack = False
    if pic is not None:
        with Image.open(pic) as img:
            extrema = img.convert("RGB").getextrema()
        nonblack = any(hi > 5 for _, hi in extrema)

    try:
        effective, requested = scene_samples(run)
    except ValueError:
        effective, requested = None, None

    msaa_ok = (effective == args.samples and requested == args.samples)
    passed = (proc.returncode == 0 and pic is not None and nonblack and msaa_ok)
    return {
        "scene": name,
        "lane": lane,
        "returncode": proc.returncode,
        "capture": str(pic) if pic else None,
        "extrema": extrema,
        "nonblack": nonblack,
        "samples_requested": requested,
        "samples_effective": effective,
        "passed": passed,
    }


def write_contact_sheet(output, scenes, results):
    w, h, hh = 426, 240, 28
    sheet = Image.new("RGB", (w * len(LANES), (h + hh) * len(scenes)), (20, 20, 24))
    draw = ImageDraw.Draw(sheet)
    by_key = {(r["scene"], r["lane"]): r for r in results}
    for row, (name, _) in enumerate(scenes):
        y = row * (h + hh)
        for col, lane in enumerate(LANES):
            x = col * w
            rec = by_key[(name, lane)]
            label = f"{name} | {lane} | msaa={rec['samples_effective']}"
            if rec["capture"] and rec["passed"]:
                draw.text((x + 6, y + 6), label, fill=(235, 240, 235))
            else:
                draw.text((x + 6, y + 6), label + " | FAIL", fill=(255, 90, 90))
            if rec["capture"]:
                with Image.open(rec["capture"]) as img:
                    thumb = img.convert("RGB").resize((w, h), Image.Resampling.BILINEAR)
                    sheet.paste(thumb, (x, y + hh))
    sheet_path = output / "parity-contact-sheet.png"
    sheet.save(sheet_path)
    return sheet_path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--samples", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--timeout", type=int, default=120)
    args = parser.parse_args()

    args.root = args.root.resolve()
    args.cache = args.cache.resolve()
    args.output = args.output.resolve()
    shutil.rmtree(args.output, ignore_errors=True)
    args.output.mkdir(parents=True)

    observer = Path(os.environ.get("ORBITER_COMMON_OBSERVER", args.root / "inputs/read_finalized_tick.so")).resolve(strict=True)
    cfg = args.output / "parity.cfg"
    cfg.write_text(
        f"WindowWidth = 1280\nWindowHeight = 720\n"
        f"EnableParticleStreams = TRUE\nFullscreen = FALSE\n"
        f"StartPaused = FALSE\nEnableLocalLights = TRUE\n"
        f"SceneAntialias = {args.samples}\n"
    )
    scenes = build_scenarios(args.root / "assets", args.output)

    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "WaylandInput"))
    sys.path.insert(0, str(args.root / "tools"))
    from flight_display import flight_display

    results = []
    with flight_display(args.cache / "phase6-wayland-input-tools-final", args.output / "weston", renderer="gl") as disp:
        for name, scenario in scenes:
            for lane in LANES:
                rec = run_case(args, disp, name, scenario, lane, cfg, observer)
                results.append(rec)
                print(
                    f"{name:16s} {lane:7s} rc={rec['returncode']} nonblack={rec['nonblack']} "
                    f"samples={rec['samples_effective']}/{rec['samples_requested']} passed={rec['passed']}",
                    flush=True,
                )

    sheet = write_contact_sheet(args.output, scenes, results)
    summary = {
        "passed": all(r["passed"] for r in results),
        "samples": args.samples,
        "contact_sheet": str(sheet),
        "cases": results,
    }
    (args.output / "parity-summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
