"""Isolate particle streams and exhaust flames at full throttle on stock Runway 33."""
import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
from types import SimpleNamespace

from PIL import ImageChops

from collect_flights import LANES, picture
from flight_display import flight_display
from run_flights import CASES, fly

MODES = ("all", "flames", "bare")
CAPTURE_TICK = 160
CAPTURE_SECONDS = 8
# Top-down 1280 x 720 chase view. The upper region is downstream of the engines.
TRAIL_REGION = (785, 0, 1280, 185)
NOZZLE_REGION = (610, 165, 880, 345)


def fixture(args, mode):
    root = args.output / mode
    root.mkdir(parents=True)
    (root / "engine").symlink_to(args.root / "engine")
    shutil.copytree(args.root / "inputs", root / "inputs")
    assets = root / "assets"
    stock = (args.root / "assets").resolve()
    if mode == "bare":
        # The asset resolver requires real files below its root. Only this copy
        # changes the script, removing visual exhausts while leaving thrust on.
        subprocess.run(["cp", "-a", "--reflink=auto", stock, assets], check=True)
        script = assets / "Script/VulkanCircuit.lua"
        marker = "local pi, rad ="
        source = script.read_text()
        assert source.count(marker) == 1
        remove_flames = (
            "for i=ship:get_exhaustcount()-1,0,-1 do ship:del_exhaust(i) end\n"
            "assert(ship:get_exhaustcount()==0)\n"
        )
        script.write_text(source.replace(marker, remove_flames + marker))
    else:
        assets.symlink_to(stock)

    config = root / "inputs/flight.cfg"
    settings = config.read_text()
    assert "EnableParticleStreams = TRUE" in settings
    if mode != "all":
        config.write_text(settings.replace("EnableParticleStreams = TRUE", "EnableParticleStreams = FALSE"))
    return root


def difference(enabled, disabled, region):
    red, green, blue = ImageChops.difference(enabled, disabled).split()
    maximum = ImageChops.lighter(ImageChops.lighter(red, green), blue)
    mask = maximum.point(lambda value: 255 if value >= 8 else 0)
    return {"pixels_delta_at_least_8": mask.histogram()[255], "box": mask.getbbox(),
            "region": region, "changed_in_region": mask.crop(region).histogram()[255]}


def check_capture(run, lane):
    with (run / "thrust-state.csv").open() as stream:
        tick = next(row for row in csv.DictReader(stream) if int(row["tick"]) == CAPTURE_TICK)
    assert float(tick["main"]) == 1
    if lane == "opengl":
        summary = json.loads((run / "scene-summary.json").read_text())
        assert summary["finalized_tick"] == CAPTURE_TICK
        seconds = float(summary["simulation_seconds"])
    else:
        with (run / "flight-effects.csv").open() as stream:
            capture, = [row for row in csv.DictReader(stream) if row["capture"] == "1"]
        seconds = float(capture["seconds"])
    assert math.isclose(seconds, CAPTURE_SECONDS, abs_tol=1e-8)
    return seconds


def score_lane(lane, roots):
    images = {}
    traces = set()
    times = {}
    for mode, root in roots.items():
        run = root / "runs" / lane / "runway"
        times[mode] = check_capture(run, lane)
        images[mode] = picture(run, lane, "runway")
        images[mode].save(run / "backbuffer.png")
        traces.add(hashlib.sha256((run / "flight-state.csv").read_bytes()).hexdigest())
    return {"streams": difference(images["all"], images["flames"], TRAIL_REGION),
            "flames": difference(images["flames"], images["bare"], NOZZLE_REGION),
            "same_flight_state": len(traces) == 1, "capture_seconds": times}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "cache", "output"):
        parser.add_argument("--" + name, required=True, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "WaylandInput"))
    os.environ["ORBITER_COMMON_OBSERVER"] = str(args.root / "inputs/read_finalized_tick.so")
    CASES["runway"] = ("Runway33Circuit.scn", ".05", 170, 1, CAPTURE_SECONDS, None)
    roots = {mode: fixture(args, mode) for mode in MODES}
    results = {}
    for lane in LANES:
        for mode, root in roots.items():
            run = SimpleNamespace(root=root, cache=args.cache, output=root / "runs",
                                  renderer=lane, timeout=120, arm_stride=1)
            if not fly(run, flight_display, "runway"):
                raise RuntimeError(f"{lane}/{mode} failed to fly")
        results[lane] = score_lane(lane, roots)
    (args.output / "pixel-checks.json").write_text(json.dumps(results, indent=2) + "\n")
    for lane, result in results.items():
        assert result["same_flight_state"], f"{lane} controls changed flight dynamics"
        for effect in ("streams", "flames"):
            assert result[effect]["changed_in_region"] > 25, f"{lane} missing visible {effect}"


if __name__ == "__main__":
    main()
