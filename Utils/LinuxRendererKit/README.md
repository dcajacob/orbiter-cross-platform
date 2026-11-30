# Orbiter for Ubuntu 24.04 x86-64

Extract the player archive into an empty directory and run `./orbiter` there. The Runtime selector offers OpenGL, Vulkan and D3D9/DXVK. The stock scenarios, planetary textures and ephemerides are included. Use `./orbiter --list` to print the three profiles.

Install the desktop libraries on Ubuntu 24.04 with:

```sh
sudo apt install libqt6widgets6 qt6-qpa-plugins qt6-wayland libgl1 libegl1 libglu1-mesa libvulkan1 libfontconfig1 libfreetype6 libxkbcommon0 libxcursor1 libxinerama1 libxrandr2 libxi6 libwayland-cursor0 libwayland-egl1 libasound2t64 libpulse0 python3 zstd
```

Use the graphics driver for your GPU. The verified Intel configuration uses `libgl1-mesa-dri` and `mesa-vulkan-drivers`. Flight settings default to 4× MSAA. Open **Flight settings → Video** to change it.

The launcher keeps its writable settings and saves under the user's XDG data directory, in `orbiter/installations`. Each renderer has a separate profile. Moving the installation gives it a fresh set of personal profiles. The player can share a read-only installation between accounts.

The matching vessel SDK is a separate archive. Build its example with GCC 13 on Ubuntu 24.04, passing the SDK's `cmake` directory as `OrbiterSDK_DIR` and the installed `engine` directory as `OrbiterRuntime_ROOT`.
