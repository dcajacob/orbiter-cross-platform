"""Qualify stock camera tours through the installed Linux Qt launcher on a private seat."""
import json
import os
import re
import select
import shutil
import signal
import subprocess
import sys
import time
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from run_flights import digest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "WaylandInput"))
from compositor import Compositor


@dataclass(frozen=True)
class Tour:
    name: str
    script: str
    body: str
    location: tuple
    direction: tuple
    fov: float
    seconds: int


# The cameras are the last shots in the two stock Lua scripts. Quicksaves
# express height above the stock terrain and camera angles in degrees.
TOURS = (
    Tour("Solar system", "solsys2016", "Moon", (151.00734, -3.14795, 1432748.85), (177.62, -55.00), 6, 720),
    Tour("Earth views", "earthview2016", "Earth", (-106.43868, 32.88831, 1111.49), (-138.66, -16.62), 40, 150),
)
PROFILES = {"opengl": ("linux-profile.json", "OGLClient"), "vulkan": ("vulkan.json", "VulkanClient"),
            "d3d9": ("d3d9.json", "D3D9Client")}


def wait_for(label, probe, check_running=None, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if check_running:
            check_running()
        value = probe()
        if value:
            return value
        time.sleep(.1)
    raise TimeoutError(f"Timed out waiting for {label}")


def menu_position(path):
    if path.exists():
        with path.open("rb") as stream:
            stream.seek(max(0, os.fstat(stream.fileno()).st_size - 8192))
            for line in reversed(stream.read().splitlines()):
                fields = line.split(b",")
                if len(fields) == 6 and fields[0].isdigit() and fields[1] == b"##MenuInfoBar":
                    return int(fields[0]), float(fields[3])


def read_camera(save):
    text = save.read_text().split("BEGIN_CAMERA\n", 1)[1].split("END_CAMERA", 1)[0]
    return dict(line.strip().split(maxsplit=1) for line in text.splitlines() if line.strip())


def final_view(camera, tour):
    if (camera["TARGET"], camera["MODE"], camera["TRACKMODE"]) != (tour.body, "Extern", "Ground " + tour.body):
        return False
    actual = tuple(map(float, (camera["GROUNDLOCATION"] + " " + camera["GROUNDDIRECTION"] + " " + camera["FOV"]).split()))
    expected = (*tour.location, *tour.direction, tour.fov)
    tolerance = (.002, .002, 5, .18, .18, .02)
    return len(actual) == len(expected) and all(abs(a - b) <= t for a, b, t in zip(actual, expected, tolerance))


def prepare_profile(args, lane, tour, run):
    filename, module_name = PROFILES[lane]
    source = args.profiles / filename
    profile = json.loads(source.read_text())
    if profile["mode"] != "native" or profile["graphics"] != lane:
        raise ValueError(f"{source} must select native {lane}")
    def absolute(value):
        return (source.parent / value).resolve()
    for key in ("executable", "modules", "assets", "data", "planets", "keymap", "help", "xrsoundAssets"):
        if profile.get(key):
            profile[key] = str(absolute(profile[key]))
    assets = Path(profile["assets"])
    relative = Path("Scenarios/2024 Edition") / (tour.name + ".scn")
    scenario = assets / relative
    engine = Path(profile["executable"])
    library = Path(profile["modules"]) / "Graphics" / (module_name + ".so")
    # Tie launcher results to the same installed binaries and scripts as the stock matrix.
    library_paths = [library]
    inputs = [(engine, args.root / "engine/orbiter-production"),
              (library, args.root / "engine/NativeModules/Graphics" / library.name),
              (scenario, args.root / "assets" / relative),
              (assets / "Script" / (tour.script + ".lua"), args.root / "assets/Script" / (tour.script + ".lua"))]
    if lane == "d3d9":
        dxvk = engine.parent / "lib/libdxvk_d3d9.so.0"
        library_paths.append(dxvk)
        inputs.append((dxvk, args.root / "engine/lib" / dxvk.name))
    hashes = {}
    for launched, candidate in inputs:
        hashes[str(launched)] = digest(launched)
        if not launched.samefile(candidate) and hashes[str(launched)] != digest(candidate):
            raise ValueError(f"Launcher input differs from the release candidate: {launched}")

    overrides = {absolute(k): v for k, v in profile.pop("scenarioConfigs", {}).items()}
    origin = absolute(overrides.get(scenario, profile["config"]))
    session = run / "session"
    save = session / "Scenarios/Quicksave.scn"
    save.parent.mkdir(parents=True)
    config = session / "Orbiter.cfg"
    settings = origin.read_bytes().splitlines(keepends=True)
    controlled = {b"menubarmode", b"sceneantialias", b"fullscreen"}
    config.write_bytes(b"".join(line for line in settings if line.partition(b"=")[0].strip().lower() not in controlled)
                       + b"\nMenubarMode = 2\nSceneAntialias = 4\nFullscreen = FALSE\n")
    joystick = Path(str(origin) + ".joystick")
    if joystick.is_file():
        shutil.copy2(joystick, str(config) + ".joystick")
    profile.update(config=str(config), saves=str(save.parent))
    private_profile = run / filename
    private_profile.write_text(json.dumps(profile, indent=2) + "\n")
    (session / "menu-evidence.enabled").touch()
    qt = run / "settings/Orbiter"
    qt.mkdir(parents=True)
    (qt / "Orbiter Launchpad.conf").write_text(f"[simulator]\nlastScenario={scenario}\nstartPaused=false\n")
    (qt / "Orbiter Project Launcher.conf").write_text(f"[library]\nselected={private_profile}\n")
    return private_profile, engine, library_paths, scenario, save, hashes


@contextmanager
def launch_qt(args, seat, profile, run, capture_dir=None, lane=None):
    env = dict(seat.environment, QT_QPA_PLATFORM="wayland", SDL_VIDEODRIVER="wayland", SDL_AUDIODRIVER="dummy",
               XDG_CONFIG_HOME=str(run / "settings"), XDG_DATA_HOME=str(run / "data"), XDG_CACHE_HOME=str(run / "cache"))
    if capture_dir is not None and lane in ("vulkan", "d3d9"):
        env[f"ORBITER_{lane.upper()}_CAPTURE_DIR"] = str(capture_dir)
    # Trace the launcher's wait status only. The simulator runs normally.
    cmd = ["strace", "-D", "-qq", "-e", "trace=wait4,waitid", "-e", "signal=SIGCHLD",
           "-o", run / "launcher-wait.log", args.launcher, "--search", profile]
    with (run / "launcher.log").open("w") as log:
        proc = subprocess.Popen(cmd, env=env, cwd=run, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        try:
            yield proc
        finally:
            # Limit cleanup (including a failed, still-running flight) to this test's session.
            try:
                os.killpg(proc.pid, signal.SIGTERM)
                proc.wait(timeout=10)
            except ProcessLookupError:
                pass
            except subprocess.TimeoutExpired:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.wait()


def run_tour(args, lane, tour, run):
    run.mkdir(parents=True)
    profile, engine, libraries, scenario, save, hashes = prepare_profile(args, lane, tour, run)
    menu = run / "session/menu-windows.csv"
    capture_screenshots = bool(getattr(args, "capture_screenshots", False))
    capture_dir = (run / "screenshots") if capture_screenshots else None
    if capture_dir is not None:
        capture_dir.mkdir(parents=True, exist_ok=True)
    with Compositor(args.cache / "phase6-wayland-input-tools-final", run / "display", renderer="gl") as seat, \
            launch_qt(args, seat, profile, run, capture_dir=capture_dir, lane=lane) as launcher:
        def key(pid, code, down):
            seat.command(f"key {pid} {code} {int(down)}", allow_unmapped=not down)
            time.sleep(.2)

        def tap(pid, code, ctrl=False):
            if ctrl:
                key(pid, 29, True)
            key(pid, code, True)
            key(pid, code, False)
            if ctrl:
                key(pid, 29, False)

        def launcher_alive():
            if launcher.poll() is not None:
                raise RuntimeError(f"Launcher exited with status {launcher.returncode}")

        def flight_child():
            children = Path(f"/proc/{launcher.pid}/task/{launcher.pid}/children").read_text().split()
            return next((int(pid) for pid in children if Path(f"/proc/{pid}/exe").resolve() == engine), None)

        wait_for("launcher window", lambda: seat.surface(launcher.pid), launcher_alive)
        seat.command(f"focus {launcher.pid}")
        time.sleep(.5)
        tap(launcher.pid, 33, ctrl=True)  # Ctrl+F, Tab to selected scenario, Enter to launch
        tap(launcher.pid, 15)
        tap(launcher.pid, 28)
        pid = wait_for("simulator child", flight_child, launcher_alive)
        command = Path(f"/proc/{pid}/cmdline").read_bytes().decode().rstrip("\0").split("\0")
        (run / "command.json").write_text(json.dumps(command, indent=2) + "\n")
        for flag, value in (("--graphics", lane), ("--scenario", str(scenario)), ("--save", str(save))):
            if command[command.index(flag) + 1] != value:
                raise RuntimeError(f"Launcher used the wrong {flag}")
        if "--run" not in command:
            raise RuntimeError("Tour started paused")
        wait_for("simulator window", lambda: seat.surface(pid), launcher_alive)
        maps = Path(f"/proc/{pid}/maps").read_text()
        if any(" " + str(library) + "\n" not in maps for library in libraries):
            raise RuntimeError(f"Simulator did not load the expected {lane} libraries")

        # Track the launched process by identity even if the kit path changes later.
        poll = select.poll()
        pidfd = os.pidfd_open(pid)
        try:
            poll.register(pidfd, select.POLLIN)
            def alive():
                launcher_alive()
                if poll.poll(0):
                    raise RuntimeError(f"Simulator {pid} exited before the tour completed (see launcher-wait.log)")

            seat.command(f"focus {pid}")
            seat.command(f"move {pid} 80 220")
            def menu_at(shown, previous):
                position = menu_position(menu)
                if position and position[0] > previous and (position[1] >= 0) == shown:
                    return position
            menu_frames = [wait_for("initial hidden menu", lambda: menu_at(False, 10), alive)]
            start = time.monotonic()
            for shown in (True, False, True):
                tap(pid, 62)  # F4
                menu_frames.append(wait_for(f"F4 menu visible={shown}", lambda: menu_at(shown, menu_frames[-1][0]), alive))
            (run / "menu.json").write_text(json.dumps(menu_frames) + "\n")
            print(f"{lane} / {tour.name}: F4 open, hide and reopen verified", flush=True)

            previous = None
            samples = []
            deadline = start + tour.seconds + 240
            next_sample = start + min(30, tour.seconds / 2)
            while time.monotonic() < deadline:
                alive()
                if time.monotonic() < next_sample:
                    time.sleep(.5)
                    continue
                stamp = save.stat().st_mtime_ns if save.exists() else None
                tap(pid, 31, ctrl=True)  # Ctrl+S
                wait_for("new quicksave", lambda: save.is_file() and save.stat().st_mtime_ns != stamp, alive)
                camera = read_camera(save)
                elapsed = round(time.monotonic() - start, 2)
                samples.append({"seconds": elapsed, "camera": camera})
                (run / "camera-samples.json").write_text(json.dumps(samples, indent=2) + "\n")
                if final_view(camera, tour):
                    if camera == previous:
                        break
                    previous = camera
                else:
                    previous = None
                # Observe the tour in progress, then sample its final shot twice.
                delay = 4 if previous or elapsed >= tour.seconds - 10 else min(90, tour.seconds - 10 - elapsed)
                next_sample = time.monotonic() + delay
            else:
                raise RuntimeError(f"{tour.name} did not settle on its expected final camera")
            if not any(not final_view(sample["camera"], tour) for sample in samples):
                raise RuntimeError("No in-progress camera observed before the endpoint")
            alive()
            key(pid, 1, True)  # Escape closes a finished stock tour
            seat.command(f"key {pid} 1 0", allow_unmapped=True)
            wait_for("simulator exit and return to launcher",
                     lambda: poll.poll(0) and seat.surface(launcher.pid), launcher_alive)
        finally:
            os.close(pidfd)
        trace = (run / "launcher-wait.log").read_text()
        normal = re.search(rf"si_code=CLD_EXITED, si_pid={pid},[^}}]*si_status=0[,}}]", trace)
        if not normal:
            raise RuntimeError(f"Missing normal exit status 0 for simulator PID {pid}")
        session_log = (run / "session/orbiter-session.log").read_text(errors="replace")
        if not re.search(r"scene samples: 4 \(requested 4\)", session_log):
            raise RuntimeError("The tour did not run with 4× MSAA")
        result = dict(passed=True, renderer=lane, scenario=tour.name, command=command, pid=pid,
                      f4_menu_frames=menu_frames, final_camera=camera, elapsed_seconds=elapsed,
                      stable_seconds=round(elapsed - samples[-2]["seconds"], 2), exit_code=0,
                      returned_to_launcher=True, samples=4, sha256=hashes)
        if capture_dir is not None:
            result["screenshots"] = sorted(str(p) for p in capture_dir.glob("*") if p.is_file())
        return result
