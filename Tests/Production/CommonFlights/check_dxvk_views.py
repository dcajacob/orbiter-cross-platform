"""Check a matched pair of D3D9 HUD-on/off replays and the Brighton Beach capture."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re

from PIL import Image


HUD = (475, 32, 805, 245)
MFDS = ((352, 520, 530, 705), (750, 520, 928, 705))
BASE_MESH_FIELDS = ("surface_tiles", "ground_meshes", "building_meshes", "groups", "textures")


def image_region(path, box):
    with Image.open(path) as image:
        if image.size != (1280, 720):
            raise ValueError(f"Expected a 1280 by 720 viewport in {path}")
        return image.convert("RGB").crop(box).tobytes()


def pixels(rgb):
    return zip(rgb[::3], rgb[1::3], rgb[2::3])


def green_pixels(rgb):
    return sum(g > r + 55 and g > b + 55 for r, g, b in pixels(rgb))


def hud_modes(folder):
    with (folder / "cockpit-state.csv").open() as stream:
        return list(dict.fromkeys(int(row["hud"]) for row in csv.DictReader(stream)))


def frame(folder, index):
    return folder / "captures" / f"frame-{index:06}.bmp"


def check_hud(normal, control):
    before_on = image_region(frame(normal, 2), HUD)
    before_off = image_region(frame(control, 2), HUD)
    after_on = frame(normal, 5)
    after_off = frame(control, 5)
    mfd_matches = [image_region(after_on, box) == image_region(after_off, box) for box in MFDS]
    lit = green_pixels(image_region(after_on, HUD))
    unlit = green_pixels(image_region(after_off, HUD))
    normal_modes = hud_modes(normal)
    control_modes = hud_modes(control)
    return {
        "normal_modes": normal_modes,
        "control_modes": control_modes,
        "rectangle": HUD,
        "initial_views_match": before_on == before_off,
        "lit_pixels": lit,
        "control_lit_pixels": unlit,
        "both_mfds_unchanged_by_hud_control": mfd_matches,
        "passed": (normal_modes == [2, 1] and control_modes == [2, 0]
                   and before_on == before_off and lit > 100 and unlit < lit / 10 and all(mfd_matches)),
    }


def check_base(moon):
    log = (moon / "flight.log").read_text()
    bodies = re.findall(r"^D3D9/DXVK surface reference: (.+)$", log, re.M)
    base = re.search(r"^D3D9/DXVK base Brighton Beach: (\d+) surface tiles, (\d+) ground meshes, "
                     r"(\d+) building meshes, (\d+) groups, (\d+) textures", log, re.M)
    counts = dict(zip(BASE_MESH_FIELDS, map(int, base.groups()))) if base else {}
    capture = moon / "d3d9-frame.bmp"
    foreground = image_region(capture, (0, 500, 1280, 720))
    lit = sum(max(pixel) > 24 for pixel in pixels(foreground))
    coverage = lit / (len(foreground) // 3)
    with (moon / "frames.csv").open() as stream:
        at_site = min(csv.DictReader(stream), key=lambda row: abs(float(row["sim_seconds"]) - 308720.8527))
    draws = int(at_site["terrain_draws"])
    return {
        "surface_references": bodies,
        "base_mesh_counts": counts,
        "foreground_fraction": coverage,
        "terrain_draws": draws,
        "capture_sha256": hashlib.sha256(capture.read_bytes()).hexdigest(),
        "passed": (bodies == ["Earth", "Moon"] and all(counts.get(k, 0) > 0 for k in BASE_MESH_FIELDS[1:])
                   and coverage > 0.5 and draws > 0),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--flights", type=Path, required=True, help="The final/d3d9 directory")
    parser.add_argument("--hud-off", type=Path, required=True, help="The same VC flight with HUD mode 0 at tick 30")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    report = {"hud": check_hud(args.flights / "vc", args.hud_off), "brighton_beach": check_base(args.flights / "moon")}
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    return 0 if all(result["passed"] for result in report.values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
