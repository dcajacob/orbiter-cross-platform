"""Fly the stock DG-S Runway 33 controller through Linux joystick events."""
import argparse
import concurrent.futures
import csv
import json
import math
import os
from pathlib import Path
import select
import shutil
import subprocess
import time

from check import Compositor, HERE, LANES, VirtualStick


def prepare(args):
    assets = args.output / "assets"
    subprocess.run(["cp", "-a", "--reflink=auto", args.assets, assets], check=True)
    script = (HERE.parent / "inputs/VulkanCircuit.lua").read_text()
    start = script.index("local function throttle(")
    end = script.index("local function setGear", start)
    script = script[:start] + """local rollCommand, pitchCommand, yawCommand, powerCommand = 0, 0, 0, 0
local demand = assert(io.open('stick-demand', 'w'))
local ack = assert(io.open('stick-ack', 'r'))
local function throttle(v) powerCommand = v end
local function elevator(v) pitchCommand = v end
local function aileron(v) rollCommand = v end
local function pilot()
    demand:write(string.format('%.5f %.5f %.5f %.5f %.5f\\n', oapi.get_simtime(), rollCommand, pitchCommand, yawCommand, powerCommand))
    demand:flush()
    assert(ack:read('*l'))
end
""" + script[end:]
    script = script.replace("ship:set_adclevel(AIRCTRL.RUDDER,rudder)", "yawCommand=rudder")
    script = script.replace("    proc.skip()", "    pilot()\n    proc.skip()")
    assert "ship:set_adclevel" not in script and "ship:set_thrustergrouplevel" not in script
    (assets / "Script/StickCircuit.lua").write_text(script)
    return assets


def axis(value):
    if abs(value) < .0005:
        return 0
    return round(math.copysign(.05 + .95 * abs(value), value) * 1000)


def process_tree(pid):
    yield pid
    children = Path(f"/proc/{pid}/task/{pid}/children")
    if children.exists():
        for child in children.read_text().split():
            yield from process_tree(int(child))


def fly(lane, args, assets, executable):
    path = args.output / lane
    path.mkdir()
    cfg = path / "flight.cfg"
    cfg.write_text("WindowWidth = 640\nWindowHeight = 360\nEnableParticleStreams = FALSE\n"
                   "JoystickIndex = 1\nJoystickDeadzone = 500\nJoystickThrottleSaturation = 9500\n"
                   "NativeJoystickThrottleAxis = 6\nNativeJoystickThrottleInverted = TRUE\nIgnoreThrottleOnStart = TRUE\n")
    shutil.copyfile(args.profile, path / "flight.cfg.joystick")
    scenario = path / "Runway.scn"
    scenario.write_text((HERE.parent / "inputs/Runway33Circuit.scn").read_text()
                        .replace("Script VulkanCircuit", "Script StickCircuit"))
    for name in ("stick-demand", "stick-ack"):
        os.mkfifo(path / name)
    engine = args.engine
    lib = os.pathsep.join(map(str, [engine, engine / "lib", engine / "NativeModules/Plugin"]))
    stick = VirtualStick(executable)
    try:
        stick.attach()
        stick.axes(0, 0, 0, -1000)
        with Compositor(args.cache / "phase6-wayland-input-tools-final", path / "display", renderer="gl") as seat, \
                (path / "flight.log").open("w") as log, \
                open(path / "stick-demand", "r+b", buffering=0) as demand, \
                open(path / "stick-ack", "r+b", buffering=0) as ack:
            env = dict(seat.environment, TMPDIR=str(path), LD_LIBRARY_PATH=lib, SDL_VIDEODRIVER="wayland", SDL_AUDIODRIVER="dummy",
                       XDG_DATA_HOME=str(path / "user"), XDG_CACHE_HOME=str(path / "cache"))
            # Restrict each flight to its own virtual controller, including when
            # several indistinguishable devices and saved profiles share a GPU.
            cmd = ["bwrap", "--die-with-parent", "--ro-bind", "/", "/", "--dev-bind", "/dev", "/dev",
                   "--bind", args.output, args.output, "--bind", seat.runtime, seat.runtime,
                   "--tmpfs", "/dev/input", "--dev-bind", stick.node, stick.node,
                   "--", engine / "orbiter-production", "--graphics", lane, "--assets", assets,
                   "--modules", engine / "NativeModules", "--data", args.cache / "native-celestial-data",
                   "--planets", args.cache / "archive-data", "--config", cfg, "--scenario", scenario,
                   "--fixed-step", ".05", "--run", "--evidence", path]
            # The OpenGL scene readback is reserved for exact-tick 1280x720 replays.
            if lane != "opengl":
                cmd.extend(["--capture-time", "80"])
            proc = subprocess.Popen(cmd, cwd=path, env=env, stdout=log, stderr=log)
            try:
                deadline = time.monotonic() + 720
                last = (0, 0, 0, -1000)
                while proc.poll() is None:
                    if time.monotonic() >= deadline:
                        raise RuntimeError(f"{lane} exceeded the circuit timeout")
                    if not select.select([demand], [], [], .3)[0]:
                        messages = (path / "flight.log").read_text(errors="replace")
                        if "Vulkan circuit completed:" in messages:
                            break
                        if "Touchdown outside runway zone" in messages or "did not complete the Runway" in messages:
                            raise RuntimeError(f"{lane} missed the landing")
                        continue
                    t, roll, pitch, yaw, power = map(float, demand.readline().split())
                    current = (axis(roll), axis(pitch), axis(yaw), round((2 * power - 1) * 950) if t > 2 else -1000)
                    for index, old, new in zip((0, 1, 2, 6), last, current):
                        if old != new:
                            stick.send(3, index, new)
                    last = current
                    ack.write(b"ok\n")
                if proc.poll() is not None:
                    raise RuntimeError(f"{lane} exited early with code {proc.returncode}")
                pid = next(pid for pid in process_tree(proc.pid) if seat.surface(pid))
                seat.command(f"focus {pid}")
                seat.command(f"key {pid} 1 1")
                if proc.wait(timeout=10):
                    raise RuntimeError(f"{lane} did not exit cleanly")
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=10)
    finally:
        stick.close()
    with (path / "vulkan-circuit.csv").open() as file:
        trajectory = list(csv.DictReader(file))
    landing = next(r for r in trajectory if r["phase"] == "rollout")
    return dict(touchdown_sample=landing, final_sample=trajectory[-1],
                maximum_agl_m=max(float(r["agl"]) for r in trajectory),
                maximum_abs_bank_deg=max(abs(float(r["bank"])) for r in trajectory))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("engine", "cache", "assets", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--lanes", nargs="+", choices=LANES, default=LANES)
    parser.add_argument("--profile", type=Path, default=HERE / "velocityone.joystick")
    args = parser.parse_args()
    for k in ("engine", "cache", "assets", "output"):
        setattr(args, k, getattr(args, k).resolve())
    args.output.mkdir(parents=True)
    exe = args.output / "virtual_stick"
    subprocess.run(["cc", "-O2", HERE / "virtual_stick.c", "-o", exe], check=True)
    assets = prepare(args)
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(args.lanes)) as pool:
        flights = {lane: pool.submit(fly, lane, args, assets, exe) for lane in args.lanes}
        report = {lane: task.result() for lane, task in flights.items()}
    (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
