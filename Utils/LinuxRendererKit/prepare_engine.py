"""Copy the common Linux runtime into a new player root and create its three profiles."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n")


def prepare(source, player):
    manifest = json.loads((source / "runtime.json").read_text())
    for name, expected in manifest["files"].items():
        if digest(source / name) != expected:
            raise ValueError(f"Source runtime manifest mismatch: {name}")
    if player.exists():
        raise FileExistsError(f"Choose a new staging directory: {player}")

    with tempfile.TemporaryDirectory(dir=player.parent) as temp:
        staged = Path(temp) / "player"
        engine = staged / "engine"
        shutil.copytree(source, engine)
        for file in sorted(engine.rglob("*")):
            if not file.is_file():
                continue
            with file.open("rb") as stream:
                if stream.read(4) != b"\x7fELF":
                    continue
            paths = []
            for directory in (engine, engine / "lib", engine / "NativeModules/Plugin"):
                rel = os.path.relpath(directory, file.parent)
                paths.append("$ORIGIN" if rel == "." else "$ORIGIN/" + rel)
            subprocess.run(["patchelf", "--set-rpath", ":".join(paths), file], check=True)

        fly = engine / "fly"
        script = fly.read_text()
        for variable, sibling in (("ORBITER_ASSETS", "assets"), ("ORBITER_PLANETS", "planets"),
                                  ("ORBITER_CELESTIAL_DATA", "data")):
            required = re.compile(r'^: "\$\{' + variable + r':\?[^{}]*\}"$', re.MULTILINE)
            default = variable + '=${' + variable + ':-"$runtime/../' + sibling + '"}'
            script, count = required.subn(default, script)
            if count != 1 and default not in script.splitlines():
                raise ValueError(f"Unrecognized {variable} setup in fly")
        fly.write_text(script)
        config = engine / "flight.cfg"
        settings = re.sub(r"^\s*SceneAntialias\s*=.*$", "", config.read_text(), flags=re.IGNORECASE | re.MULTILINE)
        config.write_text(settings.rstrip() + "\n\nSceneAntialias = 4\n")
        manifest["files"] = {name: digest(engine / name) for name in manifest["files"]}
        write_json(engine / "runtime.json", manifest)

        for lane in ("opengl", "vulkan", "d3d9"):
            folder = staged / "profiles" / lane
            folder.mkdir(parents=True)
            write_json(folder / "Launchpad profile.json", {
                "mode": "native", "graphics": lane, "executable": "../../engine/orbiter-production",
                "modules": "../../engine/NativeModules", "assets": "../../assets", "data": "../../data",
                "planets": "../../planets", "config": "../../engine/flight.cfg",
            })
        staged.rename(player)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_engine", type=Path)
    parser.add_argument("new_player", type=Path)
    args = parser.parse_args()
    prepare(args.source_engine, args.new_player)
