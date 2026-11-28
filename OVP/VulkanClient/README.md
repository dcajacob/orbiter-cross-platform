# Runway 33 Vulkan client

This opt-in client draws vessel exteriors and the stock 2D pilot panel on Windows and Linux
using SDL3's Vulkan backend and shared SPIR-V shaders. `Runway33.scn` starts
the stock DG-S at Kennedy. `ShuttleA-Runway33.scn` places an unloaded stock
Shuttle-A at the same position, heading, and scenario time for comparison.

Both vessels use the same mesh slots, group visibility, texture lookup, and
Orbiter ambient, diffuse, emissive, and specular material properties. Mesh
animations run in each slot's local coordinates before applying its vessel
offset. The ground shadow follows that same geometry. The Vulkan client reads
`EnableVesselShadows` each frame. Disabling it clears existing vessel shadows
and skips projection. The 100 km projection limit uses height above the body's
reference sphere, so moving away from Kennedy at low altitude keeps the shadow
on the sunlit terrain.

The client preserves authored vessel texture mip levels and generates any
missing levels at upload. Vessel skins use 4× anisotropic filtering to keep
fine patterns such as the ISS solar cells stable when viewed at an angle.

## Atlantis arm and Carina

For a manual flight, install the `AtlantisGrapple` component and start
**Vulkan → AtlantisRMS** unpaused. Press **Ctrl+Space** and click **RMS Operation**.
Hold the left shoulder yaw arrow until the arm tip reaches Carina, then click
**Grapple**. Hold the same arrow to carry Carina and click **Release**.
Move the arm once more to see the tip pull clear. Close both dialogs to
resume keyboard flight controls.

Install the `AtlantisGrapple` CMake component into the runtime assets and
launch **Vulkan → AtlantisGrapple** unpaused with the matching Atlantis module.
The stock Carina satellite coasts toward the deployed arm at 0.7 m/s. The
scenario sends Atlantis its **8** key to grapple, **9** to move the arm toward
stow, and **8** again to release while the arm is moving.

For the repeatable flight, use a 0.05-second fixed step and run for 30 seconds.
`vulkan-grapple.csv` records both vessels' attachment states, the tip and
fixture positions in Atlantis coordinates, and their separation in metres.

## DeltaGlider approaching the ISS

Copy `ISSApproach.scn` to `Scenarios/Vulkan` and `ISSApproach.lua` to
`Script` in the runtime. In the Qt Launchpad, select **Vulkan → ISSApproach**.
If Orbiter starts paused, press **Ctrl+P**. The scenario uses the stock DeltaGlider and ISS with a
shorter approach based on **Demo → DG ISS Approach**. Orbiter propagates both
orbits. The camera starts on DG-01 at a separation of 165 m, tracks the ISS
at 10 seconds, and returns to the glider at 20 seconds. At 28 seconds, the
two vessels are about 83 m apart.

In the cockpit-enabled build, **F3** opens the vessel selection dialog.
**Ctrl+F3** returns to the previous vessel.

Each vessel has its own mesh, pose, material bindings and world transform.
A focus change moves control and the tracking camera. Both meshes stay
resident while they are large enough to see, and share the scene depth
buffer. With frame tracing enabled, `vessels_drawn` records the number of
vessel exteriors submitted in the camera view and `focus` names the active
vessel.

## Fly the approach from the panel

Install `ISSPilot.scn` and `ISSDock.scn` in `Scenarios/Vulkan` and their
matching Lua files in `Script`. Launch either scenario unpaused from the Qt
Launchpad. Both use stock DeltaGlider and ISS assets. The left Docking MFD
receives ISS port 1 on NAV1 at 108.05 MHz. Its **DST** is the distance
between the ports in metres and **CVEL** is the closing speed in m/s.

- **ISSPilot** starts with the same orbital positions and velocities as
  ISSApproach. The glider faces the station with its nosecone open. After
  three seconds the camera moves into the 2D panel. A five-second aft
  translation burn slows the approach, then the camera returns outside
  at about 22 seconds. Press **F1** to change views yourself after the tour.
- **ISSDock** starts with aligned ports, 7 m apart and closing at 0.4 m/s.
  Orbiter captures the ports in free flight. The script checks the mate at
  each port, holds the pilot view for four seconds so the MFD can display
  **DOCKED**, then shows the joined vessels from outside.

The panel compositor uses Orbiter's mesh groups, live MFD surfaces and
Sketchpad drawing calls. The embedded glyph atlas uses Lekton Bold under
the [SIL Open Font License](../../Extern/imgui/Lekton%20-%20SIL%20License.txt).

### Dock from the virtual cockpit

Install the detailed DeltaGlider flight deck and the manual scenario into your
runtime asset directory from the Vulkan client build:

```sh
cmake --install /path/to/vulkan-build --prefix /path/to/runtime-assets --component DeltaGliderCockpit
```

In the Qt Launchpad, open **Vulkan → ISSManualDock**. The glider starts
7 m from ISS port 1. The ports are aligned, the nosecone is open, and the
vessels have matching velocities. The left Docking MFD is tuned to the
station. Use **Numpad 6** to start closing in translation mode and **Numpad 9**
to brake. After the MFD shows **DOCKED**, press **Ctrl+D** and watch the
distance increase. This scenario has no flight script.

The DeltaGlider and DG-S use live cockpit instruments in the stock virtual
cockpit and in the detailed flight deck. Vulkan looks up the detailed mesh in
`Meshes/Vulkan/DG`. Its console, bezels and canopy hardware can be regenerated
as CAD solids and exported to STEP with `Cockpit/console.py`, using the stock
DeltaGlider virtual cockpit mesh as input.

The client streams stock Earth surface tiles from `Earth/Archive/Surf.tree` and
uses Orbiter's elevation data. Two hemisphere tiles cover the planet from the
first frame. The camera's altitude, field of view, distance to each tile and
the horizon determine which areas refine, up to archive level 19. The same
tile tree draws Earth at every altitude. Each parent stays visible until its
four children are ready. A background worker reads imagery and builds meshes.
The simulation thread samples elevations and stages finished tiles with a
two-millisecond target per frame after the two roots are available.

## Earth from orbit

Open the stock **The Solar System → Earth → In low orbit over Africa** scenario
for the external view of the DeltaGlider. The Sun and Earth rotation at the
scenario date determine the lighting. On Linux the orbital terrain, cloud contrast and inner horizon haze follow the stock OpenGL lighting. The outer limb uses Vulkan's height-dependent scattering profile. The renderer blends into this appearance between 80 and 120 km above stock Earth.

To fly the camera down to Kennedy, put `EarthDescent.lua` in the runtime's
`Script` directory. Copy the stock scenario to
`Scenarios/Vulkan/Earth - globe to Kennedy.scn` and add `Script EarthDescent` inside its `BEGIN_ENVIRONMENT`
block. Launch it unpaused. The 42-second camera tour keeps one Earth-fixed
observer throughout, starting at 21,000 km and ending at 900 m near the runway.

The [Qt Launchpad](../../Utils/Launchpad/README.md) can start either scenario.
On Linux, set `"graphics": "vulkan"` in the native simulator profile. On
Windows, select the Orbiter executable in the Vulkan installation with
`VulkanClient` active in its `Orbiter.cfg`.

## Earth base scenery

The Vulkan client discovers bases from Orbiter's Earth base list. It uploads
each base's textured surface tiles, pavement, landing pads, runways, and
above-ground structures when the camera comes within 100 km. The client keeps
all nearby bases resident and releases each after 110 km. Stock and add-on bases
use the same Orbiter mesh and texture interfaces. Surface tiles and pavement
are drawn before ground shadows. Each base with shadow casters has its own
sunlight depth map. `EnableShadows = FALSE` disables building shadows.

`Kennedy-Pads.scn` and `Habana-Pads.scn` show the DG-S beside the stock pads
in daylight. Both start in exterior view and can be inspected while paused.
The stock **DG at Edwards AFB** scenario also exercises overlapping ranges for
Edwards, Mojave, Palmdale, China Lake, and Inyokern. `VAB-LowPass.scn` starts
the DG-S airborne beside Kennedy's Vehicle Assembly Building.

For matched flyby frames, start the scenario unpaused with a 0.05-second
simulation step. Set `ORBITER_VULKAN_CAPTURE_DIR` to an existing output
directory to save BMPs at 0.1-second simulation intervals. Set
`ORBITER_VULKAN_CAPTURE_FPS` to change the sampling rate (1–120 per simulation second).
Use a fresh directory for each recording. Leave the variable unset for frame-time measurements.

## DG-S takeoff

1. Press **Ctrl+P** to resume.
2. Hold **Ctrl+Numpad +** until the title bar shows **Main 100%**. Release the keys
   to keep the selected throttle.
3. At roughly **135 m/s**, hold **Numpad 2** to rotate. Release it once the DG-S
   is climbing, around **10–15 m AGL** in the supplied scenario.
4. Use **Numpad 8** to lower the nose, **Numpad 4/6** to bank, **Numpad 1/3** to yaw,
   and **Numpad \*** to kill main thrust. Right-drag or use **Ctrl+arrow keys**
   to orbit the external camera. Scroll to change camera distance.

## Optional Kennedy imagery

The offline imagery pack covers the Shuttle Landing Facility runway, Launch
Complex 39A, and Launch Complex 39B. It uses public 2023 Florida NAIP imagery
from [USDA Forest Service GTAC / GeoPlatform IIPP](https://imagery.geoplatform.gov/iipp/rest/services/NAIP/NAIP_plus/ImageServer).
The 1536-pixel detail tiles sample approximately 0.35 m east–west and 0.40 m
north–south near Kennedy. Mipmaps and coarser tiles are included. The imagery
feathers into stock Earth textures at the edges of the coverage.

Extract the pack and set `ORBITER_VULKAN_KENNEDY_IMAGERY` to the directory
containing `imagery.json` and the numbered tile directories before starting
Orbiter. The Vulkan client reads the tiles from disk. With the variable unset,
the client uses the stock Earth surface archive.

On Linux:

```sh
export ORBITER_VULKAN_KENNEDY_IMAGERY=/path/to/Orbiter-Kennedy-NAIP-2023
```

In Windows PowerShell:

```powershell
$env:ORBITER_VULKAN_KENNEDY_IMAGERY = 'C:\path\to\Orbiter-Kennedy-NAIP-2023'
```

To build the pack yourself, install NumPy, Requests, and Pillow with BC1 DDS
encoding support, then run:

```sh
python3 OVP/VulkanClient/PrepareKennedyImagery.py \
  /path/to/Textures/Earth/Archive/Surf.tree /path/to/Orbiter-Kennedy-NAIP-2023
```

## Repeatable runway circuit

Copy `VulkanCircuit.lua` into the isolated Orbiter runtime's `Script` directory
and add `Script VulkanCircuit` inside `BEGIN_ENVIRONMENT` in a copy of
`Runway33.scn`. Run that scenario unpaused. The Lua controller uses the stock
DG-S controls to fly a left circuit, land on Runway 33, brake, and pause.
It writes `vulkan-circuit.csv` in the working directory. Use a 0.05-second
simulation step for repeatability (`--fixed-step 0.05` on Linux,
`--fixedstep=0.05` on Windows).

Set `ORBITER_VULKAN_FRAME_TRACE` to a writable CSV path to record intervals
between Vulkan frames, CPU-side scene and terrain times, tile staging, pose
uploads, base uploads, and shadow map refreshes. The client records transfers
in a copy pass on the drawing command buffer. `visible_tiles` and
`detail_tiles` count the selected terrain and its level-19 subset.
`terrain_draws` counts the selected tiles drawn in the primary terrain pass
after camera culling. Shadow receivers use the same camera test.

`acquire_wait_ms` is included in `scene_ms`. With tracing enabled, the client
first times SDL's wait for a reusable frame slot, including resource retirement,
as `frame_slot_ms`. It then measures the remaining swapchain image acquisition
as `image_acquire_ms`. Their sum is the total acquisition time. For ordinary
presented frames, `draw_encode_ms` covers CPU work from acquisition through
render-pass recording, and `present_submit_ms` covers the SDL submission call.
Display scanout needs an independent presentation measurement.
`reanchor_ms` covers resetting the local ground frame and its resources. Each row's work and wait correspond to the
**next** row's start-to-start `interval_ms`.

Build with CMake 3.24 or newer, a matching Orbiter build, SDL3 3.4 or newer, and
`glslangValidator` from the Vulkan SDK or your package manager. The shaders
are embedded in the module. For an offline build, use
`ORBITER_VULKAN_PREBUILT_SHADERS` to supply the SPIR-V files for all vertex and fragment sources
in `shaders/`. Compile each with `glslangValidator -V` and name the output
after the source with a `.spv` suffix.

## Linux

Set `EnableLocalLights = TRUE` to illuminate vessels, bases and terrain with registered vessel point lights and spotlights. The switch is independent of the particle-stream setting.

The common Linux build draws vessel exhaust flames and particle streams. Set
`EnableParticleStreams = TRUE` to display smoke, exhaust particles and reentry
streams from the vessel's registered definitions.

Build the production engine with the stock native vessel, celestial, and cockpit
options enabled. Build this module separately against that engine's generated SDK
with the same build configuration.

```sh
cmake -S OVP/VulkanClient -B /path/to/vulkan-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DORBITER_ENGINE_BUILD=/path/to/native-engine-build
cmake --build /path/to/vulkan-build
cp /path/to/vulkan-build/VulkanClient.so \
  /path/to/native-engine-build/NativeModules/Graphics/
```

Use the stock assets, ephemeris data, and planetary archives (Earth surface and
elevation). Set `WindowWidth = 1280` and `WindowHeight = 720` in the configuration
you pass to Orbiter for a windowed flight. For fullscreen on Linux, set
`Fullscreen = TRUE`. The client renders at the desktop's native pixel size.
On Wayland this allows the compositor to scan a compatible fullscreen buffer
directly to the display. Overlays and display configuration can still require
composition. Set `Fullscreen = FALSE` to return to a window on the next launch.

On Mesa 26.0.8 with Wayland FIFO, a late frame can also make Mesa request a
presentation time well into the future. To isolate that delay, prefix one
launch with `MESA_VK_WSI_DEBUG=nowlts`. Mesa then uses FIFO barriers without
commit timestamps. A composited window can still stall in the desktop's own
buffer swap.

The optional evidence directory receives a Vulkan frame
as `vulkan-frame.bmp`. Add `--capture-time <sim-seconds>` to capture during flight.

```sh
/path/to/native-engine-build/orbiter-production \
  --graphics vulkan \
  --assets /path/to/stock-assets --data /path/to/ephemeris \
  --modules /path/to/native-engine-build/NativeModules \
  --planets /path/to/planetary-archives --config /path/to/Orbiter.cfg \
  --scenario OVP/VulkanClient/Runway33.scn \
  --frames 120 --evidence /path/to/evidence
```

Omit `--frames` to keep the window open for inspection. The default graphics
selection remains OpenGL.

## Windows

Use an x64 MSVC developer prompt. Point the build to the Orbiter build directory
containing `Orbitersdk/include`, `Orbitersdk/lib`, and
`Src/Orbiter/Production/orbiter_production_boundary.lib`. Point
`ORBITER_IMGUI_SOURCE` to that build's Dear ImGui source tree, including the
SDL GPU backend in `backends`. If the
client sources are staged separately, set `ORBITER_VULKAN_SOURCE_ROOT` to the
matching Orbiter source checkout. Set `SDL3_DIR` to the CMake package
directory if CMake needs help finding the SDL3 SDK.

```powershell
cmake -S OVP/VulkanClient -B C:/vulkan-build -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DORBITER_TEST_RUNTIME=C:/orbiter-build `
  -DORBITER_IMGUI_SOURCE=C:/dependencies/imgui
cmake --build C:/vulkan-build
```

Place `VulkanClient.dll` in `Modules/Plugin` and the x64 `SDL3.dll` beside
`Orbiter.exe` in a Windows Orbiter runtime with the stock assets. Copy the supplied
`.scn` files to `Scenarios`. Select `VulkanClient` as the sole graphics
client in that runtime. For the reference capture, use these settings and set
`PlanetTexDir` to the stock Earth archive directory's parent, `Textures`.

```ini
StartPaused = TRUE
EnableParticleStreams = FALSE
InfobarMode = 1
MenubarMode = 1
WindowWidth = 1280
WindowHeight = 720
ACTIVE_MODULES
  VulkanClient
END_MODULES
```

From that runtime directory, run:

```powershell
.\Orbiter.exe --scenario=Runway33
```

Use `--scenario=ShuttleA-Runway33` for the Shuttle-A view. For a Windows
reference capture, set `ORBITER_VULKAN_CAPTURE_FRAME` to a writable BMP path.
The client saves the first rendered vessel frame directly from Vulkan.

### Brighton Beach

The Vulkan client reads each body's stock surface archive from the configured
planet texture tree. For Brighton Beach, install the Moon's surface and
elevation archives alongside Earth's. The camera determines which body's
nearby bases and shadows to draw. An apparent diameter of one pixel brings
a distant textured body into view.

Install the demonstration into the same runtime asset tree on either platform:

```sh
cmake --install <vulkan-build> --prefix <runtime-assets> --component BrightonBeach
```

Choose **Vulkan / BrightonHover** in the launcher. The stock DeltaGlider on
pad 4 lifts off under hover thrust, holds at 40 m above its starting height,
then descends until it has sustained ground contact for two seconds. The
script writes height, vertical speed and ground contact to `brighton.csv`
in the working directory. For the interplanetary flight, choose the stock
**Tutorials / DG to the moon** scenario and install its matching
`Flights/DG to the moon` recording.
