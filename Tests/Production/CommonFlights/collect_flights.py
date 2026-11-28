"""Save matched backbuffer pictures, input checksums and compressed flight evidence."""
import argparse
import hashlib
import json
import tarfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


LANES = {"opengl": "OpenGL", "vulkan": "Vulkan", "d3d9": "D3D9 / DXVK"}
CASES = {"runway": "DG-S runway circuit", "vc": "Delta-glider virtual cockpit",
         "iss": "ISS approach", "iss-reopen": "ISS after reload", "atlantis": "Atlantis and Carina",
         "moon": "Brighton Beach, Moon"}


def checksum(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def picture(folder, lane, case):
    if lane == "opengl":
        filename = "instrument-50.rgba" if case == "vc" else "scene.rgba"
        raw = Image.frombytes("RGBA", (1280, 720), (folder / filename).read_bytes())
        return raw.transpose(Image.Transpose.FLIP_TOP_BOTTOM).convert("RGB")
    with Image.open(folder / (lane + "-frame.bmp")) as raw:
        return raw.convert("RGB")


def contact_sheet(output, cases, name):
    w, h, gap = 416, 234, 12
    rowheight = h + 35
    canvas = Image.new("RGB", (3 * w + 4 * gap, 40 + len(cases) * rowheight + gap), "#f8f8f6")
    draw = ImageDraw.Draw(canvas)
    font = ImageFont.truetype("DejaVuSans.ttf", 18)
    bold = ImageFont.truetype("DejaVuSans-Bold.ttf", 21)
    for column, (lane, label) in enumerate(LANES.items()):
        x = gap + column * (w + gap)
        draw.text((x, 8), label, font=bold, fill="#142638")
        for row, case in enumerate(cases):
            y = 40 + row * rowheight
            if column == 0:
                draw.text((x, y), CASES[case], font=font, fill="#142638")
            source = output / "screens" / lane / (case + ".png")
            if source.exists():
                with Image.open(source) as original:
                    canvas.paste(original.resize((w,h), Image.Resampling.LANCZOS), (x, y + 29))
    canvas.save(output / name, quality=91, subsampling=0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--preview", action="store_true")
    args = parser.parse_args()
    for lane in LANES:
        dest = args.output / "screens" / lane
        dest.mkdir(parents=True, exist_ok=True)
        for case in CASES:
            folder = args.root / "final" / lane / case
            try:
                frame = picture(folder, lane, case)
            except FileNotFoundError:
                if args.preview:
                    continue
                raise
            frame.save(dest / (case + ".png"))
    contact_sheet(args.output, ["vc", "moon"], "cockpit-and-moon.jpg")
    contact_sheet(args.output, CASES, "all-flight-views.jpg")
    if args.preview:
        return
    inputs = args.root / "inputs"
    files = [p for p in inputs.iterdir() if p.is_file()]
    manifest = {"inputs": {p.name: checksum(p) for p in files}}
    for key, root in (("assets", args.root/"assets"), ("native_modules", args.root/"engine/NativeModules"),
                      ("celestial_data", args.cache/"native-celestial-data"), ("planet_archives", args.cache/"archive-data")):
        manifest[key] = {p.relative_to(root).as_posix(): checksum(p) for p in sorted(root.rglob("*")) if p.is_file()}
    (args.output / "input-checksums.json").write_text(json.dumps(manifest, indent=2)+"\n")
    traces = ["result.json", "launch.json", "numerics.json", "native-render-settings.json", "renderer-info.json",
              "scene-summary.json", "visual-meshes.csv", "input-events.csv", "flight-state.csv", "flight.log",
              "ground-contact.csv", "thrust-state.csv", "flight-effects.csv", "frames.csv", "vulkan-grapple.csv", "vulkan-circuit.csv", "transit.csv",
              "docked.scn", "undocked.scn"]
    with tarfile.open(args.output / "flight-evidence.tar.gz", "w:gz", compresslevel=3) as archive:
        for p in files:
            archive.add(p, arcname="inputs/" + p.name)
        archive.add(args.output / "input-checksums.json", arcname="input-checksums.json")
        archive.add(args.output / "results.json", arcname="results.json")
        archive.add(args.root / "host-ctest.log", arcname="host-ctest.log")
        for run in ("final", "final-sparse"):
            for lane in LANES:
                for case in (CASES if run == "final" else ["atlantis"]):
                    folder = args.root / run / lane / case
                    names = list(traces)
                    if case == "vc":
                        names.extend(["cockpit-state.csv", "mfd-0-20.json", "mfd-0-50.json", "mfd-1-20.json", "mfd-1-50.json"])
                    for name in names:
                        if (folder / name).is_file():
                            archive.add(folder / name, arcname=f"{run}/{lane}/{case}/{name}")
        archive.add(args.output / "screens", arcname="screens")


if __name__ == "__main__":
    main()
