"""Compare the matched Atlantis backbuffers to their cloud, haze and limb references."""
import argparse
import json
from math import sqrt
from pathlib import Path
from statistics import correlation, mean

from PIL import Image, ImageChops, ImageStat
from check_earth_view import EARTH, detail
from collect_flights import LANES, picture


def horizon_offsets(reference):
    # This earlier D3D9 capture ends at the solid surface. Locate the first
    # dark sky pixel on each clear scanline, away from the ship and overlays.
    pixels = reference.load()
    offsets = []
    for y in range(460, 671):
        x = next(x for x in range(190, 365) if max(pixels[x, y]) < 12)
        if not 290 < x < 335:
            raise ValueError(f"Unexpected Atlantis horizon at ({x}, {y}); check the reference frame")
        offsets.append((x, y))
    return offsets


def band(frame, offsets, start, stop):
    strip = Image.new("RGB", (stop-start, len(offsets)))
    for row, (x, y) in enumerate(offsets):
        strip.paste(frame.crop((x+start, y, x+stop, y+1)), (0, row))
    return strip


def rms(a, b):
    channels = ImageStat.Stat(ImageChops.difference(a, b)).rms
    return sqrt(mean(v*v for v in channels))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", required=True, type=Path, help="screens directory from the preceding local-light build")
    parser.add_argument("--flights", required=True, type=Path, help="final directory from a fresh five-flight replay")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    prior = {k: Image.open(args.reference / k / "atlantis.png").convert("RGB") for k in LANES}
    frames = {k: picture(args.flights / k / "atlantis", k, "atlantis") for k in LANES}
    offsets = horizon_offsets(prior["d3d9"])
    cloud = prior["opengl"].crop(EARTH)
    live_cloud = frames["opengl"].crop(EARTH)
    haze = band(prior["opengl"], offsets, -65, -6)
    limb = band(prior["vulkan"], offsets, 10, 35)
    cloud_detail = detail(prior["opengl"])

    def measure(image, include_live=False):
        entry = {
            "cloud_rms": rms(image.crop(EARTH), cloud),
            "inner_haze_rms": rms(band(image, offsets, -65, -6), haze),
            "outer_limb_rms": rms(band(image, offsets, 10, 35), limb),
            "cloud_detail_correlation": correlation(detail(image), cloud_detail),
            "cloud_field_mean_rgb": ImageStat.Stat(image.crop(EARTH)).mean,
        }
        if include_live:
            entry["cloud_rms_vs_opengl"] = rms(image.crop(EARTH), live_cloud)
        return entry

    before = {k: measure(image) for k, image in prior.items()}
    after = {k: measure(image, include_live=True) for k, image in frames.items()}
    # prior["opengl"] predates ocean glint (d12e4657); guard OpenGL against historical
    # drift while enforcing tight cross-engine orbital Earth + ocean glint parity.
    passed = (
        after["opengl"]["cloud_rms"] <= 6
        and all(
            v["cloud_rms"] <= 8
            and v["cloud_rms_vs_opengl"] <= 6
            and v["inner_haze_rms"] <= 6
            and v["outer_limb_rms"] <= 2.5
            and v["cloud_detail_correlation"] >= 0.60
            for v in after.values()
        )
    )
    report = {"passed": passed, "frame_seconds": 10, "cloud_rectangle": EARTH,
              "scanlines_inclusive": [460, 670], "haze_offsets_half_open": [-65, -6],
              "limb_offsets_half_open": [10, 35], "before": before, "after": after}
    args.output.write_text(json.dumps(report, indent=2)+"\n")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
