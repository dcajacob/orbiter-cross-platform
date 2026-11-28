"""Compare the full-throttle Runway 33 point light with the configuration on and off."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
from types import SimpleNamespace

from PIL import ImageStat

from check_flight_effects import CAPTURE_SECONDS, check_capture
from collect_flights import LANES, picture
from flight_display import flight_display
from run_flights import CASES, fly

# Pavement beside the starboard nozzle, outside the white particle trail.
PAVEMENT = (875, 293, 955, 339)
DISTANT_PAVEMENT = (50, 500, 130, 550)


def pavement_sample(shots, box):
    means = {setting: ImageStat.Stat(image.crop(box)).mean for setting, image in shots.items()}
    gains = [on - off for on, off in zip(means["on"], means["off"])]
    return {"box": box, "on": means["on"], "off": means["off"], "gain": gains}


def root_for_setting(root, folder, enabled):
    folder.mkdir(parents=True)
    (folder / "engine").symlink_to(root / "engine")
    (folder / "assets").symlink_to(root / "assets")
    shutil.copytree(root / "inputs", folder / "inputs")
    config = folder / "inputs/flight.cfg"
    text = config.read_text()
    assert text.count("EnableLocalLights = TRUE") == 1
    if not enabled:
        config.write_text(text.replace("EnableLocalLights = TRUE", "EnableLocalLights = FALSE"))
    return folder


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "cache", "output"):
        parser.add_argument("--" + name, required=True, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "WaylandInput"))
    os.environ["ORBITER_COMMON_OBSERVER"] = str(args.root / "inputs/read_finalized_tick.so")
    CASES["runway"] = ("Runway33Circuit.scn", ".05", 170, 1, CAPTURE_SECONDS, None)
    roots = {label: root_for_setting(args.root, args.output / label, label == "on") for label in ("on", "off")}
    results = {}
    for lane in LANES:
        shots, traces = {}, set()
        for label, root in roots.items():
            call = SimpleNamespace(root=root, cache=args.cache, output=root / "runs",
                                   renderer=lane, timeout=180, arm_stride=1)
            if not fly(call, flight_display, "runway"):
                raise RuntimeError(f"{lane}/{label} failed to fly")
            run = call.output / lane / "runway"
            check_capture(run, lane)
            shots[label] = picture(run, lane, "runway")
            shots[label].save(run / "backbuffer.png")
            traces.add(hashlib.sha256((run / "flight-state.csv").read_bytes()).hexdigest())
        results[lane] = {"identical_flight_state": len(traces) == 1, "capture_seconds": CAPTURE_SECONDS,
                         "near": pavement_sample(shots, PAVEMENT), "far": pavement_sample(shots, DISTANT_PAVEMENT)}
    reference = results["opengl"]["near"]["on"]
    for row in results.values():
        near, far = row["near"], row["far"]
        # Allow different base exposures, while requiring local falloff and a lit
        # pavement close to the OpenGL reference in every 8-bit colour channel.
        row["passed"] = (row["identical_flight_state"] and min(near["gain"]) > 5
                         and min(near["gain"]) > 2 * max(abs(d) for d in far["gain"])
                         and max(abs(a-b) for a,b in zip(near["on"], reference)) < 32)
    (args.output / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    if not all(row["passed"] for row in results.values()):
        raise SystemExit("Runway local lighting disagrees with the reference or changed flight state.")



if __name__ == "__main__":
    main()
