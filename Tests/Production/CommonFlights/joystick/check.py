"""Exercise a saved controller profile through a private Wayland flight and Linux uinput."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "WaylandInput"))
from compositor import Compositor

LANES = ("opengl", "vulkan", "d3d9")


class VirtualStick:
    def __init__(self, executable):
        self.executable = executable
        self.process = None

    def attach(self, parked=False):
        self.process = subprocess.Popen(
            [self.executable] + (["parked"] if parked else []),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        name = self.process.stdout.readline().strip()
        if not name:
            raise RuntimeError("The fixture could not create a virtual flightstick")
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            nodes = list((Path("/sys/devices/virtual/input") / name).glob("event*"))
            if nodes and os.access(Path("/dev/input") / nodes[0].name, os.R_OK):
                self.node = Path("/dev/input") / nodes[0].name
                time.sleep(.3)
                return
            time.sleep(.03)
        raise RuntimeError("The controller event node is unreadable")

    def send(self, event_type, code, value):
        self.process.stdin.write(f"{event_type} {code} {value}\n")
        self.process.stdin.flush()
        if self.process.stdout.readline().strip() != "ok":
            raise RuntimeError("The virtual controller did not acknowledge input")

    def axes(self, roll, pitch, yaw, throttle):
        for axis, value in zip((0, 1, 2, 6), (roll, pitch, yaw, throttle)):
            self.send(3, axis, value)

    def button(self, index, down):
        self.send(1, 256 + index if index < 8 else 288 + index - 8, int(down))

    def close(self):
        if self.process is not None and self.process.poll() is None:
            self.process.stdin.close()
            self.process.wait(timeout=5)
        self.process = None


def run(lane, path, args, stick):
    path.mkdir(parents=True)
    for flag in ("menu-evidence", "ui-evidence", "vc-picking"):
        (path / (flag + ".enabled")).touch()
    cfg = path / "flight.cfg"
    cfg.write_text(
        "WindowWidth = 800\nWindowHeight = 480\nEnableParticleStreams = FALSE\n"
        "MouseFocusMode = 1\nJoystickIndex = 1\nIgnoreThrottleOnStart = TRUE\n"
        "JoystickDeadzone = 500\nJoystickThrottleSaturation = 9500\n"
        "NativeJoystickThrottleAxis = 6\nNativeJoystickThrottleInverted = TRUE\n")
    shutil.copyfile(args.profile, path / "flight.cfg.joystick")
    seed = (HERE.parent / "inputs/Runway33Circuit.scn").read_text()
    scenario = path / "Ready.scn"
    scenario.write_text(seed.replace("  Script VulkanCircuit\n", "").replace("MODE Extern", "MODE Cockpit"))
    engine = args.engine
    lib = os.pathsep.join(map(str, [engine, engine / "lib", engine / "NativeModules/Plugin"]))
    commands = []
    stick.attach()
    try:
        stick.axes(900, -900, 800, -1000)
        with Compositor(args.cache / "phase6-wayland-input-tools-final", path / "display", renderer="gl") as seat, \
                (path / "flight.log").open("w") as log:
            env = dict(seat.environment, LD_LIBRARY_PATH=lib, SDL_VIDEODRIVER="wayland", SDL_AUDIODRIVER="dummy",
                       XDG_DATA_HOME=str(path / "user"), XDG_CACHE_HOME=str(path / "cache"))
            cmd = [engine / "orbiter-production", "--graphics", lane, "--assets", args.assets,
                   "--modules", engine / "NativeModules", "--data", args.cache / "native-celestial-data",
                   "--planets", args.cache / "archive-data", "--config", cfg, "--scenario", scenario,
                   "--run", "--evidence", path]
            process = subprocess.Popen(cmd, cwd=path, env=env, stdout=log, stderr=log)

            def mark(name):
                trace = path / "input-state.csv"
                commands.append([name, time.monotonic(), trace.stat().st_size if trace.exists() else 0])

            def step(name, action, *values):
                mark(name)
                action(*values)
                time.sleep(.7)
                if process.poll() is not None:
                    raise RuntimeError(f"{lane} exited during {name}")

            def key(code):
                seat.command(f"key {process.pid} {code} 1")
                time.sleep(.08)
                seat.command(f"key {process.pid} {code} 0")

            def click(x, y):
                seat.command(f"move {process.pid} {x} {y}")
                time.sleep(.1)
                seat.command(f"button {process.pid} 272 1")
                time.sleep(.12)
                seat.command(f"button {process.pid} 272 0")

            try:
                mark("startup")
                deadline = time.monotonic() + 30
                while not seat.surface(process.pid):
                    if process.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError(f"{lane} failed to map the flight window")
                    time.sleep(.05)
                seat.command(f"focus {process.pid}")
                time.sleep(.8)
                step("center", stick.axes, 0, 0, 0, -1000)
                step("deadzone", stick.axes, 25, -25, 20, -990)
                step("roll_only", stick.axes, 500, 0, 0, -1000)
                step("pitch_only", stick.axes, 0, -700, 0, -1000)
                step("yaw_only", stick.axes, 0, 0, 600, -1000)
                step("roll_pitch_yaw", stick.axes, 500, -700, 600, -1000)
                step("alternate", stick.button, 6, True)
                step("throttle", stick.axes, 0, 0, 0, 1000)
                step("release_alternate", stick.button, 6, False)
                step("idle", stick.axes, 0, 0, 0, -1000)
                step("F3", key, 61)
                step("hover_dialog", click, 120, 145)
                step("while_dialog", stick.axes, -800, 500, 500, 1000)
                step("close_dialog", click, 348, 70)
                seat.command(f"move {process.pid} 610 400")
                step("after_dialog", stick.axes, 800, 400, -200, -1000)
                step("disconnect", stick.close)
                step("reconnect", stick.attach, True)
                step("recenter", stick.axes, 0, 0, 0, 1000)
                step("after_reconnect", stick.axes, -700, 600, 0, -1000)
                step("hat", stick.send, 3, 16, 1)
                step("hat_release", stick.send, 3, 16, 0)
                step("ministick", stick.send, 3, 3, 800)
                step("ministick_release", stick.send, 3, 3, 0)
                step("modifier_shortcut", stick.button, 20, True)
                step("modifier_release", stick.button, 20, False)
                step("shortcut", stick.button, 15, True)
                step("shortcut_release", stick.button, 15, False)
                mark("done")
                seat.command(f"key {process.pid} 1 1")
                if process.wait(timeout=8):
                    raise RuntimeError(f"{lane} did not close cleanly")
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=10)
                (path / "actions.json").write_text(json.dumps(commands, indent=2) + "\n")
    finally:
        stick.close()


def rows(path):
    with path.open() as stream:
        return list(csv.DictReader(stream))


def score(path):
    raw = (path / "input-state.csv").read_bytes()
    inputs = rows(path / "input-state.csv")
    thrust = rows(path / "thrust-state.csv")
    ui = {int(r["tick"]): r for r in rows(path / "ui-state.csv")}
    camera = {int(r["tick"]): r for r in rows(path / "cockpit-camera.csv")}
    actions = json.loads((path / "actions.json").read_text())
    # Trace writes are buffered. Select the middle of each sustained 0.7 s
    # plateau, leaving room for both a buffer flush and input/render latency.
    ticks = {}
    for (name, _, start), (_, _, end) in zip(actions, actions[1:]):
        assert end > start, (name, "flight made no progress")
        ticks[name] = raw[:(start + end) // 2].count(b"\n") + 6

    def axes(name, expected):
        i = ticks[name]
        return all(all(abs(int(row[k]) - v) <= 1 for k, v in zip(("x", "y", "rz"), expected))
                   for row in inputs[i - 2:i + 3])

    def main(name):
        return float(thrust[ticks[name]]["main"])

    def phi(name):
        return float(camera[ticks[name]]["phi"])

    events = rows(path / "input-events.csv")
    def button_edge(name, code, control=False):
        return any(abs(int(r["tick"]) - ticks[name]) < 30 and r["down"] == "1" and
                   int(r["key"]) == code and (not control or r["lctrl"] == "1") for r in events)

    windows = rows(path / "menu-windows.csv")
    deflection = (474, -684, 579)
    checks = {
        "startup_parked": axes("startup", (0, 0, 0)) and main("startup") == 0,
        "center_noise": axes("deadzone", (0, 0, 0)) and main("deadzone") == 0,
        "roll": axes("roll_only", (474, 0, 0)),
        "pitch": axes("pitch_only", (0, -684, 0)),
        "yaw": axes("yaw_only", (0, 0, 579)),
        "simultaneous_axes": axes("roll_pitch_yaw", deflection),
        "alternate_button": axes("alternate", deflection) and inputs[ticks["alternate"]]["alternate"] == "1"
                            and inputs[ticks["release_alternate"]]["alternate"] == "0",
        "reversed_throttle": main("throttle") == 1 and main("idle") == 0,
        "f3_open": any("Select spacecraft" in r["name"] for r in windows),
        "dialog_captures": ui[ticks["while_dialog"]]["capture_keyboard"] == "1"
                           and axes("while_dialog", (0, 0, 0)) and main("while_dialog") == 0,
        "dialog_resume": ui[ticks["after_dialog"]]["capture_keyboard"] == "0"
                         and axes("after_dialog", (789, 368, -158)),
        "disconnect_neutral": axes("disconnect", (0, 0, 0)) and main("disconnect") == 0,
        "reconnect_parked": all(int(row[k]) == 0 for row in inputs[ticks["reconnect"]:ticks["recenter"]]
                                for k in ("x", "y", "rz"))
                            and all(float(r["main"]) == 0 for r in thrust[ticks["disconnect"]:ticks["after_reconnect"]]),
        "reconnect_rearmed": axes("after_reconnect", (-684, 579, 0)),
        "H1_quicklook_and_restore": abs(phi("hat") - phi("after_reconnect")) > .6
                                    and abs(phi("hat_release") - phi("after_reconnect")) < .01,
        "H2_continuous_look": abs(phi("ministick_release") - phi("hat_release")) > .1,
        "saved_modified_shortcut": button_edge("modifier_shortcut", 183, True),
        "saved_view_shortcut": button_edge("shortcut", 59),
    }
    return {"passed": all(checks.values()), "checks": checks, "sample_ticks": ticks,
            "sha256_profile": hashlib.sha256((path / "flight.cfg.joystick").read_bytes()).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--score-only", action="store_true")
    for option in ("engine", "cache", "assets"):
        parser.add_argument("--" + option, type=Path)
    parser.add_argument("--profile", type=Path, default=HERE / "velocityone.joystick")
    parser.add_argument("--lanes", nargs="+", choices=LANES, default=LANES)
    args = parser.parse_args()
    if not args.score_only:
        for option in ("engine", "cache", "assets"):
            if getattr(args, option) is None:
                parser.error(f"--{option} is required to fly")
            setattr(args, option, getattr(args, option).resolve())
        args.output = args.output.resolve()
        args.output.mkdir(parents=True)
        exe = args.output / "virtual_stick"
        subprocess.run(["cc", "-std=c11", "-D_GNU_SOURCE", "-O2", HERE / "virtual_stick.c", "-o", exe], check=True)
        for lane in args.lanes:
            run(lane, args.output / lane, args, VirtualStick(exe))
    report = {lane: score(args.output / lane) for lane in args.lanes}
    (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n")
    for lane, result in report.items():
        print(lane, "PASS" if result["passed"] else [k for k, v in result["checks"].items() if not v])
    return 0 if all(r["passed"] for r in report.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
