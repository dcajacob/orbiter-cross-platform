"""Check the cloud switch in matched orbital backbuffers against both other renderers."""
import argparse
import hashlib
import json
import math
from pathlib import Path
from statistics import correlation
from PIL import ImageFilter, ImageStat
from collect_flights import picture

# Earth only, inside the limb and clear of spacecraft and overlays at ten seconds.
EARTH = (4, 165, 170, 625)
HULL = (761, 363, 789, 391)


def detail(frame):
    grey = frame.crop(EARTH).convert("L")
    smooth = grey.filter(ImageFilter.GaussianBlur(3))
    return [a-b for a, b in zip(grey.getdata(), smooth.getdata())]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--flights", required=True, type=Path)
    parser.add_argument("--cloud-off", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    runs = {lane: args.flights / lane / "atlantis" for lane in ("opengl", "vulkan", "d3d9")}
    images = {lane: picture(path, lane, "atlantis") for lane, path in runs.items()}
    images["cloud_off"] = picture(args.cloud_off, "vulkan", "atlantis")
    features = {name: detail(image) for name, image in images.items()}
    matches = {renderer: {mode: correlation(features[renderer], features[mode]) for mode in ("vulkan", "cloud_off")}
               for renderer in ("opengl", "d3d9")}
    rms = {name: math.sqrt(sum(x*x for x in samples)/len(samples)) for name, samples in features.items()}
    on = runs["vulkan"]
    archive_enabled = "Vulkan cloud map: Earth " in (on / "flight.log").read_text()
    archive_disabled = "Vulkan cloud map: Earth " not in (args.cloud_off / "flight.log").read_text()
    hull_equal = images["vulkan"].crop(HULL).tobytes() == images["cloud_off"].crop(HULL).tobytes()
    physics_equal = digest(on / "flight-state.csv") == digest(args.cloud_off / "flight-state.csv")
    passed = (archive_enabled and archive_disabled and hull_equal and physics_equal
              and rms["vulkan"] > 2*rms["cloud_off"]
              and all(values["vulkan"] > max(0.3, values["cloud_off"] + 0.2) for values in matches.values()))
    report = {"passed": passed, "earth_rectangle": EARTH, "hull_rectangle": HULL,
              "archive_enabled": archive_enabled, "archive_disabled": archive_disabled,
              "cloud_switch_hull_crop_identical": hull_equal, "cloud_switch_flight_state_identical": physics_equal,
              "mean_rgb": {name: ImageStat.Stat(im.crop(EARTH)).mean for name, im in images.items()},
              "luminance_detail_rms": rms, "spatial_correlation": matches}
    args.output.write_text(json.dumps(report,indent=2)+"\n")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
