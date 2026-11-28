"""Build an SDK consumer outside the engine tree and fly the extracted runtime."""
import argparse
import csv
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("kit", "common", "cache", "work", "asset-archive"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    args.work.mkdir(parents=True)
    runtime, sdk = args.work / "extracted runtime", args.work / "extracted SDK"
    archive = next(args.kit.glob("Orbiter-common-host*.tar.gz"))
    sdk_zip = next(args.kit.glob("Orbiter-common-vessel-SDK*.zip"))
    with tarfile.open(archive) as bundle:
        bundle.extractall(runtime, filter="data")
    with zipfile.ZipFile(sdk_zip) as bundle:
        bundle.extractall(sdk)
    manifest = json.loads((runtime / "runtime.json").read_text())
    for name, expected in manifest["files"].items():
        assert digest(runtime / name) == expected, name
    sdk_meta = json.loads((sdk / "sdk.json").read_text())
    assert sdk_meta["package_sha256"] == digest(archive)
    for name, expected in sdk_meta["files"].items():
        assert digest(sdk / name) == expected, name
    env = dict(os.environ, LD_LIBRARY_PATH=f"{runtime}:{runtime}/lib:{runtime}/NativeModules/Plugin")
    resolved = {}
    delivered = {p.name for p in runtime.rglob("*.so*") if p.is_file()}
    binaries = [runtime / "orbiter-production", *sorted(p for p in runtime.rglob("*.so*") if p.is_file())]
    for binary in binaries:
        lines = subprocess.check_output(["ldd", binary], text=True, env=env)
        assert "not found" not in lines, f"Missing dependency: {binary}: {lines}"
        for name, path in re.findall(r'^\s*([^ ]+) => (.+?) \(0x', lines, re.M):
            library = Path(path)
            if name in delivered:
                assert library.resolve().is_relative_to(runtime), f"{binary} links external {name} at {path}"
            elif not library.resolve().is_relative_to("/usr"):
                raise RuntimeError(f"{binary}: dependency outside system or package: {path}")
            resolved[name] = name if name in delivered else str(library.resolve())
    build = args.work / "sdk-consumer"
    with (args.work / "consumer-build.log").open("w") as log:
        for cmd in (["cmake", "-S", sdk / "example", "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                     f"-DOrbiterSDK_DIR={sdk}/cmake", f"-DOrbiterRuntime_ROOT={runtime}"],
                    ["cmake", "--build", build, "-j", "2"]):
            subprocess.run(cmd, check=True, stdout=log, stderr=subprocess.STDOUT)
    target = runtime / "NativeModules/Vessel/ShuttlePB.so"
    shipped_sha = digest(target)
    target.unlink()
    shutil.copyfile(build / "ShuttlePB.so", target)
    assert digest(target) != shipped_sha
    data = args.cache / "native-celestial-data"
    planets = args.cache / "archive-data"
    asset_meta = json.loads((args.asset_archive.parent / "stock-assets-manifest.json").read_text())
    assert digest(args.asset_archive) == asset_meta["archive_sha256"]
    with tarfile.open(args.asset_archive) as bundle:
        bundle.extractall(args.work, filter="data")
    for name, expected in asset_meta["files"].items():
        assert digest(args.work / name) == expected, name
    assets = args.work / "assets"
    scenario = assets / "Scenarios/Delta-glider/DG Mk4 in orbit.scn"
    sys.path.insert(0, str(args.common / "tools"))
    from flight_display import flight_display
    result = {"runtime": archive.name, "runtime_sha256": digest(archive), "sdk": sdk_zip.name,
              "sdk_sha256": digest(sdk_zip), "native_build": manifest["native_build"], "abi": manifest["abi"],
              "distribution": manifest["distribution"], "runtime_files_checked": len(manifest["files"]),
              "sdk_files_checked": len(sdk_meta["files"]), "ELF_files_checked": len(binaries),
              "resolved_libraries": resolved, "stock_module_sha256": shipped_sha,
              "consumer_module_sha256": digest(target), "asset_archive_sha256": asset_meta["archive_sha256"],
              "asset_files_checked": len(asset_meta["files"]), "scenario": str(scenario.relative_to(assets)),
              "scenario_sha256": digest(scenario), "renderer_modules": {}, "flights": {}}
    for renderer, client in (("vulkan", "VulkanClient"), ("opengl", "OGLClient"), ("d3d9", "D3D9Client")):
        run = args.work / renderer
        run.mkdir()
        result["renderer_modules"][renderer] = digest(runtime / f"NativeModules/Graphics/{client}.so")
        with flight_display(args.cache / "phase6-wayland-input-tools-final", run / "display", renderer="gl") as seat:
            variables = dict(seat.environment, SDL_VIDEODRIVER="wayland", SDL_AUDIODRIVER="dummy",
                             VK_DRIVER_FILES="/usr/share/vulkan/icd.d/intel_icd.json",
                             ORBITER_ASSETS=str(assets), ORBITER_CELESTIAL_DATA=str(data), ORBITER_PLANETS=str(planets),
                             XDG_CACHE_HOME=str(run / "cache"), XDG_DATA_HOME=str(run / "user"))
            variables.pop("LD_LIBRARY_PATH", None)
            if renderer != "opengl":
                variables["ORBITER_" + renderer.upper() + "_FRAME_TRACE"] = str(run / "frames.csv")
            with (run / "flight.log").open("w") as log:
                code = subprocess.run([runtime / "fly", renderer, scenario, "--frames", "12", "--fixed-step", ".05",
                                       "--isolated-renderer-random", "--run", "--evidence", run], cwd=run, env=variables,
                                      stdout=log, stderr=subprocess.STDOUT, timeout=120).returncode
        markers = (run / "sdk-vessel.txt").read_text().splitlines()
        assert code == 0 and markers == ["created", "configured", "read-back-mass", "destroyed"], (renderer, code, markers)
        if renderer == "opengl":
            life = json.loads((run / "graphics-lifecycle.json").read_text())
            assert life["successful_presents"] == 12 and life["context_deleted"]
            frames = life["successful_presents"]
        else:
            with (run / "frames.csv").open() as file:
                frames = len(list(csv.DictReader(file)))
            assert frames == 12
        result["flights"][renderer] = {"exit_code": code, "rendered_frames": frames, "sdk_callbacks": markers,
                                      "flight_log_sha256": digest(run / "flight.log")}
    original = args.common / "engine/NativeModules/Vessel/ShuttlePB.so"
    assert digest(original) == shipped_sha
    result["live_stock_module_still_matches"] = True
    (args.work / "sdk-consumer.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result["flights"], indent=2))


if __name__ == "__main__":
    main()
