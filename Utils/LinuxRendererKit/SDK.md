# Orbiter native vessel SDK for Ubuntu 24.04 x86-64

Extract the player and SDK into separate directories. The SDK checks the binaries in the player's `engine` directory and the compiler ABI. This kit uses GCC 13.3 and CMake 3.24 or later.

```sh
cmake -S /path/to/sdk/example -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DOrbiterSDK_DIR=/path/to/sdk/cmake \
  -DOrbiterRuntime_ROOT=/path/to/player/engine
cmake --build build
```

The example builds the stock ShuttlePB vessel with lifecycle logging. To run it, copy the player to a private test directory and replace `engine/NativeModules/Vessel/ShuttlePB.so` in that copy. Launch **DG Mk4 in orbit**. Creation, configuration, mass read-back and destruction are recorded in `sdk-vessel.txt` in the flight's working directory.

For a native vessel add-on, use `find_package(OrbiterSDK CONFIG REQUIRED)`, declare a `MODULE` target and call `orbiter_sdk_vessel(target)`. The stock-class admission rules of this runtime apply.
