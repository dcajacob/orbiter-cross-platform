"""Build the native Linux D3D9 client against this checkout's common host and generated SDK."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile


RENDERER_COMMIT = "bdef2848a81c0a5be6510f3b0ebb81bf73cb7788"


def main():
    host = Path(__file__).resolve().parents[3]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True,
                        help="Release host build containing native-sdk and the two production libraries")
    parser.add_argument("--work", type=Path, required=True,
                        help="SSD scratch parent for a fresh source tree, object files and temporary files")
    parser.add_argument("--renderer-repo", type=Path, default=host,
                        help="Git checkout containing the pinned D3D9 commit (default: current project)")
    parser.add_argument("--sdl3-dir", type=Path, required=True, help="Directory containing SDL3Config.cmake (SDL 3.4+)")
    parser.add_argument("--dxvk-root", type=Path, required=True, help="DXVK Native SDL3 prefix with include/dxvk and lib")
    parser.add_argument("--vkd3d-compiler", type=Path, required=True, help="Native vkd3d-compiler with HLSL-to-d3dbc support")
    parser.add_argument("--install", type=Path, help="Also install the finished module under PREFIX/NativeModules/Graphics")
    parser.add_argument("--jobs", type=int, default=4, help="Parallel C++ compilation jobs (default: 4)")
    args = parser.parse_args()
    engine = args.engine.resolve()
    sdk = engine / "native-sdk/OrbiterNativeBuild.h"
    identity = sdk.read_bytes()
    args.work.mkdir(parents=True, exist_ok=True)
    scratch = Path(tempfile.mkdtemp(prefix="native-d3d9-", dir=args.work.resolve()))
    source = scratch / "source"
    source.mkdir()
    env = dict(os.environ, TMPDIR=str(scratch), GIT_CEILING_DIRECTORIES=str(scratch))
    archive = scratch / "renderer.tar"
    subprocess.run(["git", "-C", args.renderer_repo.resolve(), "archive", "-o", archive,
                    RENDERER_COMMIT, "OVP/D3D9Client/Native", "OVP/D3D9Client/shaders", "OVP/VulkanClient"],
                   env=env, check=True)
    with tarfile.open(archive) as files:
        files.extractall(source, filter="data")
    archive.unlink()
    patch = Path(__file__).with_name("d3d9-common-host-fixes.patch").resolve()
    subprocess.run(["git", "apply", patch], cwd=source, env=env, check=True)
    for headers in ("Src", "Orbitersdk"):
        (source / headers).symlink_to(host / headers, target_is_directory=True)
    build = scratch / "build"
    subprocess.run(["cmake", "-S", source / "OVP/D3D9Client/Native", "-B", build, "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=OFF", f"-DORBITER_ENGINE_BUILD={engine}",
                    f"-DSDL3_DIR={args.sdl3_dir.resolve()}", f"-DDXVK_ROOT={args.dxvk_root.resolve()}",
                    f"-DVKD3D_COMPILER={args.vkd3d_compiler.resolve()}"], env=env, check=True)
    subprocess.run(["cmake", "--build", build, "--target", "D3D9Client", "--parallel", str(args.jobs)], env=env, check=True)
    stage = scratch / "stage"
    subprocess.run(["cmake", "--install", build, "--prefix", stage], env=env, check=True)
    relative = Path("NativeModules/Graphics/D3D9Client.so")
    module = stage / relative
    if sdk.read_bytes() != identity:
        raise RuntimeError("The host SDK changed during compilation; rebuild against the new SDK.")
    if args.install:
        destination = args.install.resolve() / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as stream:
            temporary = Path(stream.name)
        try:
            shutil.copy2(module, temporary)
            os.replace(temporary, destination)
        finally:
            temporary.unlink(missing_ok=True)
        print(f"Installed {destination}")
    print(f"Built {module}")


if __name__ == "__main__":
    main()
