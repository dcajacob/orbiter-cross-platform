# Linux release flight checks

Run `check_linux_release.py` to qualify the installed Qt launcher and the common
runtime together. The release passes when all five stock flights and their
controls pass on OpenGL, Vulkan and D3D9/DXVK, and **both stock camera tours
pass through the launcher on each renderer**. A failed or incomplete tour
fails the command.

Each tour runs on its own private Wayland seat. The check selects the stock
2024 Edition scenario in the Qt launcher and verifies the spawned command and
loaded renderer. It copies the selected configuration and joystick sidecar into
a fresh session, sets windowed 4× MSAA and an auto-hidden menu, and directs saves
there. F4 must visibly open, hide and reopen the menu. The stock script controls
the simulation clock. Two fresh quicksaves several seconds apart must agree on the
final camera, including its target, location, direction and field of view.
Solar system finishes with Earthrise from the Moon at about 12 minutes. Earth
views finishes over New Mexico at about 2½ minutes. Escape must return to the
launcher and the launcher must receive exit status 0 from that simulator PID.

The example uses the common player on the Linux qualification host. It needs
the Qt project launcher on PATH (or `--launcher /path/to/orbiter-qt-launcher`),
`strace`, the prepared Weston input fixture and Intel GPU access. Run with a
fresh SSD output directory. The prepared inputs include the compiled OpenGL
capture observer used by the five stock flights.

```sh
repo=/home/dan/GIT/orbiter-cross-platform
cache="$repo/out"
player="$cache/common-linux-msaa/player"
scratch=$(mktemp -d /var/tmp/dan-builds/orbiter-linux-release.XXXXXXXX)
export TMPDIR="$scratch"
mkdir "$scratch/kit"
ln -s "$player/engine" "$player/assets" "$player/profiles" "$scratch/kit/"
tar -xzf "$cache/common-linux-msaa/ubuntu24-flight-evidence.tar.gz" -C "$scratch/kit" inputs
git -C "$repo" archive codex/linux-release-launcher-tours Tests/Production/CommonFlights Tests/Production/WaylandInput | tar -x -C "$scratch"
suite="$scratch/Tests/Production/CommonFlights"
python3 "$suite/check_linux_release.py" --root "$scratch/kit" --cache "$cache" --output "$scratch/qualification"
work="$scratch/qualification/stock"
```

`qualification/release-results.json` records the aggregate verdict and each
renderer/scenario result. The `tours/` subdirectories retain the actual commands,
F4 input and menu geometry, camera samples, final saves, and process exit records.
`stock/results.json` contains the physics and image checks. The default is three
concurrent checks. Use `--jobs 1` to run serially or `--jobs 6` to fly all
six launcher tours concurrently on separate seats.

## Matched stock flights

The normal matrix uses a 50 ms fixed simulation step, or 500 ms for stock Earth-to-Moon playback, with isolated simulator and graphics random streams. The supplied configuration enables particle streams and vessel local lights. The fixed-step observer captures OpenGL at the same simulation tick as the Vulkan and DXVK backbuffers. Each new process gets an independent save location, user data directory and compositor. The ISS reload reads the save produced by that same renderer. A run directory must be new so a previous capture or save cannot satisfy the checks.

For the full-throttle visual check, fly the DG-S for eight seconds with streams and flames, flames alone, and both effects removed. Every run uses the same chase camera, thrust commands, and flight-state trace. The check compares pixels separately behind the nozzles and farther down the trail.

```sh
python3 "$suite/check_flight_effects.py" --root "$work" --cache "$cache" --output "$work/particle-controls"
```

The cockpit input looks down, holds the view, and commands both MFD mode changes and one HUD mode change at tick 30. The checks read the simulator mode transitions and compare actual display rectangles on the backbuffer at ticks 20 and 50. The ISS fixture approaches from seven metres. The arm fixture flies with one presentation per simulation tick, followed by a separate run displaying every fourth tick. The lunar scenario adds `TransitObserver.lua` to sample ground contact and position. Its stock flight recorder files are in the asset archive.

The common branch includes the native D3D9 build helper, host and OpenGL fixes, and the exact flight inputs. The D3D9 helper consumes the renderer commit pinned in `build_d3d9.py`, including live 3D cockpit displays and multi-body terrain. It compiles against the common simulator headers and generated SDK identifier. The runtime and SDK are paired by hash. See the kit instructions for manual launches and external add-on builds.

For the D3D9 HUD-off control, use a second copy of the inputs so the primary VC replay stays intact. This check compares the HUD and both MFD rectangles on matched frames. It also checks the lunar terrain draws, the Brighton Beach mesh uploads and the landing frame.

```sh
mkdir "$work/hud-control"
ln -s "$work/engine" "$work/assets" "$work/hud-control/"
cp -r "$work/inputs" "$work/hud-control/inputs"
cp "$suite/inputs/vc-hud-off.csv" "$work/hud-control/inputs/vc.csv"
python3 "$suite/run_flights.py" --root "$work/hud-control" --cache "$cache" --output "$work/control-runs" d3d9 vc
python3 "$suite/check_dxvk_views.py" --flights "$work/final/d3d9" --hud-off "$work/control-runs/d3d9/vc" --output "$work/dxvk-visual-checks.json"
```

The D3D9 dialog flight uses a private Wayland seat and a read-only Lua observer.
Run the following with an empty output path and the native input fixture in
the cache. The test uses the real F3 vessel list and the Atlantis RMS buttons.
It retains selected-vessel and attachment telemetry, backbuffers, and the
compositor's event log.

```sh
python3 "$suite/check_dialog_flight.py" --engine "$work/engine" \
  --assets "$work/assets" --cache "$cache" --output "$work/dialogs"
```

## Saved Linux controller profile

The OpenGL, Vulkan and native D3D9 modules load the Launchpad mapping beside
the active simulator configuration. For example, a flight launched with
`--config flight.cfg` reads `flight.cfg.joystick`. A mapped VelocityOne uses
the saved GUID, axes, direction, button chords and camera controls on each
renderer. The controls arm after centering the stick and moving the throttle.

The Linux tests below create and destroy their own kernel input devices. The
test account needs access to `/dev/uinput`, its resulting evdev nodes, the Intel
GPU and the existing private Weston fixture. Use fresh output directories on
the build SSD. When running the focused control test, keep the selected
profile unambiguous if another stick with the same USB identity is connected.

```sh
export TMPDIR="$work" VK_DRIVER_FILES=/usr/share/vulkan/icd.d/intel_icd.json
python3 "$suite/joystick/check.py" --engine "$work/engine" --assets "$work/assets" \
  --cache "$cache" --output "$work/control-checks"
python3 "$suite/joystick/fly_circuit.py" --engine "$work/engine" --assets "$work/assets" \
  --cache "$cache" --output "$work/joystick-circuits"
```

The first test checks controller inputs, actual main thrust, dialog focus,
cockpit camera motion, mapped keys and hotplug. The second routes the stock
DG-S runway circuit's pitch, roll, yaw and throttle demands through each
renderer’s live joystick polling. Its script operates the landing gear and
wheel brakes. Each flight uses its own private Wayland seat and event device.

When building a kit for a saved setup, pass `--joystick-profile` to
`package_linux_kit.py`. Its `fly` entry point uses the included mapping by
default. Set `ORBITER_CONFIG` to an existing config path to use its own sidecar.

## Runway local lighting

The common flight configuration enables both vessel lights and particle streams.
Run the same DG-S runway start with each local-light setting using a fresh output directory.

```sh
python3 "$suite/check_local_lights.py" --root "$work" --cache "$cache" --output "$work/light-controls"
```

Each renderer saves both backbuffers at eight simulation seconds with both main engines at full thrust. The check measures near and distant pavement, compares the lit pavement to OpenGL, and verifies that the two flight-state traces match byte for byte.

## Earth from Atlantis

The external Atlantis and Carina frame at 10 seconds is the orbital Earth reference view.
The cloud field and the band just inside the solid horizon use the previous OpenGL
frame as their target. The blue band outside the solid horizon uses the previous
Vulkan frame. Compare unmodified 1280 × 720 backbuffers from the same time and
camera. Extract the previous local-light build's reference frames, then run the check.

```sh
mkdir -p "$work/prior"
tar -xzf "$cache/common-linux-local-lights/ubuntu26-flight-evidence.tar.gz" -C "$work/prior" screens
python3 "$suite/check_orbital_earth.py" --reference "$work/prior/screens" --flights "$work/final" --output "$work/orbital-earth.json"
```

The check reports RGB error in 8-bit channel levels and the spatial correlation of fine cloud detail. Each scanline uses the solid horizon in the earlier D3D9 frame to locate its inner and outer bands. The asset archive beside this runtime includes the OpenGL limb shader.


## Scene anti-aliasing on Linux

OpenGL, Vulkan and D3D9/DXVK request four samples for windowed and fullscreen
flights by default. Set `SceneAntialias` in the active flight configuration to
1, 2, 4 or 8. One switches multisampling off. Native D3D9 also reads the legacy
D3D9Client.cfg setting when the flight configuration omits it. Each client logs
the effective sample count at startup. The launcher exposes the setting under
**Flight settings → Video → Anti-aliasing**.

The comparison flies Atlantis at 10 s and the stock **3 Minute Tour of Kennedy Space Center**
at 152 s. The KSC observer is 9 km above the ground. It also captures the
DG-S winglet at Runway 33 and Woomera’s modeled runway from 6.5 km altitude.
It checks sample counts, original backbuffers and byte-identical flight traces. Use a new SSD output directory.

```sh
python3 "$suite/check_msaa.py" --root "$work" --cache "$cache" --output "$work/msaa-controls"
```

## In-flight menu on the stock camera tours

For a short renderer debugging run, these replay cases inject F4 after loading
the stock scenarios and check the menu positions. The full release command above
exercises the launcher and verifies the scripted endings.

```sh
python3 "$suite/run_flights.py" --root "$work" --cache "$cache" \
  --output "$work/menu-tours" vulkan solar-menu earth-menu
```
