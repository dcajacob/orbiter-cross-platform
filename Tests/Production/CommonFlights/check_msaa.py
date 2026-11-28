"""Fly paired wing and runway views and verify sample counts, capture times and trajectories."""
import argparse
import csv
import json
import math
import os
import re
import shutil
from statistics import median
import sys
from pathlib import Path
from types import SimpleNamespace

from PIL import ImageChops, ImageStat

from collect_flights import LANES, checksum, picture
from run_flights import CASES, fly

TOUR = Path("Scenarios/2024 Edition/3 Minute Tour of Kennedy Space Center.scn")
WING = (654, 545, 729, 590)
FIN = (531, 207, 585, 238)
WOOMERA = (614, 346, 652, 389)
CASES_TO_CHECK = {"atlantis": (10, {"wing": WING}), "runway": (8, {"winglet": FIN}),
                  "ksc-high": (152, {"runway_center": (699, 287, 712, 305)}),
                  "woomera": (8, {"modeled_runway": WOOMERA})}
OBSERVER = "11.8207 CAMERA SET Ground:GL-01S:40.00:Earth -80.54558 28.51255 9000.00"


def high_tour_assets(source, destination):
    # Only the observer changes. Keep the recorded DG position and attitude,
    # scenario, surface tiles and all vessel systems identical to the stock tour.
    shutil.copytree(source, destination)
    recording = destination / "Flights" / TOUR.stem / "system.dat"
    events = []
    for line in recording.read_text().splitlines():
        if " CAMERA SET " in line:
            if line.startswith("11.8207 "):
                events.append(OBSERVER)
        else:
            events.append(line)
    if events.count(OBSERVER) != 1:
        raise ValueError("Unexpected KSC tour recording")
    recording.write_text("\n".join(events)+"\n")


def scene_samples(folder):
    match = re.search(r"Native (?:OpenGL|Vulkan|D3D9) scene samples: (\d+) \(requested (\d+)\)",
                      (folder / "flight.log").read_text(errors="replace"))
    if not match:
        raise ValueError(f"No negotiated sample count in {folder}")
    return int(match[1]), int(match[2])


def capture_time(folder, lane):
    if lane == "opengl":
        return json.loads((folder / "scene-summary.json").read_text())["simulation_seconds"]
    with (folder / "flight-effects.csv").open() as stream:
        entry, = [row for row in csv.DictReader(stream) if row["capture"] == "1"]
    return float(entry["seconds"])


def missing_woomera_rows(frame):
    # The fixed 1280×720 view puts the runway near x+y=1001. Follow the
    # interior from threshold to threshold, excluding the tapered ends.
    if frame.size != (1280, 720):
        raise ValueError("Unexpected Woomera capture dimensions")
    pixels = frame.load()

    def desert_tint(x, y):
        red, _, blue = pixels[x, y]
        return red - blue

    missing = []
    for y in range(308, 421):
        center = 1001 - y
        shoulder = median(desert_tint(center + dx, y) for dx in (-12, -10, 10, 12))
        pavement = min(desert_tint(center + dx, y) for dx in range(-4, 5))
        if shoulder - pavement < 20:
            missing.append(y)
    return missing


def compare(case, lane, folders):
    seconds, regions = CASES_TO_CHECK[case]
    frames = []
    for count, folder in zip((1, 4), folders):
        if scene_samples(folder) != (count, count) or not math.isclose(capture_time(folder, lane), seconds, abs_tol=1e-7):
            raise ValueError(f"Wrong sample count or capture time in {folder}")
        frame = picture(folder, lane, case)
        if case == "woomera":
            missing = missing_woomera_rows(frame)
            if missing:
                raise ValueError(f"{lane} lost runway pavement at {count}× on rows {missing}")
        frames.append(frame)
    if checksum(folders[0]/"flight-state.csv") != checksum(folders[1]/"flight-state.csv"):
        raise ValueError(f"Unmatched flight trajectories in {folders}")
    diff = ImageChops.difference(*frames)
    metrics = {}
    for name, box in regions.items():
        patch = diff.crop(box)
        metrics[name] = {"box": box, "changed_pixels": sum(any(px) for px in patch.getdata()),
                         "total_pixels": patch.width*patch.height,
                         "mean_absolute_rgb_difference": sum(ImageStat.Stat(patch).mean)/3}
    if case == "atlantis" and metrics["wing"]["changed_pixels"] < 30:
        raise ValueError(f"{lane} did not change the sampled wing silhouette")
    if case == "woomera" and metrics["modeled_runway"]["changed_pixels"] < 20:
        raise ValueError(f"{lane} did not smooth the distant modeled runway")
    return {"seconds": seconds, "samples": [1, 4], "identical_trajectory": True, "regions": metrics}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("root", "cache", "output"):
        parser.add_argument("--"+arg, required=True, type=lambda v: Path(v).resolve())
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "WaylandInput"))
    from flight_display import flight_display
    os.environ["ORBITER_COMMON_OBSERVER"] = str(args.root / "inputs/read_finalized_tick.so")
    CASES["atlantis"] = ("AtlantisGrapple.scn", ".05", 210, 1, 10, None)
    controls = args.output/"assets"
    high_tour_assets(args.root/"assets", controls)
    CASES["ksc-high"] = (str(controls/TOUR), ".1", 1528, 4, 152, None)
    CASES["runway"] = ("Runway33Circuit.scn", ".05", 170, 1, 8, None)
    woomera = Path(__file__).resolve().parent/"inputs/Woomera runway MSAA.scn"
    CASES["woomera"] = (str(woomera), ".05", 164, 1, 8, None)
    for count in (1, 4):
        root = args.output / str(count)
        root.mkdir(parents=True)
        (root/"assets").symlink_to(controls)
        (root/"engine").symlink_to(args.root/"engine")
        shutil.copytree(args.root/"inputs", root/"inputs")
        cfg = root/"inputs/flight.cfg"
        text = re.sub(r"^\s*SceneAntialias\s*=.*$", "", cfg.read_text(), flags=re.M | re.I)
        cfg.write_text(text.rstrip()+f"\nSceneAntialias = {count}\n")
        for lane in LANES:
            run = SimpleNamespace(root=root, cache=args.cache, output=root/"runs", renderer=lane, timeout=380, arm_stride=1)
            for case in CASES_TO_CHECK:
                if not fly(run, flight_display, case):
                    raise RuntimeError(f"{case} failed on {lane} at {count} samples")
    results = {}
    for lane in LANES:
        results[lane] = {case: compare(case, lane, [args.output/str(n)/"runs"/lane/case for n in (1,4)])
                         for case in CASES_TO_CHECK}
    (args.output/"results.json").write_text(json.dumps(results,indent=2)+"\n")


if __name__ == "__main__":
    main()
