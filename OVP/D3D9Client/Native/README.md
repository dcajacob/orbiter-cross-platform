# Native Linux D3D9 client

Linux Orbiter loads `NativeModules/Graphics/D3D9Client.so`. The module creates an SDL3 window and an `IDirect3DDevice9` from the ELF library `libdxvk_d3d9.so`. DXVK translates the resulting draw calls and Shader Model 3 programs to Vulkan. Building and running this module requires no Wine installation.

## Build and run

Use the production engine and native SDK from the same source revision. Enable the native cockpit, stock vessels and celestial modules in the engine build. The client also needs SDL 3.4+, FreeType, Fontconfig, a DXVK Native SDK built with SDL3 WSI, and a native vkd3d-compiler with HLSL-to-d3dbc support. The tested versions were DXVK Native 3.1.1 and vkd3d-compiler 1.17.

```sh
cmake -S OVP/D3D9Client/Native -B "$BUILD/client" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DORBITER_ENGINE_BUILD="$BUILD/engine" \
  -DDXVK_ROOT="$DXVK_NATIVE_PREFIX" -DSDL3_DIR="$SDL3_CMAKE_DIR" \
  -DVKD3D_COMPILER="$VKD3D_COMPILER"
cmake --build "$BUILD/client"
cmake --install "$BUILD/client" --prefix "$BUILD/engine"

export LD_LIBRARY_PATH="$BUILD/engine:$DXVK_NATIVE_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
"$BUILD/engine/orbiter-production" --graphics d3d9 \
  --assets "$ASSETS" --data "$CELESTIAL_DATA" --planets "$PLANET_ARCHIVES" \
  --modules "$BUILD/engine/NativeModules" --config "$CONFIG" \
  --scenario "$PWD/OVP/VulkanClient/Runway33.scn"
```

Set the Qt simulator profile's `graphics` field to `d3d9` to use the client from Launchpad. Run the renderer regressions on a graphical Linux session with the same library path. The flight check uses Python and Pillow and requires a fresh output directory.

```sh
ctest --test-dir "$BUILD/client" --output-on-failure
python3 Tests/Production/DXVK/native.py --engine "$BUILD/engine" --assets "$ASSETS" \
  --data "$CELESTIAL_DATA" --planets "$PLANET_ARCHIVES" --output "$BUILD/d3d9-check" \
  --windows-reference Tests/Production/DXVK/runway33/windows.png
```

CTest checks sparse cloud archives and tile selection, orbital depth ordering with single-sample and negotiated multisample attachments, mesh mipmap generation, vessel lighting, material overrides, eclipse geometry, cloud-shell compositing and the direct and ambient light received under a projected shadow. The flight check reads the exterior back buffer, compares a runway patch with vessel shadows enabled and disabled, and powers the left Surface and right Orbit MFDs off and on independently. A second flight renames the vessel and checks that its painted far-wing registration changes. With the stock assets and the optional Windows reference, it also checks the runway stripe, projected aircraft shadow, adjacent pavement, DG-S exterior, wing self-shadow and canopy reflection against the archived capture. It checks each display’s pixels and the simulator’s reported state. To capture additional views, set `ORBITER_D3D9_CAPTURE_DIR` to an existing directory and `ORBITER_D3D9_CAPTURE_FPS` to the number of captures per simulation second. `ORBITER_D3D9_FRAME_TRACE` names an optional frame trace file.

## Renderer coverage

The shader build reads the community client's effect sources directly. It uses `BasicVS/PanelTechPS` for instruments and the community base, cloud and shadow-projection vertex programs. Vessel meshes use the community FAST or PBR shading path. The native client reads diffuse, ambient, emissive, specular, reflectivity and Fresnel overrides from the vessel class configuration under `Config/GC`. It builds missing vessel texture mip levels according to `TextureMips` and honors the mesh anisotropy setting. Mipmapped vessel diffuse textures at the stock 4× anisotropy use a filter measured against Windows D3D9 on xps15. With a supported Earth scattering profile, the native Earth terrain shader applies the community land shader’s sunlight, sky ambient, view attenuation, in-scatter, texture gamma and exposure. The configuration comes from the selected `EarthAtmoCfg` or the default `Config/GC/Earth.atm.cfg`. The legacy terrain program handles missing or unsupported profiles.

Projected vessel geometry writes its nearest ground depth to a floating-point texture. The terrain and base receivers use that depth to suppress direct sunlight in the footprint while retaining ambient light. The renderer shares the native host's mesh extraction, terrain selection, vessel animation, panel picking and CPU Sketchpad with the Vulkan path. It reads stock DDS textures and rotating Earth cloud tiles from the planet archive.

The focused vessel casts a filtered self-shadow from its posed geometry. With a supported profile, the vessel receives the community client’s object sunlight, sky ambient and distance-dependent atmospheric attenuation. Reflective materials sample a cubemap of the local sky, terrain, rotating cloud layer and projected vessel shadows. The stock DG-S samples its sharpest level. Rougher materials still use automatically generated mip levels in place of the Windows directional blur. The scene uses the requested `SceneAntialias` sample count when the device supports it and a depth occlusion probe confirms orbital precision.

The Windows client also has advanced planet scattering, cloud shadows and microtextures, night and water masks, additional vessel material and reflection passes, building shadow maps and post-processing. Those paths still need porting and scene-by-scene qualification. Above Earth's atmosphere the native client shades the rotating stock cloud shell and distance fog against the OpenGL reference. The horizon blends into the same blue scattering profile as Vulkan. Below the orbital transition, the sky uses the existing daylight and altitude approximation. Windows-only binary add-ons need compatible native modules.

[Matched renderer captures and timings](../../../Tests/Production/DXVK/NativeComparison.md)


With `EnableLocalLights = TRUE`, registered vessel point lights and spotlights illuminate vessel surfaces, base geometry and terrain in the main view.

The Linux client draws engine flames from the vessel's exhaust definitions. Diffuse and emissive particle streams use the registered stock textures and follow the vessel's throttle and atmospheric conditions.

The common Linux build also renders the focused vessel's stock virtual cockpit.
It binds Orbiter's registered HUD and MFD surfaces to their own mesh groups and
updates them after instrument redraws. Camera switches preserve the vessel's
mesh instance and exterior shadow geometry. The surface reference follows the
camera across bodies with available terrain archives. Each resolved body owns
its tile cache. Base coordinates, local illumination, elevation and cloud data
follow the local body, including the airless Moon and Brighton Beach.

In a cockpit-enabled Linux build, F3 opens the stock vessel selection dialog.
Click a vessel name and Select to transfer focus. Previous returns to the prior
vessel. In the stock AtlantisRMS scenario, press Ctrl+Space and choose RMS
Operation. Hold the shoulder yaw arrow to align the arm, click Grapple, move
the arm with the arrow, then click Release. The client uses the host's Dear
ImGui context, SDL3 window input and the DX9 backend on its native DXVK device.
