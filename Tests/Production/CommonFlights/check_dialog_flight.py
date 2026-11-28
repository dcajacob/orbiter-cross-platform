"""Fly AtlantisRMS using real keyboard and pointer input on a private Weston seat."""
import argparse
import csv
import hashlib
import json
import math
import os
import shutil
from pathlib import Path
import subprocess
import sys
import time

from PIL import Image

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "WaylandInput"))
from compositor import Compositor


def prepare(assets, output):
    # Keep the stock files read-only and install one passive Lua observer.
    overlay = output / "assets"
    shutil.copytree(assets, overlay)
    shutil.copy2(HERE / "inputs/DialogArmObserver.lua", overlay / "Script/DialogArmObserver.lua")
    stock = HERE.parents[2] / "OVP/VulkanClient/AtlantisRMS.scn"
    scenario = output / "AtlantisRMS.scn"
    scenario.write_text(stock.read_text().replace("  System Sol\n", "  System Sol\n  Script DialogArmObserver\n"))
    (output / "flight.cfg").write_text(
        "WindowWidth = 1000\nWindowHeight = 670\nEnableParticleStreams = FALSE\nMouseFocusMode = 1\n")
    (output / "menu-evidence.enabled").touch()
    return overlay, scenario


class Pilot:
    def __init__(self, seat, process, output):
        self.seat = seat
        self.process = process
        self.output = output
        self.frames = output / "frames"
        self.phases = {}

    def wait(self, description, predicate, timeout=30):
        until = time.monotonic() + timeout
        while time.monotonic() < until:
            if self.process.poll() is not None:
                raise RuntimeError(f"Simulator exited {self.process.returncode} while waiting for {description}")
            result = predicate()
            if result:
                return result
            time.sleep(0.035)
        raise RuntimeError(f"Timed out waiting for {description}")

    def command(self, action, *values):
        self.seat.command(" ".join(map(str, [action, self.process.pid, *values])))

    def move(self, x, y):
        self.command("move", x, y)
        time.sleep(0.15)

    def button(self, down):
        self.command("button", 272, int(down))

    def click(self, x, y):
        self.move(x, y)
        self.button(True)
        time.sleep(0.15)
        self.button(False)
        time.sleep(0.25)

    def key(self, keycode, down):
        self.command("key", keycode, int(down))
        time.sleep(0.12)

    def drag(self, x, y, target_x, target_y):
        self.move(x, y)
        self.button(True)
        time.sleep(0.15)
        self.move(target_x, target_y)
        self.button(False)
        time.sleep(0.25)

    def sample(self):
        path = self.output / "rms.csv"
        if not path.is_file():
            return {}
        with path.open() as stream:
            rows = [row for row in csv.DictReader(stream) if row.get("payload_z")]
        return rows[-1] if rows else {}

    def capture(self, name):
        before = set(self.frames.glob("*.bmp"))
        def complete_frame():
            fresh = sorted(set(self.frames.glob("*.bmp")) - before)
            return fresh[-2] if len(fresh) >= 2 else None
        path = self.wait(name + " backbuffer", complete_frame)
        with Image.open(path) as frame:
            frame.save(self.output / (name + ".png"))
        self.phases[name] = self.sample()
        return self.phases[name]

    def shoulder(self, description, reached):
        self.move(591, 357)
        self.button(True)
        try:
            self.wait(description, lambda: reached(self.sample()))
        finally:
            self.button(False)

    def fly(self):
        self.wait("Atlantis telemetry", self.sample, 60)
        self.wait("mapped flight window", lambda: self.seat.surface(self.process.pid))
        self.command("focus")
        self.move(620, 480)
        self.key(61, True)  # F3
        self.key(61, False)
        assert self.capture("select")["focus"] == "Atlantis"
        self.click(109, 159)  # Carina in the vessel list
        self.click(284, 160)  # Select
        self.wait("Carina focus", lambda: self.sample()["focus"] == "Carina")
        self.capture("carina-selected")
        self.click(284, 183)  # Previous
        self.wait("Atlantis focus", lambda: self.sample()["focus"] == "Atlantis")
        self.click(348, 70)
        self.move(620, 480)
        self.key(29, True)  # Ctrl+Space
        self.key(57, True)
        self.key(57, False)
        self.key(29, False)
        self.capture("control")
        self.click(115, 143)  # RMS Operation
        self.capture("rms")
        self.drag(160, 70, 670, 70)   # Move RMS and expose all six joints.
        self.drag(916, 337, 916, 558)
        self.click(398, 70)  # Close the underlying Atlantis Control window.
        start = self.capture("arm-ready")
        assert start["arm_mated"] == start["payload_mated"] == "0" and float(start["gap"]) > 1
        self.shoulder("tip within grapple range", lambda row: float(row["gap"]) < 0.12)
        self.click(655, 404)  # Grapple
        grab = self.capture("grappled")
        assert grab["arm_mated"] == grab["payload_mated"] == "1" and float(grab["gap"]) < 0.05
        def position(row):
            return [float(row["payload_" + axis]) for axis in "xyz"]
        self.shoulder("attached payload travel", lambda row: math.dist(position(row), position(grab)) >= 3)
        carry = self.capture("carried")
        assert carry["arm_mated"] == carry["payload_mated"] == "1" and float(carry["gap"]) < 0.05
        carried = math.dist(position(carry), position(grab))
        assert carried >= 3
        self.click(655, 404)  # Release, at the same location as Grapple.
        released = self.capture("released")
        assert released["arm_mated"] == released["payload_mated"] == "0"
        assert math.dist(position(released), position(carry)) < 0.1
        self.shoulder("arm clear of the free satellite", lambda row: float(row["gap"]) > 2.5)
        clear = self.capture("clear")
        assert clear["arm_mated"] == clear["payload_mated"] == "0"
        assert float(clear["gap"]) > 2.5 and math.dist(position(clear), position(released)) < 0.1
        self.click(908, 70)
        self.capture("closed")
        self.move(620, 480)
        self.command("key", 1, 1)  # Escape ends the simulator before a key-up is needed.
        if self.process.wait(timeout=10) != 0:
            raise RuntimeError("Simulator failed to exit normally")
        return {"passed": True, "carry_m": carried, "clearance_m": float(clear["gap"]), "phases": self.phases}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("engine", "assets", "cache", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    engine, cache, output = args.engine.resolve(), args.cache.resolve(), args.output.resolve()
    output.mkdir(parents=True)
    (output / "frames").mkdir()
    assets, scenario = prepare(args.assets.resolve(), output)
    command = [engine / "orbiter-production", "--graphics", "d3d9", "--assets", assets,
               "--data", cache / "native-celestial-data", "--modules", engine / "NativeModules",
               "--planets", cache / "archive-data", "--scenario", scenario, "--config", output / "flight.cfg",
               "--evidence", output, "--save", output / "final.scn", "--run"]
    with Compositor(cache / "phase6-wayland-input-tools-final", output / "display", renderer="gl") as seat:
        env = dict(seat.environment, SDL_VIDEODRIVER="wayland", SDL_AUDIODRIVER="dummy",
                   LD_LIBRARY_PATH=os.pathsep.join(map(str, [engine, engine / "lib", engine / "NativeModules/Plugin"])),
                   XDG_DATA_HOME=str(output / "user"), XDG_CACHE_HOME=str(output / "cache"),
                   ORBITER_D3D9_CAPTURE_DIR=str(output / "frames"), ORBITER_D3D9_CAPTURE_FPS="2")
        with (output / "flight.log").open("w") as log:
            process = subprocess.Popen(command, cwd=output, env=env, stdout=log, stderr=log)
            try:
                result = Pilot(seat, process, output).fly()
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=15)
    for name, path in [("host", engine / "orbiter-production"),
                       ("renderer", engine / "NativeModules/Graphics/D3D9Client.so")]:
        with path.open("rb") as stream:
            result[name + "_sha256"] = hashlib.file_digest(stream, "sha256").hexdigest()
    (output / "dialog-flight.json").write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()
