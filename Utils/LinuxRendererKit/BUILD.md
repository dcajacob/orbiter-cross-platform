# Build the Ubuntu player and vessel SDK

Use a fresh staging directory on the build SSD. Build the launcher in Ubuntu 24.04 with Qt 6.4 and the launcher's pinned GLFW source. The player uses the project launcher executable, which includes the renderer chooser and flight settings.

```sh
cmake -S "$launcher_src" -B "$launcher_build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DFETCHCONTENT_SOURCE_DIR_GLFW="$glfw_src"
cmake --build "$launcher_build"
QT_QPA_PLATFORM=offscreen ctest --test-dir "$launcher_build" --output-on-failure
```

Run the following from the directory containing these packaging tools. Supply the verified common engine tree, staged stock assets, celestial data and planetary archive directories. The celestial data root contains `GravityModels/` and `Kernels/`. The planetary archive root contains `Textures/`. Use Noble's `patchelf` 0.18, GNU tar, zstd and Python 3.12.

```sh
umask 002
python3 prepare_engine.py "$source_engine" "$player"
mkdir "$player/bin" "$player/libexec" "$player/licenses"
cp -p "$launcher_build/orbiter-qt-launcher" "$player/bin/"
cp -p "$launcher_src/resources/launch_linux.py" "$player/libexec/"
cp -p "$launcher_src/LICENSE" "$player/licenses/Launcher.txt"
cp -p "$glfw_src/LICENSE.md" "$player/licenses/GLFW.md"
cp -p orbiter README.md "$player/"
cp -aL "$stock_assets" "$player/assets"
cp -aL "$celestial_data" "$player/data"
cp -aL "$planet_archives" "$player/planets"
archive="$output/Orbiter-Linux-Ubuntu24.04-x86_64.tar.zst"
./archive-player "$player" > "$archive"
mkdir "$installed"
tar --zstd -xf "$archive" -C "$installed"
python3 verify_install.py "$archive" "$installed" --forbid-path "$checkout/" \
  --forbid-path "$build_root/" --output "$output/package-verification.json"
python3 package_sdk.py "$source_sdk" "$installed" "$archive" \
  "$output/Orbiter-Vessel-SDK-Ubuntu24.04-x86_64.zip"
```

`source_sdk` is the extracted SDK with the same native build identifier and compiler ABI as the engine. Its CMake bindings are refreshed for the relocated libraries, and its manifest records the SHA-256 of the final compressed player. The installation verifier checks every archived file against the extracted installation and rejects absolute loader search paths.
