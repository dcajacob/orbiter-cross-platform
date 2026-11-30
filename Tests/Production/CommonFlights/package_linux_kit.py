"""Stage the shared Linux flight runtime and build the matching vessel SDK."""
import argparse
import hashlib
import json
import platform
import re
import shutil
import subprocess
import tarfile
from pathlib import Path


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("common", "cache", "packager", "dxvk-license", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--sdl-library", type=Path, help="SDL3 built for the target distribution")
    parser.add_argument("--sdl-license", type=Path)
    parser.add_argument("--joystick-profile", type=Path,
                        help="Include this saved Launchpad joystick profile beside the default flight config")
    args = parser.parse_args()
    distro = platform.freedesktop_os_release()
    if distro["ID"] != "ubuntu":
        parser.error("The common Linux packages currently target Ubuntu.")
    platform_tag = "ubuntu" + distro["VERSION_ID"] + "-amd64"
    args.output.mkdir(parents=True, exist_ok=True)
    stage = args.output / "runtime-stage"
    stage.mkdir()
    engine = args.common / "engine"
    source = args.common / "source"
    commit = subprocess.check_output(["git", "-C", source, "rev-parse", "HEAD"], text=True).strip()
    sdk_header = engine / "native-sdk/OrbiterNativeBuild.h"
    native_build = re.search(r'^#define ORBITER_NATIVE_BUILD_BASE "(\w+)"', sdk_header.read_text(), re.M).group(1)
    abi = next(s for s in subprocess.check_output(["strings", engine / "liborbiter_production_boundary.so"], text=True).splitlines()
               if s.startswith("gcc-") and ":libstdc++-" in s)
    for filename in ("orbiter-production", "liborbiter_production_boundary.so", "liborbiter_production_vessels.so",
                     "liborbiter_native_atlantis.so"):
        shutil.copy2(engine / filename, stage / filename)
    for dirname in ("NativeModules", "native-sdk"):
        shutil.copytree(engine / dirname, stage / dirname)
    if (engine / "Modules/OGLClient").is_dir():
        shutil.copytree(engine / "Modules/OGLClient", stage / "Modules/OGLClient")
    sdl = args.cache / "d3d9-dxvk/native-deps/usr"
    dxvk = args.cache / "nassp9-apollo7/remaining-missions/wine-baseline/dxvk/usr/lib"
    (stage / "lib").mkdir()
    for src, target in [(engine / "native-lua/liblua.so", "liblua.so"),
                        (args.sdl_library or sdl / "lib/x86_64-linux-gnu/libSDL3.so.0", "libSDL3.so.0"),
                        (dxvk / "libdxvk_d3d9.so.0", "libdxvk_d3d9.so.0")]:
        shutil.copy2(src.resolve(), stage / "lib" / target)
    shutil.copy2(source / "LICENSE", stage / "LICENSE")
    license_dir = stage / "licenses"
    license_dir.mkdir()
    shutil.copy2(args.sdl_license or sdl / "share/doc/libsdl3-0/copyright", license_dir / "SDL3.txt")
    shutil.copy2(args.dxvk_license, license_dir / "DXVK.txt")
    shutil.copy2(args.common / "inputs/flight.cfg", stage / "flight.cfg")
    if args.joystick_profile:
        shutil.copyfile(args.joystick_profile, stage / "flight.cfg.joystick")
    wrapper = stage / "fly"
    wrapper.write_text("""#!/bin/sh
set -eu
runtime=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
: "${ORBITER_ASSETS:?Set ORBITER_ASSETS to the staged stock asset root}"
: "${ORBITER_CELESTIAL_DATA:?Set ORBITER_CELESTIAL_DATA to the staged celestial-data root}"
: "${ORBITER_PLANETS:?Set ORBITER_PLANETS to the staged planet archive root}"
if [ "$#" -lt 2 ]; then
  echo 'usage: fly {opengl|vulkan|d3d9} scenario.scn [flight options]' >&2
  exit 2
fi
renderer=$1
scenario=$2
shift 2
export LD_LIBRARY_PATH="$runtime:$runtime/lib:$runtime/NativeModules/Plugin${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$runtime/orbiter-production" --graphics "$renderer" --scenario "$scenario" \\
  --assets "$ORBITER_ASSETS" --data "$ORBITER_CELESTIAL_DATA" --planets "$ORBITER_PLANETS" \\
  --config "${ORBITER_CONFIG:-$runtime/flight.cfg}" --modules "$runtime/NativeModules" "$@"
""")
    wrapper.chmod(0o755)
    hashes = {p.relative_to(stage).as_posix(): digest(p) for p in sorted(stage.rglob("*")) if p.is_file()}
    name = f"Orbiter-common-host-{platform_tag}.tar.gz"
    meta = {"source": commit, "platform": "linux", "arch": "x86_64", "configuration": "Release",
            "distribution": distro["PRETTY_NAME"], "native_build": native_build, "abi": abi, "files": hashes}
    (stage / "runtime.json").write_text(json.dumps(meta, indent=2) + "\n")
    bundle = args.output / name
    with tarfile.open(bundle, "x:gz", compresslevel=4) as archive:
        for path in sorted(stage.rglob("*")):
            archive.add(path, arcname=path.relative_to(stage).as_posix(), recursive=False)
    lock = args.output / "package-lock.json"
    lock.write_text(json.dumps({name: {**{k: meta[k] for k in ("source", "platform", "arch", "native_build", "abi")},
                                      "sha256": digest(bundle)}}, indent=2) + "\n")
    sdk = args.output / f"Orbiter-common-vessel-SDK-{platform_tag}.zip"
    subprocess.run(["python3", args.packager / "build.py", "--package", bundle, "--output", sdk,
                    "--source-repository", source, "--package-lock", lock], check=True)
    print(bundle, digest(bundle))
    print(sdk, digest(sdk))


if __name__ == "__main__":
    main()
