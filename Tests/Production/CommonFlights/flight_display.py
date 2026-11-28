"""Start the distro Weston for replay-only flights, or use the instrumented input fixture."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
from types import SimpleNamespace


@contextmanager
def flight_display(dependencies, output, renderer="gl"):
    executable = os.environ.get("ORBITER_COMMON_WESTON")
    if not executable:
        from compositor import Compositor
        with Compositor(dependencies, output, renderer=renderer) as display:
            yield display
        return

    output.mkdir(parents=True)
    config = output / "weston.ini"
    config.write_text("[core]\nidle-time=0\n[shell]\npanel-position=none\nlocking=false\n")
    with tempfile.TemporaryDirectory(prefix="orbiter-wl-") as runtime:
        env = dict(os.environ, XDG_RUNTIME_DIR=runtime, WAYLAND_DISPLAY="orbiter-test", XDG_SESSION_TYPE="wayland")
        for key in ("DISPLAY", "LD_PRELOAD", "LD_LIBRARY_PATH"):
            env.pop(key, None)
        command = [executable, "--backend=headless", "--renderer=" + renderer, "--width=1920", "--height=1080",
                   "--scale=1", "--socket=orbiter-test", "--shell=desktop-shell.so",
                   "--config=" + str(config), "--log=" + str(output / "weston.log")]
        (output / "invocation.json").write_text(json.dumps(command, indent=2) + "\n")
        with (output / "console.log").open("w") as console:
            weston = subprocess.Popen(command, env=env, stdout=console, stderr=console)
            try:
                deadline = time.monotonic() + 15
                while time.monotonic() < deadline and weston.poll() is None:
                    if Path(runtime, "orbiter-test").is_socket():
                        if subprocess.run(["wayland-info"], env=env, stdout=subprocess.DEVNULL,
                                          stderr=console, timeout=5).returncode == 0:
                            break
                    time.sleep(.05)
                else:
                    raise RuntimeError(f"Private Weston did not become ready. See {output / 'weston.log'}")
                yield SimpleNamespace(environment=env)
            finally:
                if weston.poll() is None:
                    weston.terminate()
                    try:
                        weston.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        weston.kill()
                        weston.wait()
                (output / "lifecycle.json").write_text(json.dumps({"returncode": weston.returncode}) + "\n")
