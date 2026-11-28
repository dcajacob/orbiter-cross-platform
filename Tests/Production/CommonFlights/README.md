# Replaying the matched Linux flights

Use an empty SSD work directory and the prepared Linux data cache. This example uses the extracted engineering kit, the compiled read-only OpenGL capture observer from the evidence archive, and the local source branch `codex/common-linux-msaa`. The private Weston test compositor needs access to the Intel render device. It runs on its own socket.

```sh
repo=/home/dan/GIT/orbiter-cross-platform
cache="$repo/out"
artifacts="$cache/common-linux-msaa"
work=$(mktemp -d /var/tmp/dan-builds/orbiter-five-replay.XXXXXXXX)
export TMPDIR="$work"
mkdir "$work/engine"
tar -xzf "$artifacts/Orbiter-common-host-ubuntu24.04-amd64.tar.gz" -C "$work/engine"
tar -xzf "$cache/common-linux-orbital-earth/Orbiter-common-stock-assets.tar.gz" -C "$work"
tar -xzf "$artifacts/ubuntu24-flight-evidence.tar.gz" -C "$work" inputs
git -C "$repo" archive codex/common-linux-msaa Tests/Production/CommonFlights Tests/Production/WaylandInput | tar -x -C "$work"
suite="$work/Tests/Production/CommonFlights"
export ORBITER_COMMON_OBSERVER="$work/inputs/read_finalized_tick.so"
for renderer in opengl vulkan d3d9; do
  python3 "$suite/run_flights.py" --root "$work" --cache "$cache" --output "$work/final" "$renderer"
  python3 "$suite/run_flights.py" --root "$work" --cache "$cache" --output "$work/final-sparse" --arm-stride 4 "$renderer" atlantis
done
python3 "$suite/score_flights.py" --root "$work" --output "$work/results.json" --require-parity --require-samples 4
```

The normal matrix uses a 50 ms fixed simulation step, or 500 ms for stock Earth-to-Moon playback, with isolated simulator and graphics random streams. The supplied configuration enables particle streams and vessel local lights. The fixed-step observer captures OpenGL at the same simulation tick as the Vulkan and DXVK backbuffers. Each new process gets an independent save location, user data directory and compositor. The ISS reload reads the save produced by that same renderer. A run directory must be new so a previous capture or save cannot satisfy the checks.

For the full-throttle visual check, fly the DG-S for eight seconds with streams and flames, flames alone, and both effects removed. Every run uses the same chase camera, thrust commands, and flight-state trace. The check compares pixels separately behind the nozzles and farther down the trail.

```sh
python3 "$suite/check_flight_effects.py" --root "$work" --cache "$cache" --output "$work/particle-controls"
```

The cockpit input looks down, holds the view, and commands both MFD mode changes and one HUD mode change at tick 30. The checks read the simulator mode transitions and compare actual display rectangles on the backbuffer at ticks 20 and 50. The ISS fixture approaches from seven metres. The arm fixture flies with one presentation per simulation tick, followed by a separate run displaying every fourth tick. The lunar scenario adds `TransitObserver.lua` to sample ground contact and position. Its stock flight recorder files are in the asset archive.

The common branch includes the native D3D9 build helper, host and OpenGL fixes, and the exact flight inputs. The OpenGL/Vulkan simulator lineage is `9be3794a`. The D3D9 helper consumes the pinned renderer source from local branch `codex/dxvk-linux-msaa`, including live 3D cockpit displays and multi-body terrain. It compiles against the common simulator headers and generated SDK identifier. The runtime and SDK are paired by hash. See the kit instructions for manual launches and external add-on builds.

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

The two optional cases open, hide and reopen the in-flight menu after loading
the stock Solar system and Earth views scenarios. They check the visible
menu position after each F4 press and require a normal simulator exit.

```sh
python3 "$suite/run_flights.py" --root "$work" --cache "$cache" \
  --output "$work/menu-tours" vulkan solar-menu earth-menu
```
