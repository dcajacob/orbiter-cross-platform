"""Run bounded cross-engine parity captures across OpenGL, Vulkan, and D3D9/DXVK."""
import argparse
import json
from math import sqrt
import os
from pathlib import Path
import shutil
import subprocess
import sys

from PIL import Image, ImageChops, ImageDraw

from check_msaa import scene_samples

LANES = ("opengl", "vulkan", "d3d9")
PAIRS = (("opengl", "vulkan"), ("opengl", "d3d9"), ("vulkan", "d3d9"))
DEFAULT_GATE = (45.0, 30.0, 0.75)
SCENE_GATES = {
    "ksc_night_base": (18.0, 8.0, 0.85),
    "saturn": (20.0, 6.0, 0.94),
    "mars": (22.0, 8.0, 0.85),
    "venus": (42.0, 14.0, 0.82),
    "mercury_solar": (15.0, 2.5, None),
    "city_lights_night": (40.0, 12.0, 0.58),
}


def _replace_once(text, old, new, label):
    if old not in text:
        raise ValueError(f"{label} missing expected block: {old!r}")
    return text.replace(old, new, 1)


def build_configs(output, samples):
    base = (
        f"WindowWidth = 1280\nWindowHeight = 720\n"
        f"EnableParticleStreams = TRUE\nFullscreen = FALSE\n"
        f"StartPaused = FALSE\nEnableLocalLights = TRUE\n"
        f"EnableClouds = TRUE\nEnableCloudShadows = TRUE\n"
        f"EnableNightlights = TRUE\nEnableWaterReflection = TRUE\n"
        f"EnableSpecularReflection = TRUE\n"
        f"SceneAntialias = {samples}\n"
    )
    configs = {}
    for name, content in (
        ("default", base),
        ("night_off", base.replace("EnableNightlights = TRUE", "EnableNightlights = FALSE")),
        ("glint_off", base.replace("EnableWaterReflection = TRUE", "EnableWaterReflection = FALSE")),
        ("planetarium", base + "Planetarium = 1495\nSurfMarkers = 7\n"),
        (
            "clouds_off",
            base.replace("EnableClouds = TRUE", "EnableClouds = FALSE").replace(
                "EnableSpecularReflection = TRUE", "EnableSpecularReflection = FALSE"
            )
            + "NoVSync = TRUE\n",
        ),
    ):
        path = output / f"parity_{name}.cfg"
        path.write_text(content)
        configs[name] = path
    return configs


def build_scenarios(assets, output, configs):
    dfly_panel = output / "dragonfly-panel.scn"
    dfly_panel.write_text(
        _replace_once(
            (assets / "Scenarios/Dragonfly/Dragonfly.scn").read_text(),
            "  MODE Extern\n",
            "  MODE Cockpit\n",
            "Dragonfly.scn",
        )
    )

    ksc_night = output / "ksc-night-base.scn"
    cape_text = (assets / "Scenarios/Delta-glider/Cape Canaveral.scn").read_text()
    cape_text = _replace_once(
        cape_text,
        "Date MJD 51981.6008401528",
        "Date MJD 51982.0208401528",
        "Cape Canaveral.scn date",
    )
    cape_text = _replace_once(
        cape_text,
        "  TARGET GL-01\n  MODE Cockpit\n",
        "  TARGET SH-02\n  MODE Extern\n  POS 12.0 110.0 -25.0\n  TRACKMODE TargetRelative\n",
        "Cape Canaveral.scn camera",
    )
    ksc_night.write_text(cape_text)

    ocean_glint = output / "ocean-glint.scn"
    earth_text = (assets / "Scenarios/2024 Edition/Earth views.scn").read_text()
    earth_text = _replace_once(earth_text, "  Script earthview2016\n", "", "Earth views.scn script")
    earth_text = _replace_once(
        earth_text,
        "POS 1039960.410 135.16074 25.725805",
        "POS 1.55 225.0 -10.0",
        "Earth views.scn camera",
    )
    ocean_glint.write_text(earth_text)

    city_lights = assets / "Scenarios/2024 Edition/City lights at night.scn"
    return [
        ("dragonfly", assets / "Scenarios/Dragonfly/Dragonfly.scn", configs["default"], 60, False),
        ("dragonfly_panel", dfly_panel, configs["default"], 60, False),
        ("saturn", assets / "Scenarios/The Solar System/Saturn.scn", configs["default"], 60, False),
        ("mars", assets / "Scenarios/Shuttle-A/Olympus spaceport on Mars.scn", configs["default"], 60, False),
        ("venus", assets / "Scenarios/The Solar System/Venus.scn", configs["default"], 60, False),
        ("mercury_solar", assets / "Scenarios/2024 Edition/Solar system.scn", configs["default"], 60, False),
        ("welcome_caption", assets / "Scenarios/2024 Edition/# Welcome to Orbiter 2024.scn", configs["default"], 60, False),
        ("glass_mfd", assets / "Scenarios/Delta-glider/Glass cockpit.scn", configs["default"], 60, False),
        ("ksc_night_base", ksc_night, configs["default"], 60, False),
        ("city_lights_night", city_lights, configs["default"], 20, False),
        ("ocean_glint", ocean_glint, configs["default"], 20, False),
        ("planetarium", ocean_glint, configs["planetarium"], 20, False),
        ("clouds_off", ocean_glint, configs["clouds_off"], 20, False),
        ("city_lights_off", city_lights, configs["night_off"], 20, True),
        ("ocean_glint_off", ocean_glint, configs["glint_off"], 20, True),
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


def run_case(args, disp, name, scenario, lane, cfg, ticks, is_control, observer):
    run = args.output / name / lane
    run.mkdir(parents=True)
    stride = 1 if lane == "opengl" else 5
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
        "ticks": ticks,
        "is_control": is_control,
        "run_dir": str(run),
        "returncode": proc.returncode,
        "capture": str(pic) if pic else None,
        "extrema": extrema,
        "nonblack": nonblack,
        "samples_requested": requested,
        "samples_effective": effective,
        "passed": passed,
    }


def downsample_rgb(path, size=(160, 90)):
    with Image.open(path) as img:
        small = img.convert("RGB").resize(size, Image.Resampling.BOX)
        return small.tobytes()


def compare_images(path_a, path_b):
    ba = downsample_rgb(path_a)
    bb = downsample_rgb(path_b)
    n_bytes = len(ba)
    n_pix = n_bytes // 3
    sq = sum((a - b) * (a - b) for a, b in zip(ba, bb))
    rms_rgb = sqrt(sq / n_bytes)

    la = [0.2126 * ba[i] + 0.7152 * ba[i + 1] + 0.0722 * ba[i + 2] for i in range(0, n_bytes, 3)]
    lb = [0.2126 * bb[i] + 0.7152 * bb[i + 1] + 0.0722 * bb[i + 2] for i in range(0, n_bytes, 3)]
    mean_a = sum(la) / n_pix
    mean_b = sum(lb) / n_pix
    mean_luma_diff = abs(mean_a - mean_b)

    da = [x - mean_a for x in la]
    db = [y - mean_b for y in lb]
    va = sum(x * x for x in da)
    vb = sum(y * y for y in db)
    if va < 1e-12 and vb < 1e-12:
        luma_corr = 1.0 if mean_luma_diff < 1e-6 else 0.0
    elif va < 1e-12 or vb < 1e-12:
        luma_corr = 0.0
    else:
        luma_corr = sum(x * y for x, y in zip(da, db)) / sqrt(va * vb)
    return {
        "rms_rgb": rms_rgb,
        "mean_luma_diff": mean_luma_diff,
        "luma_corr": luma_corr,
    }


def pixel_delta(path_a, path_b, threshold=10):
    with Image.open(path_a) as ia, Image.open(path_b) as ib:
        diff = ImageChops.difference(ia.convert("RGB"), ib.convert("RGB")).tobytes()
    max_diff = 0
    changed = 0
    for r, g, b in zip(diff[0::3], diff[1::3], diff[2::3]):
        m = r if r >= g and r >= b else (g if g >= b else b)
        if m > max_diff:
            max_diff = m
        if m > threshold:
            changed += 1
    return {"max_diff": max_diff, "changed_pixels": changed}


def evaluate_parity(by_key, primary_scenes):
    feature_specs = (
        ("city_lights_toggle", "city_lights_night", "city_lights_off", 500, 15),
        ("ocean_glint_toggle", "ocean_glint", "ocean_glint_off", 1000, 12),
        ("planetarium_overlay", "planetarium", "ocean_glint", 5000, 15),
        ("clouds_off_toggle", "clouds_off", "ocean_glint", 1000, 15),
    )
    feature_checks = {}
    for check_name, a_scene, b_scene, min_changed, min_max in feature_specs:
        per_lane = {}
        for lane in LANES:
            ra = by_key.get((a_scene, lane))
            rb = by_key.get((b_scene, lane))
            if not ra or not rb or not ra["capture"] or not rb["capture"]:
                per_lane[lane] = {"passed": False, "error": "missing capture"}
                continue
            delta = pixel_delta(ra["capture"], rb["capture"], threshold=10)
            ok = delta["changed_pixels"] >= min_changed and delta["max_diff"] >= min_max
            entry = {
                **delta,
                "min_changed_pixels": min_changed,
                "min_max_diff": min_max,
                "passed": ok,
            }
            if check_name == "clouds_off_toggle" and lane == "opengl":
                settings_path = Path(ra["run_dir"]) / "native-render-settings.json"
                swap_interval = None
                if settings_path.is_file():
                    swap_interval = json.loads(settings_path.read_text()).get("swap_interval")
                entry["swap_interval"] = swap_interval
                entry["passed"] = bool(entry["passed"] and swap_interval == 0)
            per_lane[lane] = entry
        feature_checks[check_name] = {
            "passed": all(v["passed"] for v in per_lane.values()),
            "lanes": per_lane,
        }

    merc_lanes = {}
    min_center_max = 70
    for lane in LANES:
        rec = by_key.get(("mercury_solar", lane))
        if not rec or not rec["capture"]:
            merc_lanes[lane] = {"passed": False, "error": "missing capture"}
            continue
        with Image.open(rec["capture"]) as im:
            rgb = im.convert("RGB")
            w, h = rgb.size
            crop = rgb.crop((w // 2 - 80, h // 2 - 80, w // 2 + 80, h // 2 + 80))
            center_max = max(max(hi for _, hi in crop.getextrema()), 0)
        merc_lanes[lane] = {
            "center_max": center_max,
            "min_center_max": min_center_max,
            "passed": center_max >= min_center_max,
        }
    feature_checks["mercury_disc_brightness"] = {
        "passed": all(v["passed"] for v in merc_lanes.values()),
        "lanes": merc_lanes,
    }

    pairwise_parity = {}
    for name, _, _, _, _ in primary_scenes:
        scene_pairs = {}
        rms_limit, luma_limit, corr_min = SCENE_GATES.get(name, DEFAULT_GATE)
        for a, b in PAIRS:
            ra = by_key.get((name, a))
            rb = by_key.get((name, b))
            pair_key = f"{a}_vs_{b}"
            if not ra or not rb or not ra["capture"] or not rb["capture"]:
                scene_pairs[pair_key] = {"passed": False, "error": "missing capture"}
                continue
            metrics = compare_images(ra["capture"], rb["capture"])
            ok = metrics["mean_luma_diff"] <= luma_limit and metrics["rms_rgb"] <= rms_limit
            if corr_min is not None:
                ok = ok and metrics["luma_corr"] >= corr_min
            scene_pairs[pair_key] = {
                **metrics,
                "rms_limit": rms_limit,
                "luma_limit": luma_limit,
                "corr_min": corr_min,
                "passed": ok,
            }
        pairwise_parity[name] = {
            "passed": all(v["passed"] for v in scene_pairs.values()),
            "pairs": scene_pairs,
        }
    return feature_checks, pairwise_parity


def write_contact_sheet(output, scenes, by_key):
    w, h, hh = 426, 240, 28
    sheet = Image.new("RGB", (w * len(LANES), (h + hh) * len(scenes)), (20, 20, 24))
    draw = ImageDraw.Draw(sheet)
    for row, (name, _, _, _, _) in enumerate(scenes):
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
    configs = build_configs(args.output, args.samples)
    scenes = build_scenarios(args.root / "assets", args.output, configs)
    primary_scenes = [s for s in scenes if not s[4]]

    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "WaylandInput"))
    sys.path.insert(0, str(args.root / "tools"))
    from flight_display import flight_display

    results = []
    with flight_display(args.cache / "phase6-wayland-input-tools-final", args.output / "weston", renderer="gl") as disp:
        for name, scenario, cfg, ticks, is_control in scenes:
            for lane in LANES:
                rec = run_case(args, disp, name, scenario, lane, cfg, ticks, is_control, observer)
                results.append(rec)
                print(
                    f"{name:18s} {lane:7s} rc={rec['returncode']} nonblack={rec['nonblack']} "
                    f"samples={rec['samples_effective']}/{rec['samples_requested']} passed={rec['passed']}",
                    flush=True,
                )

    by_key = {(r["scene"], r["lane"]): r for r in results}
    feature_checks, pairwise_parity = evaluate_parity(by_key, primary_scenes)
    for cname, creport in feature_checks.items():
        details = " ".join(
            (
                f"{l}={v.get('changed_pixels', -1)}/{v.get('max_diff', -1)}({v['passed']})"
                if "changed_pixels" in v
                else f"{l}={v.get('center_max', -1)}/{v.get('min_center_max', -1)}({v['passed']})"
            )
            for l, v in creport["lanes"].items()
        )
        print(f"FEATURE {cname:20s} passed={creport['passed']} [{details}]", flush=True)
    for name, sreport in pairwise_parity.items():
        details = " ".join(
            f"{pk}=rms:{pv.get('rms_rgb', -1):.2f},dl:{pv.get('mean_luma_diff', -1):.2f},r:{pv.get('luma_corr', -1):.3f}({pv['passed']})"
            for pk, pv in sreport["pairs"].items()
        )
        print(f"PAIRWISE {name:18s} passed={sreport['passed']} [{details}]", flush=True)

    sheet = write_contact_sheet(args.output, primary_scenes, by_key)
    all_passed = (
        all(r["passed"] for r in results)
        and all(v["passed"] for v in feature_checks.values())
        and all(v["passed"] for v in pairwise_parity.values())
    )
    summary = {
        "passed": all_passed,
        "samples": args.samples,
        "contact_sheet": str(sheet),
        "cases": results,
        "feature_checks": feature_checks,
        "pairwise_parity": pairwise_parity,
    }
    (args.output / "parity-summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    return 0 if all_passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
